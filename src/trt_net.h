// Memuat jaringan TensorRT for RTX, dengan simpanan mesin yang sudah dibangun.
#pragma once
#include "gpu.h"

#include <NvInfer.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// Mengumpulkan pesan galat TensorRT supaya bisa disertakan di pengecualian.
class Log final : public nvinfer1::ILogger {
public:
    void log(Severity s, const char* msg) noexcept override;
    std::string take();

private:
    std::mutex m_;
    std::string text_;
};

// Satu jaringan yang siap jalan. Kegagalan: std::runtime_error.
struct Net {
    std::unique_ptr<nvinfer1::ICudaEngine> engine;
    std::unique_ptr<nvinfer1::IExecutionContext> ctx;
    Log* log = nullptr;

    void bind(const char* tensor, const void* gpu);
    void run(cudaStream_t s, const char* what);  // menaruh kerja di antrean; belum selesai saat kembali
};

class Loader {
public:
    using Define = std::function<bool(nvinfer1::INetworkDefinition&)>;

    // log harus hidup lebih lama daripada semua jaringan yang dimuat.
    Loader(Log& log, std::filesystem::path cacheDir);

    // id: berganti kalau isi jaringan berganti. Simpanan yang rusak atau dari versi SDK lain dibangun ulang.
    // Isi yang ditunjuk Weights harus hidup sampai load selesai.
    Net load(const std::string& name, uint64_t id, const Define& define);
    Net loadOnnx(const std::filesystem::path& onnx);

private:
    std::unique_ptr<nvinfer1::IHostMemory> build(const std::string& name, const Define& define);
    [[noreturn]] void fail(const std::string& what);

    Log& log_;
    std::filesystem::path dir_;
    std::unique_ptr<nvinfer1::IRuntime> runtime_;
};

// Melempar OutOfVram kalau pesannya menyebut memori, selain itu std::runtime_error.
[[noreturn]] void trtError(const std::string& what, Log&);

// Sidik 64 bit, untuk mengenali isi berkas dan kerusakan (bukan untuk keamanan).
uint64_t digest(const void* p, size_t n);
