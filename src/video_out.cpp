#include "video_out.h"

#include "ff.h"
#include "paths.h"

extern "C" {
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_cuda.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace fs = std::filesystem;
using namespace ff;

namespace {

constexpr int kGop = 60;
constexpr int64_t kAudioRate = 320'000;
constexpr double kForever = std::numeric_limits<double>::infinity();
constexpr double kAhead = 0.5;             // suara ditulis paling jauh setengah detik di depan gambar
constexpr int64_t kPacketCost = 16;        // catatan MP4 per paket, dibulatkan ke atas
constexpr int64_t kH264Blocks = 16'711'680;  // batas H.264 level 6.2: blok 16x16 per detik

void ok(int e, const char* what) {
    if (e >= 0) return;
    if (e == AVERROR(ENOSPC)) fail("Disk penuh. Kosongkan ruang, lalu ulangi.");
    char text[AV_ERROR_MAX_STRING_SIZE];
    fail(std::format("Gagal {}: {}.", what, av_make_error_string(text, sizeof text, e)));
}

struct Coding { const char* encoder; const char* name; const char* cq; };
Coding codingOf(Codec c) {
    switch (c) {  // cq dipilih supaya ketiganya sekitar 50 dB pada klip AMV
        case Codec::Hevc: return {"hevc_nvenc", "HEVC", "18"};
        case Codec::Av1: return {"av1_nvenc", "AV1", "24"};
        default: return {"h264_nvenc", "H.264", "18"};
    }
}

fs::path numbered(const fs::path& dir, const std::wstring& stem) {
    fs::path p = dir / (stem + L".mp4");
    for (int n = 2; fs::exists(longPath(p)); ++n) p = dir / (stem + L"_" + std::to_wstring(n) + L".mp4");
    return p;
}

using Swr = std::unique_ptr<SwrContext, Free<swr_free>>;
struct FreeFifo { void operator()(AVAudioFifo* p) const { av_audio_fifo_free(p); } };

// Jalur suara di klip, yang utama di depan.
std::vector<int> soundsIn(const fs::path& source) {
    const Format in = openFile(source);
    std::vector<int> all;
    if (const int best = av_find_best_stream(in.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0); best >= 0) all.push_back(best);
    for (unsigned i = 0; i < in->nb_streams; ++i) {
        const AVCodecParameters& p = *in->streams[i]->codecpar;
        if (p.codec_type == AVMEDIA_TYPE_AUDIO && p.sample_rate > 0 && !all.empty() && int(i) != all[0]) all.push_back(int(i));
    }
    return all;
}

// Satu jalur suara klip asli. Waktu nol = frame gambar pertama. Paketnya disalin apa adanya, atau diubah menjadi AAC.
class Audio {
public:
    Audio(const fs::path& source, int stream, double origin, double until) : Audio(openFile(source), stream, origin, until) {}

    bool copied() const { return !encoder_; }
    std::string name() const { return avcodec_get_name(in_->streams[stream_]->codecpar->codec_id); }

    void describe(AVStream& out) const {
        if (encoder_) {
            ok(avcodec_parameters_from_context(out.codecpar, encoder_.get()), "menyiapkan suara");
            out.time_base = encoder_->time_base;
        } else {
            const AVStream& s = *in_->streams[stream_];
            ok(avcodec_parameters_copy(out.codecpar, s.codecpar), "menyiapkan suara");
            out.codecpar->codec_tag = 0;
            out.time_base = s.codecpar->sample_rate > 0 ? AVRational{1, s.codecpar->sample_rate} : s.time_base;
        }
        base_ = out.time_base;
        // Nama jalur, misalnya "Mikrofon". MP4 menyimpannya sebagai handler_name.
        const AVDictionary* notes = in_->streams[stream_]->metadata;
        const auto* title = av_dict_get(notes, "title", nullptr, 0);
        if (!title) title = av_dict_get(notes, "handler_name", nullptr, 0);
        if (title) av_dict_set(&out.metadata, "handler_name", title->value, 0);
        if (const auto* l = av_dict_get(notes, "language", nullptr, 0)) av_dict_set(&out.metadata, "language", l->value, 0);
    }
    AVRational base() const { return base_; }  // satuan waktu paket yang dihasilkan next()

    // Paket berikutnya; false = habis.
    bool next(AVPacket* p) { return encoder_ ? encodeNext(p) : copyNext(p); }

private:
    Audio(Format in, int stream, double origin, double until) : in_(std::move(in)), stream_(stream), origin_(origin), until_(until) {
        for (unsigned i = 0; i < in_->nb_streams; ++i) in_->streams[i]->discard = int(i) == stream_ ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
        const AVStream& s = *in_->streams[stream_];
        if (origin_ > 1) av_seek_frame(in_.get(), stream_, int64_t((origin_ - .5) / av_q2d(s.time_base)), AVSEEK_FLAG_BACKWARD);
        switch (s.codecpar->codec_id) {
            // MP4 juga menerima Opus, FLAC, dan PCM, tetapi program edit sering tidak bisa membacanya di dalam MP4.
            case AV_CODEC_ID_AAC: case AV_CODEC_ID_MP3: case AV_CODEC_ID_AC3: case AV_CODEC_ID_EAC3: case AV_CODEC_ID_ALAC: break;
            default: openCodecs(*s.codecpar, s.time_base);
        }
        base_ = encoder_ ? encoder_->time_base : AVRational{1, std::max(1, s.codecpar->sample_rate)};
    }

    void openCodecs(const AVCodecParameters& p, AVRational base) {
        const AVCodec* d = avcodec_find_decoder(p.codec_id);
        if (!d) fail(std::format("Suara {} tidak bisa dibaca.", name()));
        decoder_.reset(made(avcodec_alloc_context3(d)));
        ok(avcodec_parameters_to_context(decoder_.get(), &p), "membaca suara");
        decoder_->pkt_timebase = base;
        ok(avcodec_open2(decoder_.get(), d, nullptr), "membaca suara");

        const AVCodec* e = avcodec_find_encoder(AV_CODEC_ID_AAC);
        if (!e) fail("Pembuat suara AAC tidak ada.");
        encoder_.reset(made(avcodec_alloc_context3(e)));
        encoder_->sample_fmt = AV_SAMPLE_FMT_FLTP;
        encoder_->sample_rate = p.sample_rate == 44100 ? 44100 : 48000;
        encoder_->bit_rate = kAudioRate;
        encoder_->time_base = {1, encoder_->sample_rate};
        encoder_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        // Lebih dari dua kanal dijadikan stereo, sama seperti yang terdengar di program edit.
        av_channel_layout_default(&encoder_->ch_layout, std::min(2, std::max(1, p.ch_layout.nb_channels)));
        ok(avcodec_open2(encoder_.get(), e, nullptr), "menyiapkan suara AAC");
        fifo_.reset(made(av_audio_fifo_alloc(AV_SAMPLE_FMT_FLTP, encoder_->ch_layout.nb_channels, 1 << 16)));
        limit_ = until_ == kForever ? INT64_MAX : std::llround(until_ * encoder_->sample_rate);
    }

    bool read(AVPacket* p) {  // paket suara berikutnya dari berkas
        for (;;) {
            av_packet_unref(p);
            const int e = av_read_frame(in_.get(), p);
            if (e == AVERROR_EOF) return false;
            ok(e, "membaca suara");
            if (p->stream_index == stream_) return true;
        }
    }

    bool copyNext(AVPacket* p) {
        const AVRational from = in_->streams[stream_]->time_base;
        const double tick = av_q2d(from);
        while (read(p)) {
            const int64_t at = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
            if (at == AV_NOPTS_VALUE) continue;
            const double begin = double(at) * tick - origin_, length = double(p->duration) * tick;
            // Satu paket sebelum titik mulai ikut disimpan: pembaca AAC memerlukannya, dan MP4 menandainya untuk dilewati.
            if (begin + 2 * length <= 1e-6) continue;
            if (begin >= until_ - 1e-6) { av_packet_unref(p); return false; }
            p->pts = std::max(std::llround(begin / av_q2d(base_)), last_ + 1);
            p->dts = p->pts;
            p->duration = av_rescale_q(p->duration, from, base_);
            // Paket terakhir dipendekkan sampai akhir potongan; kalau tidak, program edit memperlihatkan frame diam di sana.
            if (until_ != kForever) p->duration = std::clamp<int64_t>(std::llround(until_ / av_q2d(base_)) - p->pts, 1, p->duration);
            p->pos = -1;
            last_ = p->pts;
            return true;
        }
        return false;
    }

    void convert(const AVFrame* f) {  // nullptr: mengosongkan sisa
        if (!swr_) {
            if (!f) return;
            SwrContext* raw = nullptr;
            ok(swr_alloc_set_opts2(&raw, &encoder_->ch_layout, AV_SAMPLE_FMT_FLTP, encoder_->sample_rate, &f->ch_layout, AVSampleFormat(f->format), f->sample_rate, 0, nullptr), "mengubah suara");
            swr_.reset(raw);
            // Sebelum waktu nol dipotong, celah diisi sunyi: letak suara terhadap gambar tetap.
            av_opt_set_double(raw, "async", 1, 0);
            av_opt_set_int(raw, "first_pts", 0, 0);
            ok(swr_init(raw), "mengubah suara");
            rate_ = f->sample_rate;
        }
        if (f) {
            if (f->sample_rate != rate_) fail("Format suara berubah di tengah klip.");
            if (f->best_effort_timestamp != AV_NOPTS_VALUE) {
                const double at = double(f->best_effort_timestamp) * av_q2d(decoder_->pkt_timebase) - origin_;
                swr_next_pts(swr_.get(), std::llround(at * rate_) * encoder_->sample_rate);
            }
        }
        int room = swr_get_out_samples(swr_.get(), f ? f->nb_samples : 0) + 256;
        for (;;) {
            Frame out(made(av_frame_alloc()));
            out->format = AV_SAMPLE_FMT_FLTP;
            out->nb_samples = room;
            ok(av_channel_layout_copy(&out->ch_layout, &encoder_->ch_layout), "mengubah suara");
            ok(av_frame_get_buffer(out.get(), 0), "mengubah suara");
            const int n = swr_convert(swr_.get(), out->data, room, f ? const_cast<const uint8_t**>(f->extended_data) : nullptr, f ? f->nb_samples : 0);
            ok(n, "mengubah suara");
            if (n > 0) ok(av_audio_fifo_write(fifo_.get(), reinterpret_cast<void**>(out->data), n), "mengubah suara");
            if (n < room) break;
            f = nullptr;  // celah panjang: ambil sisanya
        }
    }

    bool encodeNext(AVPacket* p) {
        for (;;) {
            const int e = avcodec_receive_packet(encoder_.get(), p);
            if (e >= 0) return true;
            if (e == AVERROR_EOF) return false;
            if (e != AVERROR(EAGAIN)) ok(e, "membuat suara AAC");
            while (!drained_ && av_audio_fifo_size(fifo_.get()) < encoder_->frame_size && made_ + av_audio_fifo_size(fifo_.get()) < limit_) fill(p);
            const int n = int(std::min<int64_t>({av_audio_fifo_size(fifo_.get()), encoder_->frame_size, limit_ - made_}));
            if (n <= 0) { ok(avcodec_send_frame(encoder_.get(), nullptr), "membuat suara AAC"); continue; }
            Frame f(made(av_frame_alloc()));
            f->format = AV_SAMPLE_FMT_FLTP;
            f->nb_samples = n;
            f->sample_rate = encoder_->sample_rate;
            ok(av_channel_layout_copy(&f->ch_layout, &encoder_->ch_layout), "membuat suara AAC");
            ok(av_frame_get_buffer(f.get(), 0), "membuat suara AAC");
            ok(av_audio_fifo_read(fifo_.get(), reinterpret_cast<void**>(f->data), n), "membuat suara AAC");
            f->pts = made_;
            made_ += n;
            ok(avcodec_send_frame(encoder_.get(), f.get()), "membuat suara AAC");
        }
    }

    void fill(AVPacket* p) {  // satu langkah baca
        const bool more = read(p);
        const int sent = avcodec_send_packet(decoder_.get(), more ? p : nullptr);
        av_packet_unref(p);
        if (sent < 0 && sent != AVERROR_INVALIDDATA) ok(sent, "membaca suara");
        Frame f(made(av_frame_alloc()));
        while (avcodec_receive_frame(decoder_.get(), f.get()) >= 0) { convert(f.get()); av_frame_unref(f.get()); }
        if (!more) { convert(nullptr); drained_ = true; }
    }

    Format in_;
    int stream_;
    double origin_, until_;
    mutable AVRational base_{};
    int64_t last_ = INT64_MIN / 2;
    CodecCtx decoder_, encoder_;
    Swr swr_;
    std::unique_ptr<AVAudioFifo, FreeFifo> fifo_;
    int rate_ = 0;
    int64_t made_ = 0, limit_ = 0;
    bool drained_ = false;
};

}  // namespace

fs::path outputPath(const fs::path& source, int target, bool slowmo) {
    return numbered(source.parent_path() / std::format(L"{}fps", target), source.stem().wstring() + outputTail(target, slowmo));
}

struct VideoOut::Impl {
    int gpu = pickGpu();
    Stream copies;                  // harus hidup lebih lama daripada encoder
    fs::path out, part;
    VideoInfo info;
    OutOptions options;
    Coding coding;
    AVRational fps{};
    std::vector<std::string> notes;
    Ref device, pool;
    CodecCtx encoder;
    struct Sound { int source; std::unique_ptr<Audio> audio; AVStream* stream = nullptr; Packet packet{made(av_packet_alloc())}; bool ready = false, done = false; };
    std::vector<Sound> sounds;
    AVFormatContext* file = nullptr;
    AVStream* picture = nullptr;
    Packet packet{made(av_packet_alloc())};
    bool owned = false, complete = false;

    int64_t sent = 0, received = 0, expected = 0;
    int64_t budget = 0, used = 0;   // byte untuk gambar kalau ada batas ukuran

    Impl(const fs::path& o, const fs::path& source, const VideoInfo& v, const OutOptions& opt, double start, double seconds)
        : out(fs::absolute(o)), part(out), info(v), options(opt), coding(codingOf(opt.codec)) {
        part += L".part";
        if (opt.fps.num <= 0 || opt.fps.den <= 0 || opt.maxBytes < 0 || v.width <= 0 || v.height <= 0) throw std::invalid_argument("Pilihan penyimpanan tidak sah.");
        fps = opt.slowmo ? AVRational{60, 1} : AVRational{int(opt.fps.num), int(opt.fps.den)};
        expected = std::max<int64_t>(1, std::llround(v.duration * double(opt.fps.num) / double(opt.fps.den)));
        const double until = start > 0 || seconds > 0 ? v.duration : kForever;
        if (!opt.slowmo && opt.audio) openSounds(source, until);
        if (opt.maxBytes) plan(source, until);
        openEncoder();
        openFile();
    }

    void openSounds(const fs::path& source, double until) {
        std::string changed;
        for (const int s : soundsIn(source)) try {
            sounds.push_back({s, std::make_unique<Audio>(source, s, info.origin, until)});
            const Audio& a = *sounds.back().audio;
            if (!a.copied() && changed.find(a.name()) == changed.npos) changed += (changed.empty() ? "" : ", ") + a.name();
        } catch (const std::runtime_error& e) {
            if (sounds.empty()) throw;
            notes.push_back(std::format("Satu jalur suara tambahan dilewati: {}", e.what()));
        }
        if (sounds.size() > 1) notes.push_back(std::format("Klip ini punya {} jalur suara. Semuanya ikut disimpan; pemutar biasa hanya membunyikan yang pertama.", sounds.size()));
        if (!changed.empty()) notes.push_back(std::format("Suara {} diubah menjadi AAC 320 kbps supaya bisa dibuka program edit.", changed));
    }

    ~Impl() {
        close();
        std::error_code e;
        if (owned && !complete) fs::remove(longPath(part), e);
    }

    void close() {
        if (!file) return;
        if (file->pb) avio_closep(&file->pb);
        avformat_free_context(file);
        file = nullptr;
    }

    double seconds() const { return double(expected) * fps.den / fps.num; }

    void plan(const fs::path& source, double until) {
        int64_t voice = 0;
        for (const Sound& s : sounds) {
            if (!s.audio->copied()) { voice += int64_t((kAudioRate / 8. + 50 * kPacketCost) * (seconds() + .1)); continue; }
            Audio count(source, s.source, info.origin, until);
            const Packet p(made(av_packet_alloc()));
            while (count.next(p.get())) { voice += p->size + kPacketCost; av_packet_unref(p.get()); }
        }
        budget = int64_t(double(options.maxBytes) * .97) - voice - 4096;
        const std::string size = std::format("{:.3g} MB", double(options.maxBytes) / 1e6);
        if (budget <= expected * 2 * kPacketCost) fail(std::format("Batas {} terlalu kecil untuk klip ini. Naikkan batasnya.", size));
        const double rate = double(budget) * 8 / seconds();
        if (rate < .01 * info.width * info.height * av_q2d(fps))
            notes.push_back(std::format("Batas {} berarti hanya {:.1f} Mbps untuk {:.4g} fps, jadi gambar bisa pecah. Naikkan batasnya, turunkan fps, atau potong klipnya.", size, rate / 1e6, av_q2d(fps)));
    }

    // Laju paling tinggi untuk sisa frame. Bagian tenang memakai lebih sedikit, dan sisanya dibagikan ke bagian ramai.
    void setRate() {
        const double left = std::max<double>(double(budget - used), double(budget) * .005);
        // Encoder boleh melebihi lajunya sebanyak isi penyangga, jadi penyangga itu ikut dihitung.
        const double rate = left * 8 / (double(std::max<int64_t>(1, expected - received)) / av_q2d(fps) + kRateBuffer);
        encoder->rc_max_rate = int64_t(std::clamp(rate, 50'000., 400e6));
        encoder->rc_buffer_size = int(double(encoder->rc_max_rate) * kRateBuffer);
    }

    void openEncoder() {
        const std::string what = std::format("{} {}x{} pada {:.4g} fps", coding.name, info.width, info.height, av_q2d(fps));
        if (options.codec == Codec::H264) {
            const int64_t blocks = int64_t((info.width + 15) / 16) * ((info.height + 15) / 16);
            if (av_q2d(fps) * double(blocks) > double(kH264Blocks))
                fail(std::format("H.264 untuk {}x{} paling tinggi {} fps. Turunkan fps, pakai HEVC, atau simpan sebagai slow-mo.", info.width, info.height, kH264Blocks / blocks));
        }
        const AVCodec* c = avcodec_find_encoder_by_name(coding.encoder);
        AVBufferRef* raw = nullptr;
        if (!c || av_hwdevice_ctx_create(&raw, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, AV_CUDA_USE_CURRENT_CONTEXT) < 0)
            fail("Penyimpan video di GPU tidak bisa dimulai. Perbarui driver NVIDIA.");
        device.reset(raw);
        static_cast<AVCUDADeviceContext*>(reinterpret_cast<AVHWDeviceContext*>(raw->data)->hwctx)->stream = copies.s;
        pool.reset(made(av_hwframe_ctx_alloc(device.get())));
        auto& h = *reinterpret_cast<AVHWFramesContext*>(pool->data);
        h.format = AV_PIX_FMT_CUDA;
        h.sw_format = AV_PIX_FMT_NV12;
        h.width = info.width;
        h.height = info.height;
        ok(av_hwframe_ctx_init(pool.get()), "menyiapkan memori GPU");

        encoder.reset(made(avcodec_alloc_context3(c)));
        auto& e = *encoder;
        e.width = info.width;
        e.height = info.height;
        e.pix_fmt = AV_PIX_FMT_CUDA;
        e.hw_frames_ctx = made(av_buffer_ref(pool.get()));
        e.time_base = av_inv_q(fps);
        e.framerate = fps;
        e.gop_size = kGop;
        e.max_b_frames = 0;
        e.sample_aspect_ratio = {int(info.pixel.num), int(info.pixel.den)};
        const ColorInfo& k = info.color;
        e.colorspace = k.bt2020 ? AVCOL_SPC_BT2020_NCL : k.bt601 ? AVCOL_SPC_SMPTE170M : AVCOL_SPC_BT709;
        e.color_primaries = k.primaries ? AVColorPrimaries(k.primaries) : k.bt2020 ? AVCOL_PRI_BT2020 : k.bt601 ? AVCOL_PRI_SMPTE170M : AVCOL_PRI_BT709;
        e.color_trc = k.transfer ? AVColorTransferCharacteristic(k.transfer) : k.bt601 ? AVCOL_TRC_SMPTE170M : AVCOL_TRC_BT709;
        e.color_range = info.color.fullRange ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
        e.flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        e.bit_rate = 0;
        if (budget) setRate();
        for (const auto& [name, v] : {std::pair{"preset", "p4"}, {"tune", "hq"}, {"rc", "vbr"}, {"cq", coding.cq}}) ok(av_opt_set(e.priv_data, name, v, 0), "mengatur encoder");
        if (avcodec_open2(&e, c, nullptr) < 0) fail(std::format("GPU menolak menyimpan {}. Turunkan fps, pakai codec lain, atau simpan sebagai slow-mo.", what));
    }

    void openFile() {
        std::error_code e;
        const fs::path folder = longPath(out.parent_path());
        if (part.filename().native().size() > 255) fail("Nama berkas hasil terlalu panjang untuk Windows. Pendekkan nama klipnya, atau pilih nama hasil lain.");
        fs::create_directories(folder, e);
        if (!fs::is_directory(folder, e)) fail("Folder hasil tidak bisa dibuat. Periksa apakah disknya ada dan boleh ditulis, atau pilih folder lain.");
        // Klip AMV memakai sekitar 0,11 bit per piksel. Ditolak hanya kalau separuhnya pun tidak muat.
        double need = .055 / 8 * info.width * info.height * double(expected);
        if (options.maxBytes) need = std::min(need, double(options.maxBytes));
        if (const auto room = fs::space(folder, e); !e && double(room.available) < need)
            fail(std::format("Ruang disk kurang: perlu sekitar {:.1f} GB, tersisa {:.1f} GB.", need / 1e9, double(room.available) / 1e9));
        if (fs::exists(longPath(part)) && !fs::remove(longPath(part), e)) fail("Berkas hasil ini sedang ditulis oleh proses lain.");
        ok(avformat_alloc_output_context2(&file, nullptr, "mp4", nullptr), "menyiapkan MP4");
        if (const int r = avio_open(&file->pb, urlOf(part).c_str(), AVIO_FLAG_WRITE); r < 0) {
            if (r == AVERROR(ENOSPC)) ok(r, "");
            fail("Folder hasil tidak bisa ditulis.");
        }
        owned = true;

        picture = made(avformat_new_stream(file, nullptr));
        ok(avcodec_parameters_from_context(picture->codecpar, encoder.get()), "menyiapkan MP4");
        if (options.codec == Codec::Hevc) picture->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');  // dikenali lebih banyak program
        picture->time_base = encoder->time_base;
        picture->sample_aspect_ratio = encoder->sample_aspect_ratio;
        picture->avg_frame_rate = picture->r_frame_rate = fps;
        if (info.rotation) {
            auto* sd = made(av_packet_side_data_new(&picture->codecpar->coded_side_data, &picture->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX, 9 * sizeof(int32_t), 0));
            av_display_rotation_set(reinterpret_cast<int32_t*>(sd->data), info.rotation);
        }
        for (Sound& s : sounds) {
            s.stream = made(avformat_new_stream(file, nullptr));
            s.audio->describe(*s.stream);
            s.stream->disposition = &s == &sounds[0] ? AV_DISPOSITION_DEFAULT : 0;
        }
        ok(avformat_write_header(file, nullptr), "menulis kepala MP4");
    }

    void put(AVPacket* p) {
        if (options.fullAfter && avio_tell(file->pb) + p->size > options.fullAfter) ok(AVERROR(ENOSPC), "menulis berkas hasil");
        ok(av_interleaved_write_frame(file, p), "menulis berkas hasil");
        if (file->pb->error < 0) ok(file->pb->error, "menulis berkas hasil");
    }

    void pumpSound(double until) {
        for (Sound& s : sounds) while (!s.done) {
            auto* p = s.packet.get();
            if (!s.ready && !(s.ready = s.audio->next(p))) { s.done = true; break; }
            if (double(p->pts) * av_q2d(s.audio->base()) > until) break;
            av_packet_rescale_ts(p, s.audio->base(), s.stream->time_base);
            p->stream_index = s.stream->index;
            s.ready = false;
            put(p);
        }
    }

    void drain() {
        auto* p = packet.get();
        for (;;) {
            const int e = avcodec_receive_packet(encoder.get(), p);
            if (e == AVERROR(EAGAIN) || e == AVERROR_EOF) return;
            ok(e, "mengodekan gambar");
            ++received;
            used += p->size + kPacketCost;
            pumpSound(double(p->pts) * av_q2d(encoder->time_base) + kAhead);
            p->duration = 1;
            p->stream_index = picture->index;
            av_packet_rescale_ts(p, encoder->time_base, picture->time_base);
            put(p);
        }
    }

    void write(const GpuBuf& nv12) {
        const size_t w = size_t(info.width), h = size_t(info.height);
        if (nv12.bytes != w * h * 3 / 2) throw std::invalid_argument("Ukuran frame tidak cocok dengan ukuran klip.");
        cuda(cudaSetDevice(gpu), "memilih GPU");
        Frame f(made(av_frame_alloc()));
        ok(av_hwframe_get_buffer(pool.get(), f.get(), 0), "menyiapkan memori GPU");
        const auto* from = static_cast<const uint8_t*>(nv12.p);
        cuda(cudaMemcpy2DAsync(f->data[0], size_t(f->linesize[0]), from, w, w, h, cudaMemcpyDeviceToDevice, copies.s), "menyalin frame");
        cuda(cudaMemcpy2DAsync(f->data[1], size_t(f->linesize[1]), from + w * h, w, w, h / 2, cudaMemcpyDeviceToDevice, copies.s), "menyalin warna");
        cuda(cudaStreamSynchronize(copies.s), "menunggu salinan");  // setelah ini pemanggil boleh memakai ulang nv12
        // Laju hanya diganti di awal kelompok keyframe, kira-kira tiap detik: penggantian selalu memulai keyframe baru.
        const int64_t second = std::max<int64_t>(1, std::llround(av_q2d(fps) / kGop)) * kGop;
        if (budget && sent && sent % second == 0) setRate();
        f->pts = sent++;
        ok(avcodec_send_frame(encoder.get(), f.get()), "mengodekan gambar");
        drain();
    }

    fs::path finish() {
        if (!sent) fail("Tidak ada frame untuk disimpan.");
        cuda(cudaSetDevice(gpu), "memilih GPU");
        ok(avcodec_send_frame(encoder.get(), nullptr), "mengodekan gambar");
        drain();
        pumpSound(kForever);
        ok(av_write_trailer(file), "melengkapi berkas hasil");
        ok(avio_closep(&file->pb), "melengkapi berkas hasil");
        close();
        complete = true;  // mulai dari sini isinya utuh, jadi .part tidak lagi dibuang
        const std::wstring stem = out.stem().wstring();
        for (int attempt = 0; !MoveFileExW(longPath(part).c_str(), longPath(out).c_str(), 0); ++attempt) {
            const DWORD e = GetLastError();
            if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) { out = numbered(out.parent_path(), stem); continue; }
            if (attempt == 20) {
                const auto name = part.filename().u8string();
                fail(std::format("Hasilnya lengkap, tetapi tidak bisa diganti namanya. Hapus akhiran .part dari {}.", std::string(name.begin(), name.end())));
            }
            Sleep(100);  // biasanya pemindai virus sedang membukanya
        }
        if (options.maxBytes && int64_t(fs::file_size(longPath(out))) > options.maxBytes)
            notes.push_back(std::format("Hasilnya {:.1f} MB, melewati batas {:.1f} MB.", double(fs::file_size(longPath(out))) / 1e6, double(options.maxBytes) / 1e6));
        return out;
    }
};

VideoOut::VideoOut(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VideoOut::~VideoOut() = default;

std::unique_ptr<VideoOut> VideoOut::create(const fs::path& out, const fs::path& source, const VideoInfo& info, const OutOptions& options, double start, double seconds) {
    av_log_set_level(AV_LOG_QUIET);  // galat disampaikan lewat pengecualian
    return std::unique_ptr<VideoOut>(new VideoOut(std::make_unique<Impl>(out, source, info, options, start, seconds)));
}

void VideoOut::write(const GpuBuf& nv12) { impl_->write(nv12); }
fs::path VideoOut::finish() { return impl_->finish(); }
const fs::path& VideoOut::partial() const { return impl_->part; }
const std::vector<std::string>& VideoOut::notices() const { return impl_->notes; }
