#include "rife_engine.h"

#include "../src/gpu.h"

#include <NvInfer.h>
#include <NvOnnxParser.h>
#include <immintrin.h>

#include <atomic>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace trt = nvinfer1;

namespace {

constexpr int W = RifeEngine::kWidth, H = RifeEngine::kHeight, PH = 1088;  // tinggi ditambal ke kelipatan 64
constexpr size_t kPlane = size_t(W) * PH * 2;                              // satu kanal fp16
constexpr size_t kImg = 3 * kPlane, kFeat = 4 * kPlane;

// Mengumpulkan pesan galat TensorRT supaya bisa disertakan di pengecualian.
class Log final : public trt::ILogger {
public:
    void log(Severity s, const char* msg) noexcept override {
        if (s > Severity::kERROR) return;
        try {
            const std::lock_guard lock(m_);
            if (text_.size() < 4000) text_ += std::string(msg) + "\n";
        } catch (...) {}
    }
    std::string take() { const std::lock_guard lock(m_); return std::exchange(text_, {}); }

private:
    std::mutex m_;
    std::string text_;
};

struct HostBuf {
    void* p = nullptr;
    explicit HostBuf(size_t n) { cuda(cudaMallocHost(&p, n), "alokasi memori pinned"); }
    ~HostBuf() { cudaFreeHost(p); }
    HostBuf(const HostBuf&) = delete;
    HostBuf& operator=(const HostBuf&) = delete;
};

struct Event {
    cudaEvent_t e{};
    Event() { cuda(cudaEventCreate(&e), "event"); }
    ~Event() { cudaEventDestroy(e); }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
};

// Sidik 64 bit, untuk mengenali isi berkas dan kerusakan (bukan untuk keamanan).
uint64_t digest(const char* p, size_t n) {
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 0xD6E8FEB86659FD93ull; h ^= h >> 32; };
    for (; n >= 8; p += 8, n -= 8) { uint64_t v; std::memcpy(&v, p, 8); mix(v); }
    uint64_t v = 0;
    std::memcpy(&v, p, n);
    mix(v);
    return h;
}

std::vector<char> readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) return {};
    std::vector<char> v(size_t(f.tellg()));
    f.seekg(0);
    if (!f.read(v.data(), std::streamsize(v.size()))) return {};
    return v;
}

// Simpanan = sidik isi + isi. Kosong kalau tidak ada atau rusak.
std::vector<char> readSealed(const fs::path& p) {
    auto v = readFile(p);
    uint64_t want;
    if (v.size() <= sizeof want) return {};
    std::memcpy(&want, v.data(), sizeof want);
    v.erase(v.begin(), v.begin() + sizeof want);
    if (digest(v.data(), v.size()) != want) return {};
    return v;
}

// Tulis ke berkas sementara lalu ganti nama, supaya simpanan tidak pernah setengah jadi.
// Gagal menyimpan tidak menghentikan kerja; mesin hanya dibangun lagi lain kali.
void writeSealed(const fs::path& p, const void* data, size_t n) {
    const auto tmp = fs::path(p).concat(".tmp");
    const uint64_t h = digest(static_cast<const char*>(data), n);
    std::error_code ec;
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(&h), sizeof h);
        f.write(static_cast<const char*>(data), std::streamsize(n));
        f.close();
        if (!f) { fs::remove(tmp, ec); return; }
    }
    fs::rename(tmp, p, ec);
    if (ec) fs::remove(tmp, ec);
}

struct Net {
    std::unique_ptr<trt::ICudaEngine> engine;
    std::unique_ptr<trt::IExecutionContext> ctx;
};

using Define = std::function<bool(trt::INetworkDefinition&)>;

class Loader {
public:
    Loader(Log& log, fs::path cacheDir) : log_(log), dir_(std::move(cacheDir)), runtime_(trt::createInferRuntime(log)) {
        if (!runtime_) fail("memulai TensorRT");
        fs::create_directories(dir_);
    }

