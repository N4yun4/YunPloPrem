// Mesin RIFE lewat TensorRT for RTX. Tahap 0: hanya 1920x1080, RGB 8 bit.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

struct Features;  // gambar dan ciri satu frame, di memori GPU

class RifeEngine {
public:
    static constexpr int kWidth = 1920, kHeight = 1080;
    static constexpr size_t kFrameBytes = size_t(kWidth) * kHeight * 3;

    // Waktu GPU murni untuk jaringan RIFE saja, tanpa salin dan ubah format.
    struct Timing {
        double encodeMs = 0, flowMs = 0;
        int encodes = 0, flows = 0;
    };

    // Mesin yang sudah dibangun disimpan di cacheDir. Simpanan yang rusak, dari versi SDK lain,
    // atau dari ONNX lain dibangun ulang. Kegagalan TensorRT/CUDA: std::runtime_error.
    static std::unique_ptr<RifeEngine> create(const std::filesystem::path& encodeOnnx,
                                              const std::filesystem::path& flowOnnx,
                                              const std::filesystem::path& cacheDir);
    ~RifeEngine();

    // rgb24 harus tepat kFrameBytes; selain itu std::invalid_argument.
    std::shared_ptr<Features> encode(std::span<const uint8_t> rgb24);
    // t di antara 0 dan 1 (tidak termasuk ujungnya); selain itu std::invalid_argument.
    void interpolate(const Features& a, const Features& b, float t, std::span<uint8_t> rgb24Out);

    Timing timing() const;
    std::string gpuName() const;

private:
    struct Impl;
    explicit RifeEngine(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
