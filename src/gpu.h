// Pembungkus kecil CUDA yang dipakai bersama oleh pembaca video dan mesin RIFE.
#pragma once
#include <cuda_runtime.h>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>

// Memori kartu grafis habis. Pemanggil boleh mencoba lagi dengan mesin yang lebih hemat.
struct OutOfVram : std::runtime_error { using std::runtime_error::runtime_error; };

inline void cuda(cudaError_t e, const char* what) {
    if (e == cudaSuccess) return;
    cudaGetLastError();  // CUDA mengingat galat terakhir; TensorRT akan mengiranya galat perintah berikutnya
    if (e == cudaErrorMemoryAllocation) throw OutOfVram(std::string("Memori kartu grafis tidak cukup saat ") + what + ".");
    throw std::runtime_error(std::string("CUDA ") + what + ": " + cudaGetErrorString(e));
}

struct GpuBuf {
    void* p = nullptr;
    size_t bytes;
    explicit GpuBuf(size_t n) : bytes(n) { cuda(cudaMalloc(&p, n), "alokasi memori GPU"); }
    GpuBuf(GpuBuf&& o) noexcept : p(std::exchange(o.p, nullptr)), bytes(o.bytes) {}
    ~GpuBuf() { cudaFree(p); }
    GpuBuf(const GpuBuf&) = delete;
    GpuBuf& operator=(const GpuBuf&) = delete;
};

// Memori RAM yang dikunci, supaya bisa disalin GPU dengan laju penuh.
struct HostBuf {
    void* p = nullptr;
    explicit HostBuf(size_t n) { cuda(cudaMallocHost(&p, n), "alokasi memori pinned"); }
    ~HostBuf() { cudaFreeHost(p); }
    HostBuf(const HostBuf&) = delete;
    HostBuf& operator=(const HostBuf&) = delete;
};

struct Stream {
    cudaStream_t s{};
    Stream() { cuda(cudaStreamCreate(&s), "stream"); }
    ~Stream() { cudaStreamDestroy(s); }
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;
};

// Memilih GPU NVIDIA dengan memori terbesar untuk thread ini.
inline int pickGpu() {
    int count = 0, best = 0;
    cuda(cudaGetDeviceCount(&count), "mencari GPU NVIDIA");
    size_t most = 0;
    for (int i = 0; i < count; ++i) {
        cudaDeviceProp p{};
        cuda(cudaGetDeviceProperties(&p, i), "membaca GPU");
        if (p.totalGlobalMem > most) { most = p.totalGlobalMem; best = i; }
    }
    if (!count) throw std::runtime_error("Tidak ada GPU NVIDIA yang bisa dipakai.");
    cuda(cudaSetDevice(best), "memilih GPU");
    return best;
}