    Net load(const std::string& name, uint64_t id, const Define& define) {
        char key[64];
        std::snprintf(key, sizeof key, "-%016llx-%d.%d.%d.%d", static_cast<unsigned long long>(id),
                      getInferLibMajorVersion(), getInferLibMinorVersion(),
                      getInferLibPatchVersion(), getInferLibBuildVersion());
        const fs::path enginePath = dir_ / (name + key + ".engine"), jitPath = dir_ / (name + key + ".rtc");

        Net net;
        const auto saved = readSealed(enginePath);
        if (int64_t(saved.size()) >= runtime_->getEngineHeaderSize() && !saved.empty() &&
            runtime_->getEngineValidity(saved.data(), int64_t(saved.size()), nullptr) != trt::EngineValidity::kINVALID)
            net.engine.reset(runtime_->deserializeCudaEngine(saved.data(), saved.size()));
        if (!net.engine) {
            log_.take();
            const auto blob = build(name, define);
            net.engine.reset(runtime_->deserializeCudaEngine(blob->data(), blob->size()));
            if (!net.engine) fail("membuka mesin " + name);
            writeSealed(enginePath, blob->data(), blob->size());
        }

        const std::unique_ptr<trt::IRuntimeConfig> config(net.engine->createRuntimeConfig());
        const std::unique_ptr<trt::IRuntimeCache> jit(config ? config->createRuntimeCache() : nullptr);
        if (!jit) fail("menyiapkan " + name);
        const auto savedJit = readSealed(jitPath);
        const bool reused = !savedJit.empty() && jit->deserialize(savedJit.data(), savedJit.size());
        if (!config->setRuntimeCache(*jit) || !config->setCudaGraphStrategy(trt::CudaGraphStrategy::kWHOLE_GRAPH_CAPTURE))
            fail("menyetel " + name);
        net.ctx.reset(net.engine->createExecutionContext(config.get()));
        if (!net.ctx) fail("menyiapkan " + name);
        if (!reused)
            if (const std::unique_ptr<trt::IHostMemory> blob(jit->serialize()); blob) writeSealed(jitPath, blob->data(), blob->size());
        log_.take();
        return net;
    }

private:
    std::unique_ptr<trt::IHostMemory> build(const std::string& name, const Define& define) {
        const std::unique_ptr<trt::IBuilder> builder(trt::createInferBuilder(log_));
        if (!builder) fail("memulai pembangun mesin");
        const std::unique_ptr<trt::INetworkDefinition> network(builder->createNetworkV2(0));
        const std::unique_ptr<trt::IBuilderConfig> config(builder->createBuilderConfig());
        if (!network || !config || !define(*network)) fail("membaca model " + name);
        config->setProfilingVerbosity(trt::ProfilingVerbosity::kNONE);
        std::unique_ptr<trt::IHostMemory> blob(builder->buildSerializedNetwork(*network, *config));
        if (!blob) fail("membangun mesin " + name);
        return blob;
    }

    [[noreturn]] void fail(const std::string& what) { throw std::runtime_error("TensorRT gagal " + what + ":\n" + log_.take()); }

    Log& log_;
    fs::path dir_;
    std::unique_ptr<trt::IRuntime> runtime_;
};

trt::ITensor* constant(trt::INetworkDefinition& n, const float& v) {
    return n.addConstant(trt::Dims{4, {1, 1, 1, 1}}, trt::Weights{trt::DataType::kFLOAT, &v, 1})->getOutput(0);
}
const float kZero = 0, kOne = 1, k255 = 255, kInv255 = 1.f / 255;

// rgb uint8 [1,1080,1920,3] -> img fp16 [1,3,1088,1920], baris tambahan berisi nol.
bool defineInput(trt::INetworkDefinition& n) {
    using Op = trt::ElementWiseOperation;
    auto* x = n.addInput("rgb", trt::DataType::kUINT8, trt::Dims{4, {1, H, W, 3}});
    x = n.addCast(*x, trt::DataType::kFLOAT)->getOutput(0);
    auto* chw = n.addShuffle(*x);
    chw->setFirstTranspose(trt::Permutation{{0, 3, 1, 2}});
    x = n.addElementWise(*chw->getOutput(0), *constant(n, kInv255), Op::kPROD)->getOutput(0);
    auto* pad = n.addSlice(*x, trt::Dims{4, {0, 0, 0, 0}}, trt::Dims{4, {1, 3, PH, W}}, trt::Dims{4, {1, 1, 1, 1}});
    pad->setMode(trt::SampleMode::kFILL);
    x = n.addCast(*pad->getOutput(0), trt::DataType::kHALF)->getOutput(0);
    x->setName("img");
    n.markOutput(*x);
    return true;
}

