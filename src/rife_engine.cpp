#include "rife_engine.h"

#include "engine_base.h"

#include <immintrin.h>

#include <atomic>
#include <cstring>
#include <format>

namespace fs = std::filesystem;

namespace {

constexpr int kModelWidth = 1920, kModelHeight = 1088;
constexpr size_t kPlane = size_t(kModelWidth) * kModelHeight * 2;  // satu kanal fp16
constexpr size_t kImg = 3 * kPlane, kFeat = 4 * kPlane;

ColorSpec specOf(const EngineOptions& o) {
    if (o.width > kModelWidth || o.height > kModelHeight)
        throw std::runtime_error(std::format("Ukuran {}x{} belum didukung.", o.width, o.height));
    return {.width = o.width, .height = o.height, .bits = o.bits, .color = o.color, .modelWidth = kModelWidth, .modelHeight = kModelHeight};
}

struct RifeFeatures final : Features {
    GpuBuf img{kImg}, feat{kFeat};
    uint64_t id = next()++;  // alamat bisa dipakai ulang, nomor tidak

private:
    static std::atomic<uint64_t>& next() { static std::atomic<uint64_t> n{1}; return n; }
};

}  // namespace

struct RifeEngine::Impl : EngineBase {
    Net encoder, flow;
    // Alamat masukan dan keluaran RIFE tetap, supaya rekaman CUDA graph tidak perlu dibuat ulang tiap pasangan.
    GpuBuf img{kImg}, feat{kFeat};
    GpuBuf in[4]{GpuBuf{kImg}, GpuBuf{kImg}, GpuBuf{kFeat}, GpuBuf{kFeat}};
    GpuBuf t{4}, out{kImg};
    HostBuf hostT{4};
    uint64_t loaded[2]{};

    Impl(const fs::path& models, const fs::path& cache, const EngineOptions& o)
        : EngineBase(cache, specOf(o)), encoder(loader.loadOnnx(models / "4.22.lite_encode.onnx")),
          flow(loader.loadOnnx(models / "4.22.lite_flow.onnx")) {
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
    auto f = std::make_shared<RifeFeatures>();
    m.copy(f->img.p, m.img.p, kImg, cudaMemcpyDeviceToDevice);
    m.copy(f->feat.p, m.feat.p, kFeat, cudaMemcpyDeviceToDevice);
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
        m.copy(m.in[i].p, pair[i]->img.p, kImg, cudaMemcpyDeviceToDevice);
        m.copy(m.in[i + 2].p, pair[i]->feat.p, kFeat, cudaMemcpyDeviceToDevice);
        m.loaded[i] = pair[i]->id;
    }
    const auto half = uint16_t(_mm_cvtsi128_si32(_mm_cvtps_ph(_mm_set_ss(t), _MM_FROUND_TO_NEAREST_INT)));
    std::memcpy(m.hostT.p, &half, sizeof half);
    m.copy(m.t.p, m.hostT.p, sizeof half, cudaMemcpyHostToDevice);
    m.flow.run(m.stream.s, "flow");
    m.colors.toNv12(m.out, nv12Out, m.stream.s);
    m.wait();
}
