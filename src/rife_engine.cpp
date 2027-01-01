#include "rife_engine.h"

#include "engine_base.h"

#include <immintrin.h>

#include <atomic>
#include <cstring>
#include <format>

namespace fs = std::filesystem;

namespace {

// Model berukuran tetap, dari yang terkecil. Dibuat tools/export_rife.py; ukuran lain ditambal ke yang terdekat.
struct Size { int w, h; };
constexpr Size kModels[] = {{1280, 768}, {1920, 1088}, {1088, 1920}, {2560, 1472}, {1472, 2560}, {3840, 2176}, {2176, 3840}};

Size modelFor(const EngineOptions& o) {
    for (const Size s : kModels) if (o.width <= s.w && o.height <= s.h) return s;
    throw std::runtime_error(std::format("RIFE belum mendukung ukuran {}x{}. Batasnya 3840x2160, atau 2160x3840 untuk video tegak.", o.width, o.height));
}

ColorSpec specOf(const EngineOptions& o) {
    const Size s = modelFor(o);
    return {.width = o.width, .height = o.height, .bits = o.bits, .color = o.color, .modelWidth = s.w, .modelHeight = s.h};
}

fs::path fileOf(const fs::path& models, const char* part, const EngineOptions& o) {
    const Size s = modelFor(o);
    return models / std::format("4.22.lite_{}{}.onnx", part, s.w == 1920 ? "" : std::format("_{}x{}", s.w, s.h));
}

struct RifeFeatures final : Features {
    GpuBuf img, feat;
    RifeFeatures(size_t imgBytes, size_t featBytes) : img(imgBytes), feat(featBytes) {}
    uint64_t id = next()++;  // alamat bisa dipakai ulang, nomor tidak

private:
    static std::atomic<uint64_t>& next() { static std::atomic<uint64_t> n{1}; return n; }
};

}  // namespace

struct RifeEngine::Impl : EngineBase {
    const size_t imgBytes = colors.rgbBytes, featBytes = imgBytes / 3 * 4;  // fp16: 3 kanal gambar, 4 kanal ciri
    Net encoder, flow;
    GpuBuf img{imgBytes}, feat{featBytes};
    GpuBuf in[4]{GpuBuf{imgBytes}, GpuBuf{imgBytes}, GpuBuf{featBytes}, GpuBuf{featBytes}};
    GpuBuf t{4}, out{imgBytes};
    HostBuf hostT{4};
    uint64_t loaded[2]{};

    Impl(const fs::path& models, const fs::path& cache, const EngineOptions& o)
        : EngineBase(cache, specOf(o)), encoder(loader.loadOnnx(fileOf(models, "encode", o))),
          flow(loader.loadOnnx(fileOf(models, o.halfFlow ? "flow-setengah" : "flow", o))) {
        encoder.bind("img", img.p);
        encoder.bind("feat", feat.p);
        const char* names[] = {"img0", "img1", "f0", "f1"};
        for (int i = 0; i < 4; ++i) flow.bind(names[i], in[i].p);
        flow.bind("t", t.p);
        flow.bind("out", out.p);
    }
};

RifeEngine::RifeEngine(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
RifeEngine::~RifeEngine() = default;

std::unique_ptr<RifeEngine> RifeEngine::create(const fs::path& models, const fs::path& cache, const EngineOptions& options) {
    return std::unique_ptr<RifeEngine>(new RifeEngine(std::make_unique<Impl>(models, cache, options)));
}

size_t RifeEngine::nv12Bytes() const { return impl_->colors.nv12Bytes; }

SmallLuma RifeEngine::small(const GpuFrame& frame) { return impl_->small(frame); }
void RifeEngine::original(const GpuFrame& frame, GpuBuf& nv12Out) { impl_->original(frame, nv12Out); }

std::shared_ptr<Features> RifeEngine::encode(const GpuFrame& frame) {
    auto& m = *impl_;
    m.colors.toRgb(frame.nv12, m.img, m.stream.s);
    m.encoder.run(m.stream.s, "encode");
    auto f = std::make_shared<RifeFeatures>(m.imgBytes, m.featBytes);
    m.copy(f->img.p, m.img.p, m.imgBytes, cudaMemcpyDeviceToDevice);
    m.copy(f->feat.p, m.feat.p, m.featBytes, cudaMemcpyDeviceToDevice);
    m.wait();
    return f;
}

void RifeEngine::interpolate(const Features& a, const Features& b, float t, GpuBuf& nv12Out) {
    auto& m = *impl_;
    m.checkRequest(t, nv12Out);
    const RifeFeatures* pair[] = {&own<RifeFeatures>(a), &own<RifeFeatures>(b)};
    for (int i = 0; i < 2; ++i) {
        if (m.loaded[i] == pair[i]->id) continue;
        m.loaded[i] = 0;
        m.copy(m.in[i].p, pair[i]->img.p, m.imgBytes, cudaMemcpyDeviceToDevice);
        m.copy(m.in[i + 2].p, pair[i]->feat.p, m.featBytes, cudaMemcpyDeviceToDevice);
        m.loaded[i] = pair[i]->id;
    }
    const auto half = uint16_t(_mm_cvtsi128_si32(_mm_cvtps_ph(_mm_set_ss(t), _MM_FROUND_TO_NEAREST_INT)));
    std::memcpy(m.hostT.p, &half, sizeof half);
    m.copy(m.t.p, m.hostT.p, sizeof half, cudaMemcpyHostToDevice);
    m.flow.run(m.stream.s, "flow");
    m.colors.toNv12(m.out, nv12Out, m.stream.s);
    m.wait();
}
