#include "trt_net.h"

#include <NvOnnxParser.h>

#include <cstring>
#include <fstream>
#include <utility>

namespace fs = std::filesystem;
namespace trt = nvinfer1;

void Log::log(Severity s, const char* msg) noexcept {
    if (s > Severity::kERROR) return;
    try {
        const std::lock_guard lock(m_);
        if (text_.size() < 4000) text_ += std::string(msg) + "\n";
    } catch (...) {}
}

std::string Log::take() {
    const std::lock_guard lock(m_);
    return std::exchange(text_, {});
}

uint64_t digest(const void* data, size_t n) {
    auto p = static_cast<const char*>(data);
    uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 0xD6E8FEB86659FD93ull; h ^= h >> 32; };
    for (; n >= 8; p += 8, n -= 8) { uint64_t v; std::memcpy(&v, p, 8); mix(v); }
    uint64_t v = 0;
    std::memcpy(&v, p, n);
    mix(v);
    return h;
}

namespace {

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
    const uint64_t h = digest(data, n);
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

}  // namespace

void trtError(const std::string& what, Log& log) {
    const std::string why = log.take();
    if (why.find("out of memory") != std::string::npos || why.find("OutOfMemory") != std::string::npos || why.find("MEMORY_ALLOCATION") != std::string::npos)
        throw OutOfVram("Memori kartu grafis tidak cukup saat " + what + ".");
    throw std::runtime_error("TensorRT gagal " + what + ":\n" + why);
}

void Net::bind(const char* tensor, const void* gpu) {
    if (!ctx->setTensorAddress(tensor, const_cast<void*>(gpu)))
        throw std::runtime_error("TensorRT menolak tensor " + std::string(tensor) + ":\n" + log->take());
}

void Net::run(cudaStream_t s, const char* what) {
    if (!ctx->enqueueV3(s)) trtError("menjalankan " + std::string(what), *log);
}

Loader::Loader(Log& log, fs::path cacheDir) : log_(log), dir_(std::move(cacheDir)), runtime_(trt::createInferRuntime(log)) {
    if (!runtime_) fail("memulai TensorRT");
    std::error_code ec;  // simpanan hanya mempercepat; folder yang tidak bisa ditulisi bukan alasan untuk gagal
    fs::create_directories(dir_, ec);
}

Net Loader::load(const std::string& name, uint64_t id, const Define& define) {
    char key[64];
    std::snprintf(key, sizeof key, "-%016llx-%d.%d.%d.%d", static_cast<unsigned long long>(id),
                  getInferLibMajorVersion(), getInferLibMinorVersion(),
                  getInferLibPatchVersion(), getInferLibBuildVersion());
    const fs::path enginePath = dir_ / (name + key + ".engine"), jitPath = dir_ / (name + key + ".rtc");

    Net net;
    net.log = &log_;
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
    // Tanpa CUDA graph: perekamannya gagal sesekali kalau thread lain (NVDEC, NVENC) memakai GPU pada saat yang sama.
    if (!config->setRuntimeCache(*jit) || !config->setCudaGraphStrategy(trt::CudaGraphStrategy::kDISABLED))
        fail("menyetel " + name);
    net.ctx.reset(net.engine->createExecutionContext(config.get()));
    if (!net.ctx) fail("menyiapkan " + name);
    if (!reused)
        if (const std::unique_ptr<trt::IHostMemory> blob(jit->serialize()); blob) writeSealed(jitPath, blob->data(), blob->size());
    log_.take();
    return net;
}

std::unique_ptr<trt::IHostMemory> Loader::build(const std::string& name, const Define& define) {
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

void Loader::fail(const std::string& what) { trtError(what, log_); }

Net Loader::loadOnnx(const fs::path& onnx) {
    const auto bytes = readFile(onnx);
    if (bytes.empty()) throw std::runtime_error("Model tidak bisa dibaca: " + std::string(reinterpret_cast<const char*>(onnx.u8string().c_str())));
    std::unique_ptr<nvonnxparser::IParser> parser;  // memegang bobot model, jadi harus hidup sampai mesin selesai dibangun
    return load(onnx.stem().string(), digest(bytes.data(), bytes.size()), [&](trt::INetworkDefinition& n) {
        parser.reset(nvonnxparser::createParser(n, log_));
        return parser && parser->parse(bytes.data(), bytes.size());
    });
}