// out fp16 [1,3,1088,1920] -> rgb uint8 [1,1080,1920,3].
bool defineOutput(trt::INetworkDefinition& n) {
    using Op = trt::ElementWiseOperation;
    auto* x = n.addInput("out", trt::DataType::kHALF, trt::Dims{4, {1, 3, PH, W}});
    x = n.addSlice(*x, trt::Dims{4, {0, 0, 0, 0}}, trt::Dims{4, {1, 3, H, W}}, trt::Dims{4, {1, 1, 1, 1}})->getOutput(0);
    x = n.addCast(*x, trt::DataType::kFLOAT)->getOutput(0);
    x = n.addElementWise(*x, *constant(n, kZero), Op::kMAX)->getOutput(0);
    x = n.addElementWise(*x, *constant(n, kOne), Op::kMIN)->getOutput(0);
    x = n.addElementWise(*x, *constant(n, k255), Op::kPROD)->getOutput(0);
    x = n.addUnary(*x, trt::UnaryOperation::kROUND)->getOutput(0);
    auto* hwc = n.addShuffle(*x);  // sebelum cast: Shuffle tidak menerima uint8
    hwc->setFirstTranspose(trt::Permutation{{0, 2, 3, 1}});
    x = n.addCast(*hwc->getOutput(0), trt::DataType::kUINT8)->getOutput(0);
    x->setName("rgb");
    n.markOutput(*x);
    return true;
}

}  // namespace

struct Features {
    GpuBuf img{kImg}, feat{kFeat};
    uint64_t id = next()++;  // alamat bisa dipakai ulang, nomor tidak

private:
    static std::atomic<uint64_t>& next() { static std::atomic<uint64_t> n{1}; return n; }
};

struct RifeEngine::Impl {
    Log log;  // harus hidup lebih lama daripada semua mesin
    int gpu = pickGpu();
    Stream stream;
    Event t0, t1;
    Net toImg, encode, flow, toRgb;
    GpuBuf rgbIn{kFrameBytes}, img{kImg}, feat{kFeat};
    // Alamat masukan flow tetap, supaya rekaman CUDA graph tidak perlu dibuat ulang tiap pasangan.
    GpuBuf in[4]{GpuBuf{kImg}, GpuBuf{kImg}, GpuBuf{kFeat}, GpuBuf{kFeat}};
    GpuBuf t{4}, out{kImg}, rgbOut{kFrameBytes};
    HostBuf host{kFrameBytes}, hostT{4};
    uint64_t loaded[2]{};
    Timing timing;

    void bind(Net& n, std::initializer_list<std::pair<const char*, void*>> tensors) {
        for (const auto& [name, p] : tensors)
            if (!n.ctx->setTensorAddress(name, p)) throw std::runtime_error("TensorRT menolak tensor " + std::string(name) + ":\n" + log.take());
    }
    void run(Net& n, const char* what) {
        if (!n.ctx->enqueueV3(stream.s)) throw std::runtime_error("TensorRT gagal menjalankan " + std::string(what) + ":\n" + log.take());
    }
    void copy(void* to, const void* from, size_t n, cudaMemcpyKind kind) {
        cuda(cudaMemcpyAsync(to, from, n, kind, stream.s), "menyalin");
    }
    // Jalankan jaringan RIFE sambil mengukur waktu GPU-nya; dibaca setelah sinkron.
    void timed(Net& n, const char* what) {
        cuda(cudaEventRecord(t0.e, stream.s), "event");
        run(n, what);
        cuda(cudaEventRecord(t1.e, stream.s), "event");
    }
    double finish() {
        cuda(cudaStreamSynchronize(stream.s), "menunggu GPU");
        float ms = 0;
        cuda(cudaEventElapsedTime(&ms, t0.e, t1.e), "waktu");
        return ms;
    }
};

