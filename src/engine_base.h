// Bagian yang sama di semua mesin: GPU, ubah warna, gambar kecil, dan frame asli.
#pragma once
#include "color_nets.h"
#include "engine.h"

#include <cstring>

struct HostBuf {
    void* p = nullptr;
    explicit HostBuf(size_t n) { cuda(cudaMallocHost(&p, n), "alokasi memori pinned"); }
    ~HostBuf() { cudaFreeHost(p); }
    HostBuf(const HostBuf&) = delete;
    HostBuf& operator=(const HostBuf&) = delete;
};

struct EngineBase {
    Log log;  // harus hidup lebih lama daripada semua jaringan
    int gpu = pickGpu();
    Loader loader;
    ColorNets colors;
    Stream stream;
    GpuBuf gray{colors.smallBytes};
    HostBuf hostGray{colors.smallBytes};

    EngineBase(const std::filesystem::path& cache, const ColorSpec& spec) : loader(log, cache), colors(loader, spec) {}

    void copy(void* to, const void* from, size_t n, cudaMemcpyKind kind) {
        cuda(cudaMemcpyAsync(to, from, n, kind, stream.s), "menyalin");
    }
    void wait() { cuda(cudaStreamSynchronize(stream.s), "menunggu GPU"); }

    SmallLuma small(const GpuFrame& frame) {
        colors.toSmall(frame.nv12, gray, stream.s);
        copy(hostGray.p, gray.p, gray.bytes, cudaMemcpyDeviceToHost);
        wait();
        const auto* p = static_cast<const uint8_t*>(hostGray.p);
        return {colors.smallWidth, colors.smallHeight, {p, p + gray.bytes}};
    }
    void original(const GpuFrame& frame, GpuBuf& nv12Out) {
        colors.to8bit(frame.nv12, nv12Out, stream.s);
        wait();
    }
    void checkRequest(float t, const GpuBuf& nv12Out) const {
        if (!(t > 0 && t < 1)) throw std::invalid_argument("t harus di antara 0 dan 1.");
        if (nv12Out.bytes != colors.nv12Bytes) throw std::invalid_argument("Ukuran tempat hasil salah.");
    }
};

// Features yang dibuat mesin lain ditolak.
template <class T>
const T& own(const Features& f) {
    const auto* p = dynamic_cast<const T*>(&f);
    if (!p) throw std::invalid_argument("Frame ini disiapkan oleh mesin lain.");
    return *p;
}
