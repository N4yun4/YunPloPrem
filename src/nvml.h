// Keadaan kartu grafis dari NVML, pustaka bawaan driver NVIDIA. Dipanggil setelah pickGpu().
#pragma once
#include <cstdint>
#include <optional>

struct GpuState { int64_t freeMiB, usedMiB, totalMiB; int load, celsius; };

std::optional<GpuState> gpuState();
