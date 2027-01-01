#include "video_in.h"

#include "ff.h"
#include "to420_ptx.h"

extern "C" {
#include <libavutil/display.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_cuda.h>
#include <libavutil/imgutils.h>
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

struct Unreadable : std::runtime_error { using std::runtime_error::runtime_error; };  // dekoder ini tidak bisa; yang lain mungkin bisa

// Dibaca prosesor, lalu diubah to420.cu. Palet, bit rapat, dan nilai pecahan tidak bisa dibaca kernelnya.
bool convertible(AVPixelFormat f) {
    const auto* d = av_pix_fmt_desc_get(f);
    return d && !(d->flags & (AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_FLOAT | AV_PIX_FMT_FLAG_XYZ | AV_PIX_FMT_FLAG_BAYER)) &&
           d->comp[0].depth <= 16 && d->log2_chroma_w <= 2 && d->log2_chroma_h <= 2 && f != AV_PIX_FMT_UYYVYY411;
}

[[noreturn]] void rejectFormat(AVPixelFormat f) {
    const char* name = av_get_pix_fmt_name(f);
    fail(std::format("Format piksel {} belum didukung.", name ? name : "?"));
}

bool isRgb(AVPixelFormat f) { const auto* d = av_pix_fmt_desc_get(f); return d && d->flags & AV_PIX_FMT_FLAG_RGB; }

bool isFull(AVPixelFormat f) {  // rentang penuh yang tersirat dari format pikselnya
    if (const auto* d = av_pix_fmt_desc_get(f); d && !(d->flags & AV_PIX_FMT_FLAG_RGB) && d->nb_components < 3) return true;
    return f == AV_PIX_FMT_YUVJ420P || f == AV_PIX_FMT_YUVJ422P || f == AV_PIX_FMT_YUVJ444P || f == AV_PIX_FMT_YUVJ440P || f == AV_PIX_FMT_YUVJ411P;
}

void rejectHdr(AVColorTransferCharacteristic trc) {
    if (trc == AVCOL_TRC_SMPTE2084 || trc == AVCOL_TRC_ARIB_STD_B67)
        fail("Video HDR belum didukung. Ubah dulu ke SDR.");
}

[[noreturn]] void rejectInterlaced() { fail("Video interlaced belum didukung. Ubah dulu ke progressive."); }

struct Decoders { const AVCodec *gpu, *cpu; };  // yang kosong tidak bisa dipakai untuk klip ini

Decoders checkStream(const AVCodecParameters& p) {
    rejectHdr(p.color_trc);
    if (const auto* sd = av_packet_side_data_get(p.coded_side_data, p.nb_coded_side_data, AV_PKT_DATA_DOVI_CONF);
        sd && reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(sd->data)->dv_profile == 5)
        fail("Video HDR (Dolby Vision) belum didukung. Ubah dulu ke SDR.");
    if (p.field_order != AV_FIELD_UNKNOWN && p.field_order != AV_FIELD_PROGRESSIVE) rejectInterlaced();
    Decoders c{gpuDecoder(p.codec_id), avcodec_find_decoder(p.codec_id)};
    if (c.cpu == c.gpu && p.codec_id == AV_CODEC_ID_AV1) c.cpu = nullptr;  // dekoder AV1 milik FFmpeg hanya jalan di GPU
    if (const auto f = AVPixelFormat(p.format); const auto* d = av_pix_fmt_desc_get(f)) {
        const bool plain = !(d->flags & AV_PIX_FMT_FLAG_RGB) && d->nb_components >= 3 && d->log2_chroma_w == 1 && d->log2_chroma_h == 1 && d->comp[0].depth <= 10;
        if (!plain) c.gpu = nullptr;
        if (!convertible(f)) { if (!c.gpu) rejectFormat(f); c.cpu = nullptr; }
    }
    if (!c.gpu && !c.cpu) fail(std::format("Format {} tidak bisa dibaca.", avcodec_get_name(p.codec_id)));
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

// AVI dan MOV tanpa kompresi bisa puluhan GB. Kalau setiap frame berdiri sendiri, daftar isi di berkasnya sudah cukup.
bool readTable(const AVFormatContext& f, AVStream& s, Index& ix) {
    const std::string_view kind = f.iformat->name;
    const auto* d = avcodec_descriptor_get(s.codecpar->codec_id);
    if ((kind != "avi" && !kind.starts_with("mov")) || !d || !(d->props & AV_CODEC_PROP_INTRA_ONLY)) return false;
    const int n = avformat_index_get_entries_count(&s);
    const int64_t size = avio_size(f.pb);
    if (n < 1 || s.nb_frames != n || size <= 0) return false;  // tidak lengkap
    for (int i = 0; i < n; ++i) {
        const AVIndexEntry* e = avformat_index_get_entry(&s, i);
        if (!e || e->size <= 0 || e->flags & AVINDEX_DISCARD_FRAME || e->timestamp == AV_NOPTS_VALUE || e->pos + e->size > size) return false;
        ix.pts.push_back(e->timestamp);
        ix.keys.emplace_back(e->timestamp, e->timestamp);
    }
    return true;
}

Index readIndex(const fs::path& file, int stream) {
    const Format f = openFile(file);
    if (stream >= int(f->nb_streams)) fail("Berkas berubah selagi dibaca.");
    AVStream& s = *f->streams[stream];
    const double tick = av_q2d(s.time_base);
    const Packet pkt(made(av_packet_alloc()));
    Index ix;
    int64_t count = 0, lastPts = INT64_MIN, lastDuration = 0;
    bool untimed = false, damaged = false;
    double lastEnd = 0;
    int e = AVERROR_EOF;
    const bool listed = readTable(*f, s, ix);
    if (listed) count = int64_t(ix.pts.size());
    else ix = {};
    while (!listed && (e = av_read_frame(f.get(), pkt.get())) >= 0) {
        const int64_t at = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
        if (at != AV_NOPTS_VALUE) lastEnd = std::max(lastEnd, double(at + pkt->duration) * av_q2d(f->streams[pkt->stream_index]->time_base));
        if (pkt->stream_index == stream) {
            damaged |= (pkt->flags & AV_PKT_FLAG_CORRUPT) != 0;
            if (pkt->size > 0 && !(pkt->flags & AV_PKT_FLAG_DISCARD)) {  // paket kosong di AVI: frame sebelumnya tampil lebih lama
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
    if (!listed && std::string_view(f->iformat->name).starts_with("matroska") && f->duration > 0)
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
    const auto f = AVPixelFormat(p.format);
    c.fullRange = !isRgb(f) && (p.color_range == AVCOL_RANGE_JPEG || (p.color_range == AVCOL_RANGE_UNSPECIFIED && isFull(f)));
    if (!isRgb(f)) switch (p.color_space) {  // RGB diubah ke BT.709 oleh Converter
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

// Gambar di RAM menjadi NV12 (8 bit) atau P010 di GPU.
class Converter {
public:
    Converter() {
        cuda(cudaLibraryLoadData(&library_, kTo420Ptx, nullptr, nullptr, 0, nullptr, nullptr, 0), "menyiapkan pengubah warna");
        if (const auto e = cudaLibraryGetKernel(&kernel_, library_, "to420"); e != cudaSuccess) { cudaLibraryUnload(library_); cuda(e, "menyiapkan pengubah warna"); }
    }
    ~Converter() { cudaLibraryUnload(library_); }
    Converter(const Converter&) = delete;
    Converter& operator=(const Converter&) = delete;

    static int bitsOf(AVPixelFormat f) { return av_pix_fmt_desc_get(f)->comp[0].depth > 8 ? 10 : 8; }

    // Selesai saat kembali, jadi `f` boleh langsung dilepas.
    void run(const AVFrame& f, int w, int h, void* out, cudaStream_t s) {
        const auto format = AVPixelFormat(f.format);
        const AVPixFmtDescriptor& d = *av_pix_fmt_desc_get(format);
        const bool rgb = d.flags & AV_PIX_FMT_FLAG_RGB, gray = d.nb_components < 3;
        int pitch[4]{}, rows[4]{};
        size_t at[4]{}, total = 0;
        for (int i = 0; i < av_pix_fmt_count_planes(format); ++i) {
            const int line = av_image_get_linesize(format, f.width, i);
            if (line <= 0) rejectFormat(format);
            pitch[i] = (line + 3) & ~3;
            rows[i] = i == 1 || i == 2 ? AV_CEIL_RSHIFT(f.height, d.log2_chroma_h) : f.height;
            at[i] = total;
            total += size_t(pitch[i]) * size_t(rows[i]);
        }
        if (!ram_ || bytes_ < total) {
            ram_.reset(); gpu_.reset();
            ram_ = std::make_unique<HostBuf>(total);
            gpu_ = std::make_unique<GpuBuf>(total);
            bytes_ = total;
        }
        for (int i = 0; i < 4 && rows[i]; ++i)  // AVI menyimpan baris dari bawah: linesize negatif
            av_image_copy_plane(static_cast<uint8_t*>(ram_->p) + at[i], pitch[i], f.data[i], f.linesize[i], av_image_get_linesize(format, f.width, i), rows[i]);
        cuda(cudaMemcpyAsync(gpu_->p, ram_->p, total, cudaMemcpyHostToDevice, s), "menyalin frame");

        Picture p{};
        const int deep = bitsOf(format) == 10, big = (d.flags & AV_PIX_FMT_FLAG_BE) != 0;
        for (int i = 0; i < 3; ++i) {
            const AVComponentDescriptor& c = d.comp[gray ? 0 : i];
            const bool sub = i > 0 && !rgb && !gray, wide = c.shift + c.depth > 8;
            p.part[i] = {static_cast<const uint8_t*>(gpu_->p) + at[c.plane] + c.offset + (!wide && big && c.step > 1 && d.comp[0].depth < 8 ? 1 : 0), pitch[c.plane], c.step,
                         c.shift, (1 << c.depth) - 1, wide, big, sub ? d.log2_chroma_w : 0, sub ? d.log2_chroma_h : 0,
                         sub ? AV_CEIL_RSHIFT(f.width, d.log2_chroma_w) : f.width, sub ? AV_CEIL_RSHIFT(f.height, d.log2_chroma_h) : f.height};
        }
        const double most = deep ? 1023 : 255, unit = deep ? 4 : 1;
        if (rgb) {
            const LumaWeights k = weightsOf({});
            const double in[3]{1. / p.part[0].mask, 1. / p.part[1].mask, 1. / p.part[2].mask}, luma[3]{k.r, k.g, k.b};
            for (int i = 0; i < 3; ++i) {
                p.to[0][i] = float(luma[i] * in[i] * 219 * unit);
                p.to[1][i] = float(((i == 2) - luma[i]) / (2 * (1 - k.b)) * in[i] * 224 * unit);
                p.to[2][i] = float(((i == 0) - luma[i]) / (2 * (1 - k.r)) * in[i] * 224 * unit);
            }
            p.to[0][3] = float(16 * unit);
            p.to[1][3] = p.to[2][3] = float(128 * unit);
        } else {
            // Rentang terbatas digeser bitnya, rentang penuh direntangkan; titik tengah warna tetap di tengah.
            const bool full = f.color_range == AVCOL_RANGE_JPEG || (f.color_range == AVCOL_RANGE_UNSPECIFIED && isFull(format));
            const double scale = full ? most / p.part[0].mask : (most + 1) / (double(p.part[0].mask) + 1);
            const double middle = (most + 1) / 2;
            p.to[0][0] = float(scale);
            if (!gray) p.to[1][1] = p.to[2][2] = float(scale);
            p.to[1][3] = p.to[2][3] = float(gray ? middle : middle - scale * (double(p.part[1].mask) + 1) / 2);
        }
        p.w = w; p.h = h; p.left = int(f.crop_left); p.top = int(f.crop_top); p.rgb = rgb; p.deep = deep;
        void* args[] = {&p, &out};
        cuda(cudaLaunchKernel(static_cast<const void*>(kernel_), dim3(unsigned(w / 2 + 15) / 16, unsigned(h / 2 + 15) / 16), dim3(16, 16), args, 0, s), "mengubah warna");
        cuda(cudaStreamSynchronize(s), "mengubah warna");
    }

private:
    struct Part { const uint8_t* data; int pitch, step, shift, mask, wide, swapped, across, down, w, h; };  // sama dengan to420.cu
    struct Picture { Part part[3]; float to[3][4]; int w, h, left, top, rgb, deep; };
    cudaLibrary_t library_{};
    cudaKernel_t kernel_{};
    std::unique_ptr<HostBuf> ram_;
    std::unique_ptr<GpuBuf> gpu_;
    size_t bytes_ = 0;
};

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
    bool soft = false;              // dibuka prosesor
    std::unique_ptr<Converter> converter;
    AVPixelFormat softFormat = AV_PIX_FMT_NONE;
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
        if (soft) decoder->thread_count = 0;  // semua inti
        else {
            decoder->hw_device_ctx = made(av_buffer_ref(device.get()));
            decoder->get_format = onlyCuda;
            decoder->thread_count = 1;
        }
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
        throw Unreadable(std::format("Klip ini tidak bisa dibaca ({}, {}x{}).", avcodec_get_name(p.codec_id), p.width, p.height));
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
            while ((r = av_read_frame(format.get(), packet.get())) >= 0 && (packet->stream_index != stream || packet->size <= 0)) av_packet_unref(packet.get());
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
        if (!soft && (frame->format != AV_PIX_FMT_CUDA || !frame->hw_frames_ctx)) unreadable();
        const auto sw = soft ? AVPixelFormat(frame->format) : reinterpret_cast<AVHWFramesContext*>(frame->hw_frames_ctx->data)->sw_format;
        if (soft ? !convertible(sw) : sw != AV_PIX_FMT_NV12 && sw != AV_PIX_FMT_P010LE) rejectFormat(sw);
        if (soft && softFormat == AV_PIX_FMT_NONE) softFormat = sw;
        if (frame->flags & AV_FRAME_FLAG_INTERLACED) rejectInterlaced();
        rejectHdr(frame->color_trc);
        const int w = (frame->width - int(frame->crop_left + frame->crop_right)) & ~1;
        const int h = (frame->height - int(frame->crop_top + frame->crop_bottom)) & ~1;
        const int bits = soft ? Converter::bitsOf(sw) : sw == AV_PIX_FMT_NV12 ? 8 : 10;
        if (!info.width) { info.width = w; info.height = h; info.bits = bits; }
        if (w != info.width || h != info.height || bits != info.bits || (soft && sw != softFormat)) fail("Ukuran atau format gambar berubah di tengah klip.");

        const size_t unit = bits == 8 ? 1 : 2, row = size_t(w) * unit, left = frame->crop_left * unit;
        std::shared_ptr<GpuFrame> out(new GpuFrame{GpuBuf(picture ? row * h * 3 / 2 : 0), 0, 0, 0});
        if (!picture) return out;
        if (soft) {
            if (!converter) converter = std::make_unique<Converter>();
            converter->run(*frame, w, h, out->nv12.p, copies.s);
            return out;
        }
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
    const Decoders codecs = checkStream(p);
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
    auto begin = [&](const AVCodec* codec) {
        m.start(codec, seek);
        m.advance();
        if (seek && (!m.ahead || m.ahead->at != m.from)) {  // lompatannya kelewatan: baca dari awal
            m.reopen();
            m.start(codec, false);
            m.advance();
        }
    };
    bool tried = false;
    if (codecs.gpu) try { begin(codecs.gpu); tried = true; } catch (const Unreadable&) { if (!codecs.cpu) throw; }
    if (!tried) {  // misalnya H.264 10 bit: NVDEC tidak mengenalnya
        m.soft = true;
        m.info = {};
        m.reopen();
        begin(codecs.cpu);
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
    const AVCodecParameters& now = *m.format->streams[m.stream]->codecpar;  // berkasnya mungkin sudah dibuka ulang
    v.color = colorOf(now, v.height);
    v.rotation = rotationOf(now);
    // Rasio yang tidak masuk akal diabaikan: lebih baik gambar apa adanya daripada gepeng.
    if (const AVRational a = av_guess_sample_aspect_ratio(m.format.get(), m.format->streams[m.stream], nullptr); a.num > 0 && a.den > 0 && av_q2d(a) > .1 && av_q2d(a) < 10)
        v.pixel = reduced(a.num, a.den);
    if (const auto* d = m.soft ? av_pix_fmt_desc_get(m.softFormat) : nullptr; v.bits == 10)
        v.notices.push_back(std::format("Klip ini {} bit. Hasilnya disimpan 8 bit.", d ? d->comp[0].depth : 10));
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
