// Mesin RIFE 4.22 lite lewat TensorRT for RTX: cadangan untuk kartu yang tidak didukung NVIDIA VFG.
#pragma once
#include "engine.h"

class RifeEngine final : public FrameEngine {
public:
    // models berisi hasil tools/export_rife.py campur-garis ukuran. Mesin yang sudah dibangun disimpan di cache.
    static std::unique_ptr<RifeEngine> create(const std::filesystem::path& models, const std::filesystem::path& cache,
                                              const EngineOptions&);
    ~RifeEngine() override;

    size_t nv12Bytes() const override;
    SmallLuma small(const GpuFrame&) override;
    std::shared_ptr<Features> encode(const GpuFrame&) override;
    void interpolate(const Features& a, const Features& b, float t, GpuBuf& nv12Out) override;
    void original(const GpuFrame&, GpuBuf& nv12Out) override;

private:
    struct Impl;
    explicit RifeEngine(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
