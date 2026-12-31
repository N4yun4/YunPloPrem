// Mesin NVIDIA Video Frame Generation (VFX SDK). Butuh RTX 40 atau 50.
#pragma once
#include "engine.h"

enum class VfgMode { Medium = 1, High = 2 };

class VfgEngine final : public FrameEngine {
public:
    // libs berisi DLL NVIDIA VFX. DLL yang tidak ada atau rusak, GPU, driver, atau ukuran yang tidak didukung: std::runtime_error.
    static std::unique_ptr<VfgEngine> create(const std::filesystem::path& libs, const std::filesystem::path& cache,
                                             const EngineOptions&, VfgMode = VfgMode::High);
    ~VfgEngine() override;

    size_t nv12Bytes() const override;
    SmallLuma small(const GpuFrame&) override;
    std::shared_ptr<Features> encode(const GpuFrame&) override;
    void interpolate(const Features& a, const Features& b, float t, GpuBuf& nv12Out) override;
    void original(const GpuFrame&, GpuBuf& nv12Out) override;

private:
    struct Impl;
    explicit VfgEngine(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