RifeEngine::RifeEngine(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
RifeEngine::~RifeEngine() = default;

std::unique_ptr<RifeEngine> RifeEngine::create(const fs::path& encodeOnnx, const fs::path& flowOnnx, const fs::path& cacheDir) {
    auto impl = std::make_unique<Impl>();
    auto& m = *impl;
    Loader loader(m.log, cacheDir);
    auto onnx = [&](const fs::path& p) {
        const auto bytes = readFile(p);
        if (bytes.empty()) throw std::runtime_error("Model tidak bisa dibaca: " + p.string());
        // Parser memegang bobot model, jadi harus hidup sampai mesin selesai dibangun.
        std::unique_ptr<nvonnxparser::IParser> parser;
        return loader.load(p.stem().string(), digest(bytes.data(), bytes.size()), [&](trt::INetworkDefinition& n) {
            parser.reset(nvonnxparser::createParser(n, m.log));
            return parser && parser->parse(bytes.data(), bytes.size());
        });
    };
    m.toImg = loader.load("masuk", 1, defineInput);    // naikkan nomor kalau definisinya berubah
    m.toRgb = loader.load("keluar", 1, defineOutput);
    m.encode = onnx(encodeOnnx);
    m.flow = onnx(flowOnnx);

    m.bind(m.toImg, {{"rgb", m.rgbIn.p}, {"img", m.img.p}});
    m.bind(m.encode, {{"img", m.img.p}, {"feat", m.feat.p}});
    m.bind(m.flow, {{"img0", m.in[0].p}, {"img1", m.in[1].p}, {"f0", m.in[2].p}, {"f1", m.in[3].p}, {"t", m.t.p}, {"out", m.out.p}});
    m.bind(m.toRgb, {{"out", m.out.p}, {"rgb", m.rgbOut.p}});
    return std::unique_ptr<RifeEngine>(new RifeEngine(std::move(impl)));
}

std::shared_ptr<Features> RifeEngine::encode(std::span<const uint8_t> rgb24) {
    if (rgb24.size() != kFrameBytes) throw std::invalid_argument("Frame harus 1920x1080 RGB24.");
    auto& m = *impl_;
    auto f = std::make_shared<Features>();
    std::memcpy(m.host.p, rgb24.data(), kFrameBytes);
    m.copy(m.rgbIn.p, m.host.p, kFrameBytes, cudaMemcpyHostToDevice);
    m.run(m.toImg, "ubah format masukan");
    m.timed(m.encode, "encode");
    m.copy(f->img.p, m.img.p, kImg, cudaMemcpyDeviceToDevice);
    m.copy(f->feat.p, m.feat.p, kFeat, cudaMemcpyDeviceToDevice);
    m.timing.encodeMs += m.finish();
    ++m.timing.encodes;
    return f;
}

void RifeEngine::interpolate(const Features& a, const Features& b, float t, std::span<uint8_t> rgb24Out) {
    if (rgb24Out.size() != kFrameBytes) throw std::invalid_argument("Tempat hasil harus 1920x1080 RGB24.");
    if (!(t > 0 && t < 1)) throw std::invalid_argument("t harus di antara 0 dan 1.");
    auto& m = *impl_;
    const Features* pair[] = {&a, &b};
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
    m.timed(m.flow, "flow");
    m.run(m.toRgb, "ubah format keluaran");
    m.copy(m.host.p, m.rgbOut.p, kFrameBytes, cudaMemcpyDeviceToHost);
    m.timing.flowMs += m.finish();
    ++m.timing.flows;
    std::memcpy(rgb24Out.data(), m.host.p, kFrameBytes);
}

RifeEngine::Timing RifeEngine::timing() const { return impl_->timing; }

std::string RifeEngine::gpuName() const {
    cudaDeviceProp p{};
    cuda(cudaGetDeviceProperties(&p, impl_->gpu), "membaca GPU");
    return p.name;
}
