#include "video_in.h"

#include "ff.h"

extern "C" {
#include <libavutil/display.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_cuda.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>

namespace fs = std::filesystem;

namespace {

using namespace ff;

constexpr double kJitter = 0.001;   // MKV mencatat milidetik bulat
constexpr double kEdge = 0.0001;    // toleransi batas potongan

const AVCodec* gpuDecoder(AVCodecID id) {
    void* it = nullptr;
    while (const AVCodec* c = av_codec_iterate(&it)) {
        // Pembaca "cuvid" punya setelan sendiri; yang dipakai adalah pembaca biasa dengan NVDEC.
        if (c->id != id || !av_codec_is_decoder(c) || std::string_view(c->name).ends_with("_cuvid")) continue;
        for (int i = 0; const AVCodecHWConfig* h = avcodec_get_hw_config(c, i); ++i)
            if (h->device_type == AV_HWDEVICE_TYPE_CUDA && h->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) return c;
    }
    return nullptr;
}

void rejectHdr(AVColorTransferCharacteristic trc) {
    if (trc == AVCOL_TRC_SMPTE2084 || trc == AVCOL_TRC_ARIB_STD_B67)
        fail("Video HDR belum didukung. Ubah dulu ke SDR.");
}

[[noreturn]] void rejectInterlaced() { fail("Video interlaced belum didukung. Ubah dulu ke progressive."); }

const AVCodec* checkStream(const AVCodecParameters& p) {
    rejectHdr(p.color_trc);
    if (const auto* sd = av_packet_side_data_get(p.coded_side_data, p.nb_coded_side_data, AV_PKT_DATA_DOVI_CONF);
        sd && reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(sd->data)->dv_profile == 5)
        fail("Video HDR (Dolby Vision) belum didukung. Ubah dulu ke SDR.");
    if (p.field_order != AV_FIELD_UNKNOWN && p.field_order != AV_FIELD_PROGRESSIVE) rejectInterlaced();
    if (const auto* d = av_pix_fmt_desc_get(AVPixelFormat(p.format))) {
        if (d->flags & AV_PIX_FMT_FLAG_RGB || (d->nb_components >= 3 && d->log2_chroma_w == 0))
            fail("Warna 4:4:4 atau RGB belum didukung. Ubah dulu ke 4:2:0.");
        if (d->nb_components >= 3 && d->log2_chroma_h == 0) fail("Warna 4:2:2 belum didukung. Ubah dulu ke 4:2:0.");
        if (d->comp[0].depth > 10) fail(std::format("Video {} bit belum didukung. Batasnya 10 bit.", d->comp[0].depth));
    }
    const AVCodec* c = gpuDecoder(p.codec_id);
    if (!c) fail(std::format("GPU tidak bisa membaca format {}.", avcodec_get_name(p.codec_id)));
    return c;
}

// Daftar waktu semua frame, dibaca dari paket tanpa membuka gambarnya.
struct Index {
    std::vector<int64_t> pts;       // urut; kosong kalau berkas tidak mencatat waktu
    std::vector<double> time;       // dari frame pertama
    std::vector<std::pair<int64_t, int64_t>> keys;  // pts dan waktu lompat tiap keyframe
    double first = 0, end = 0;      // waktu frame pertama di berkas; akhir frame terakhir dari frame pertama
    Rational fps;
    bool variable = false;
};

Rational reduced(int64_t n, int64_t d) {
    int a, b;
    av_reduce(&a, &b, n, d, INT_MAX);
    return {a, b};
}

Index readIndex(const fs::path& file, int stream) {
    const Format f = openFile(file);
    if (stream >= int(f->nb_streams)) fail("Berkas berubah selagi dibaca.");
    const AVStream& s = *f->streams[stream];
    const double tick = av_q2d(s.time_base);
    const Packet pkt(made(av_packet_alloc()));
    Index ix;
    int64_t count = 0, lastPts = INT64_MIN, lastDuration = 0;
    bool untimed = false, damaged = false;
    double lastEnd = 0;
    int e;
    while ((e = av_read_frame(f.get(), pkt.get())) >= 0) {
        const int64_t at = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
        if (at != AV_NOPTS_VALUE) lastEnd = std::max(lastEnd, double(at + pkt->duration) * av_q2d(f->streams[pkt->stream_index]->time_base));
        if (pkt->stream_index == stream) {
            damaged |= (pkt->flags & AV_PKT_FLAG_CORRUPT) != 0;
            if (!(pkt->flags & AV_PKT_FLAG_DISCARD)) {
                ++count;
                if (pkt->pts == AV_NOPTS_VALUE) untimed = true;
                else {
                    ix.pts.push_back(pkt->pts);
                    if (pkt->pts > lastPts) { lastPts = pkt->pts; lastDuration = pkt->duration; }
                    if (pkt->flags & AV_PKT_FLAG_KEY) ix.keys.emplace_back(pkt->pts, pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts);
                }
            }
        }
        av_packet_unref(pkt.get());
    }
    // MKV yang terpotong dilaporkan sebagai habis biasa, jadi panjangnya dibandingkan dengan yang tertulis di kepala berkas.
    if (std::string_view(f->iformat->name).starts_with("matroska") && f->duration > 0)
        damaged |= double(f->duration) / AV_TIME_BASE - lastEnd > 0.25;
    if (e != AVERROR_EOF || damaged) fail("Klip terpotong atau tidak bisa dibaca sampai habis. Salin atau ekspor ulang klipnya.");
    if (!count) fail("Klip tidak berisi gambar.");

    const AVRational nominal = s.r_frame_rate.num > 0 ? s.r_frame_rate : s.avg_frame_rate;
    if (untimed) {
        if (nominal.num <= 0) fail("Klip tidak mencatat waktu frame maupun fps.");
        ix.pts.clear();
        ix.keys.clear();
        ix.fps = {nominal.num, nominal.den};
        ix.time.resize(size_t(count));
        for (size_t k = 0; k < ix.time.size(); ++k) ix.time[k] = double(k) * nominal.den / nominal.num;
        ix.end = double(count) * nominal.den / nominal.num;
        return ix;
    }

    std::sort(ix.pts.begin(), ix.pts.end());
    ix.pts.erase(std::unique(ix.pts.begin(), ix.pts.end()), ix.pts.end());
    std::sort(ix.keys.begin(), ix.keys.end());
    const size_t n = ix.pts.size();
    ix.first = double(ix.pts[0]) * tick;
    ix.time.resize(n);
    for (size_t k = 0; k < n; ++k) ix.time[k] = double(ix.pts[k] - ix.pts[0]) * tick;

    // Tempat tiap frame di jarak tetap `r`. Kosong kalau ada yang meleset lebih dari kJitter.
    auto onGrid = [&](Rational r) -> std::optional<std::vector<int64_t>> {
        std::vector<int64_t> at(n);
        for (size_t k = 0; k < n; ++k) {
            at[k] = std::llround(ix.time[k] * double(r.num) / double(r.den));
            const double off = std::abs(ix.time[k] - double(at[k]) * double(r.den) / double(r.num));
            if (off > kJitter + 1e-9 || (k && at[k] <= at[k - 1])) return {};
        }
        return at;
    };
    auto snap = [&](Rational r, const std::vector<int64_t>& at) {
        for (size_t k = 0; k < n; ++k) ix.time[k] = double(at[k]) * double(r.den) / double(r.num);
    };

    std::vector<Rational> rates;
    if (nominal.num > 0) rates.push_back({nominal.num, nominal.den});
    if (n > 1) {
        const double mean = double(n - 1) / ix.time.back();
        if (const auto w = std::llround(mean); w > 0) rates.push_back({w, 1});
        if (const auto w = std::llround(mean * 1.001); w > 0) rates.push_back(reduced(w * 1000, 1001));
    }
    if (s.avg_frame_rate.num > 0) rates.push_back({s.avg_frame_rate.num, s.avg_frame_rate.den});
    for (const Rational r : rates)
        if (const auto at = onGrid(r); at && at->back() == int64_t(n) - 1) {
            snap(r, *at);
            ix.fps = r;
            ix.end = double(n) * double(r.den) / double(r.num);
            return ix;
        }

    if (n < 2) fail("Klip tidak mencatat fps.");
    ix.variable = true;
    // Jarak yang lebih rapat dari 4 ms selalu "cocok", jadi tidak dipakai untuk merapikan.
    if (!rates.empty() && rates[0].num <= 250 * rates[0].den)
        if (const auto at = onGrid(rates[0])) snap(rates[0], *at);
    const double tail = lastDuration > 0 ? double(lastDuration) * tick : ix.time[n - 1] - ix.time[n - 2];
    ix.end = ix.time.back() + tail;
    ix.fps = reduced(std::llround(double(n) / ix.end * 1000), 1000);
    return ix;
}

ColorInfo colorOf(const AVCodecParameters& p, int height) {
    ColorInfo c;
    c.fullRange = p.color_range == AVCOL_RANGE_JPEG;
    switch (p.color_space) {
        case AVCOL_SPC_BT470BG: case AVCOL_SPC_SMPTE170M: case AVCOL_SPC_SMPTE240M: case AVCOL_SPC_FCC: c.bt601 = true; break;
        case AVCOL_SPC_BT2020_NCL: case AVCOL_SPC_BT2020_CL: c.bt2020 = true; break;
        case AVCOL_SPC_UNSPECIFIED: c.bt601 = height < 720; break;
        default: break;
    }
    if (p.color_primaries != AVCOL_PRI_UNSPECIFIED) c.primaries = p.color_primaries;
    if (p.color_trc != AVCOL_TRC_UNSPECIFIED) c.transfer = p.color_trc;
    return c;
}

int rotationOf(const AVCodecParameters& p) {
    const auto* sd = av_packet_side_data_get(p.coded_side_data, p.nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 9 * sizeof(int32_t)) return 0;
    const double ccw = av_display_rotation_get(reinterpret_cast<const int32_t*>(sd->data));
    return std::isnan(ccw) ? 0 : int((360 - std::lround(ccw) % 360) % 360);
}

AVPixelFormat onlyCuda(AVCodecContext*, const AVPixelFormat* list) {
    for (; *list != AV_PIX_FMT_NONE; ++list)
        if (*list == AV_PIX_FMT_CUDA) return AV_PIX_FMT_CUDA;
    return AV_PIX_FMT_NONE;  // tidak pernah pindah ke CPU
}

}  // namespace

struct VideoIn::Impl {
    int gpu = pickGpu();
    Stream copies;                  // harus hidup lebih lama daripada pembaca
    fs::path file;
    VideoInfo info;
    Index ix;
    size_t from = 0, to = 0;        // potongan yang diminta, dalam nomor frame berkas
    int stream = 0;
    Format format;
    Ref device;
    CodecCtx decoder;
    Packet packet{made(av_packet_alloc())};
    Frame frame{made(av_frame_alloc())};
    int64_t counted = 0;            // untuk berkas tanpa catatan waktu
    std::optional<size_t> last;
    bool flushed = false;

    struct Ready { std::shared_ptr<GpuFrame> frame; size_t at; };
    std::optional<Ready> ahead;     // satu frame di depan, supaya lama tampil frame diketahui
    double base = 0;
    size_t first = 0;               // nomor frame berkas untuk index 0
    const std::function<bool(int64_t, int64_t)>* wanted = nullptr;
    int64_t delivered = 0;

    void start(const AVCodec* codec, bool seek) {
        ahead.reset();
        last.reset();
        flushed = false;
        counted = 0;
        decoder.reset(made(avcodec_alloc_context3(codec)));
        if (avcodec_parameters_to_context(decoder.get(), format->streams[stream]->codecpar) < 0) fail("Keterangan klip rusak.");
        decoder->pkt_timebase = format->streams[stream]->time_base;
        decoder->hw_device_ctx = made(av_buffer_ref(device.get()));
        decoder->get_format = onlyCuda;
        decoder->thread_count = 1;
        decoder->apply_cropping = 0;  // FFmpeg mengabaikan potongan kiri dan atas di jalur GPU
        if (avcodec_open2(decoder.get(), codec, nullptr) < 0) unreadable();
        if (seek) jump();
    }

    // Ke keyframe terakhir yang tidak melewati `from`.
    void jump() {
        auto key = std::upper_bound(ix.keys.begin(), ix.keys.end(), std::pair(ix.pts[from], INT64_MAX));
        if (key == ix.keys.begin()) return;
        if (av_seek_frame(format.get(), stream, std::prev(key)->second, AVSEEK_FLAG_BACKWARD) < 0) reopen();
    }

    void reopen() { format = openFile(file); }

    [[noreturn]] void unreadable() const {
        const auto& p = *format->streams[stream]->codecpar;
        fail(std::format("GPU tidak bisa membaca klip ini ({}, {}x{}).", avcodec_get_name(p.codec_id), p.width, p.height));
    }

    [[noreturn]] void broken() const {
        if (!last && !ahead) unreadable();
        fail(std::format("Klip rusak di sekitar detik {:.1f}.", ix.time[last.value_or(from)]));
    }

    // Mengisi `frame` dengan gambar berikutnya. false = habis.
    bool decode() {
        for (;;) {
            av_frame_unref(frame.get());
            const int e = avcodec_receive_frame(decoder.get(), frame.get());
            if (e == AVERROR_EOF) return false;
            if (e >= 0) {
                if (frame->flags & AV_FRAME_FLAG_CORRUPT || frame->decode_error_flags) broken();
                return true;
            }
            if (e != AVERROR(EAGAIN) || flushed) broken();
            int r;
            while ((r = av_read_frame(format.get(), packet.get())) >= 0 && packet->stream_index != stream) av_packet_unref(packet.get());
            if (r < 0 && r != AVERROR_EOF) broken();
            flushed = r < 0;
            const int sent = avcodec_send_packet(decoder.get(), flushed ? nullptr : packet.get());
            av_packet_unref(packet.get());
            if (sent < 0) broken();
        }
    }

    // Nomor frame di berkas. Kosong untuk frame yang waktunya mundur atau berulang.
    std::optional<size_t> locate() {
        size_t at;
        if (ix.pts.empty()) at = size_t(counted++);
        else {
            const int64_t t = frame->best_effort_timestamp;
            if (t == AV_NOPTS_VALUE) return {};
            at = size_t(std::lower_bound(ix.pts.begin(), ix.pts.end(), t) - ix.pts.begin());
            if (at > 0 && (at == ix.pts.size() || t - ix.pts[at - 1] < ix.pts[at] - t)) --at;
        }
        if (at >= ix.time.size() || (last && at <= *last)) return {};
        last = at;
        return at;
    }

    std::shared_ptr<GpuFrame> copy(bool picture) {
        if (frame->format != AV_PIX_FMT_CUDA || !frame->hw_frames_ctx) unreadable();
        const auto sw = reinterpret_cast<AVHWFramesContext*>(frame->hw_frames_ctx->data)->sw_format;
        if (sw != AV_PIX_FMT_NV12 && sw != AV_PIX_FMT_P010LE) fail(std::format("Format piksel {} belum didukung.", av_get_pix_fmt_name(sw)));
        if (frame->flags & AV_FRAME_FLAG_INTERLACED) rejectInterlaced();
        rejectHdr(frame->color_trc);
        const int w = (frame->width - int(frame->crop_left + frame->crop_right)) & ~1;
        const int h = (frame->height - int(frame->crop_top + frame->crop_bottom)) & ~1;
        const int bits = sw == AV_PIX_FMT_NV12 ? 8 : 10;
        if (!info.width) { info.width = w; info.height = h; info.bits = bits; }
        if (w != info.width || h != info.height || bits != info.bits) fail("Ukuran atau format gambar berubah di tengah klip.");

        const size_t unit = bits == 8 ? 1 : 2, row = size_t(w) * unit, left = frame->crop_left * unit;
        std::shared_ptr<GpuFrame> out(new GpuFrame{GpuBuf(picture ? row * h * 3 / 2 : 0), 0, 0, 0});
        if (!picture) return out;
        auto* dst = static_cast<uint8_t*>(out->nv12.p);
        const size_t stride = size_t(frame->linesize[0]), strideC = size_t(frame->linesize[1]);
        cuda(cudaMemcpy2DAsync(dst, row, frame->data[0] + frame->crop_top * stride + left, stride, row, size_t(h),
                               cudaMemcpyDeviceToDevice, copies.s), "menyalin frame");
        cuda(cudaMemcpy2DAsync(dst + row * h, row, frame->data[1] + frame->crop_top / 2 * strideC + left, strideC, row, size_t(h) / 2,
                               cudaMemcpyDeviceToDevice, copies.s), "menyalin warna");
        cuda(cudaStreamSynchronize(copies.s), "menunggu salinan");  // setelah ini gambar NVDEC boleh dilepas
        return out;
    }

    void advance() {
        ahead.reset();
        while (decode()) {
            const size_t after = last ? *last + 1 : 0;
            const auto at = locate();
            if (!at || *at < from) continue;
            if (*at >= to) return;
            ahead = Ready{copy(!wanted || !*wanted || (*wanted)(int64_t(std::max(after, from) - first), int64_t(*at - first))), *at};
            return;
        }
    }

    double endOf(size_t at) const { return at < ix.time.size() ? ix.time[at] : ix.end; }
};

VideoIn::VideoIn(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VideoIn::~VideoIn() = default;

std::unique_ptr<VideoIn> VideoIn::open(const fs::path& file, double start, double seconds) {
    av_log_set_level(AV_LOG_QUIET);  // galat disampaikan lewat pengecualian
    auto impl = std::make_unique<Impl>();
    auto& m = *impl;
    m.file = file;
    m.reopen();
    m.stream = av_find_best_stream(m.format.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (m.stream < 0 || m.format->streams[m.stream]->disposition & AV_DISPOSITION_ATTACHED_PIC) fail("Berkas ini bukan video.");
    const AVCodecParameters& p = *m.format->streams[m.stream]->codecpar;
    const AVCodec* codec = checkStream(p);
    m.ix = readIndex(file, m.stream);

    const auto& time = m.ix.time;
    auto frameAt = [&](double t) { return size_t(std::lower_bound(time.begin(), time.end(), t - kEdge) - time.begin()); };
    m.from = frameAt(start);
    m.to = seconds > 0 ? frameAt(start + seconds) : time.size();
    if (m.from >= time.size()) fail(std::format("Titik mulai {:.1f} dtk melewati akhir klip ({:.1f} dtk).", start, m.ix.end));
    if (m.from >= m.to) fail("Potongan yang diminta tidak berisi frame.");

    AVBufferRef* device = nullptr;
    if (av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, AV_CUDA_USE_CURRENT_CONTEXT) < 0)
        fail("Pembaca video di GPU tidak bisa dimulai. Perbarui driver NVIDIA.");
    m.device.reset(device);
    static_cast<AVCUDADeviceContext*>(reinterpret_cast<AVHWDeviceContext*>(device->data)->hwctx)->stream = m.copies.s;

    const bool seek = m.from > 0 && !m.ix.pts.empty();
    m.start(codec, seek);
    m.advance();
    if (seek && (!m.ahead || m.ahead->at != m.from)) {  // lompatannya kelewatan: baca dari awal
        m.reopen();
        m.start(codec, false);
        m.advance();
    }
    if (!m.ahead) fail("Tidak ada frame yang bisa dibaca dari potongan ini.");

    m.first = m.ahead->at;
    m.base = time[m.first];
    auto& v = m.info;
    v.fps = m.ix.fps;
    v.variableFps = m.ix.variable;
    v.frames = int64_t(m.to - m.ahead->at);
    v.origin = m.ix.first + m.base;
    v.duration = m.endOf(m.to) - m.base;
    v.color = colorOf(p, v.height);
    v.rotation = rotationOf(p);
    // Rasio yang tidak masuk akal diabaikan: lebih baik gambar apa adanya daripada gepeng.
    if (const AVRational a = av_guess_sample_aspect_ratio(m.format.get(), m.format->streams[m.stream], nullptr); a.num > 0 && a.den > 0 && av_q2d(a) > .1 && av_q2d(a) < 10)
        v.pixel = reduced(a.num, a.den);
    if (v.bits == 10) v.notices.push_back("Klip ini 10 bit. Hasilnya disimpan 8 bit.");
    return std::unique_ptr<VideoIn>(new VideoIn(std::move(impl)));
}

const VideoInfo& VideoIn::info() const { return impl_->info; }

std::shared_ptr<GpuFrame> VideoIn::next() {
    auto& m = *impl_;
    m.wanted = &wanted;
    if (!m.ahead) return nullptr;
    cuda(cudaSetDevice(m.gpu), "memilih GPU");
    auto [frame, at] = std::move(*m.ahead);
    m.advance();
    frame->index = m.delivered++;
    frame->time = m.ix.time[at] - m.base;
    frame->duration = m.endOf(m.ahead ? m.ahead->at : m.to) - m.base - frame->time;
    return frame;
}

std::vector<double> VideoIn::times() const {
    const auto& m = *impl_;
    std::vector<double> t;
    t.reserve(m.to - m.first + 1);
    for (size_t i = m.first; i <= m.to; ++i) t.push_back(m.endOf(i) - m.base);
    return t;
}

int64_t VideoIn::keyBefore(int64_t index) const {
    const auto& m = *impl_;
    if (m.ix.pts.empty()) return 0;
    const auto key = std::upper_bound(m.ix.keys.begin(), m.ix.keys.end(), std::pair(m.ix.pts[m.first + size_t(index)], INT64_MAX));
    if (key == m.ix.keys.begin()) return 0;
    const auto at = std::lower_bound(m.ix.pts.begin(), m.ix.pts.end(), std::prev(key)->first) - m.ix.pts.begin();
    return std::max<int64_t>(0, at - int64_t(m.first));
}

void VideoIn::seek(int64_t index) {
    auto& m = *impl_;
    m.wanted = &wanted;
    cuda(cudaSetDevice(m.gpu), "memilih GPU");
    m.from = std::min(m.first + size_t(std::max<int64_t>(0, index)), m.to - 1);
    const AVCodec* codec = m.decoder->codec;
    if (!m.ix.pts.empty()) {
        m.ahead.reset();
        m.last.reset();
        m.flushed = false;
        avcodec_flush_buffers(m.decoder.get());  // jauh lebih cepat daripada membuka pembaca baru
        m.jump();
        m.advance();
    }
    if (m.ix.pts.empty() || !m.ahead || m.ahead->at != m.from) {
        m.reopen();
        m.start(codec, false);
        m.advance();
    }
    m.delivered = m.ahead ? int64_t(m.ahead->at - m.first) : index;
}
