// Meredam bentuk yang meloncat di satu celah antara dua gambar asli, misalnya tangan yang tiba-tiba berganti pose.
// Kotak 30x30 piksel yang berubah jauh lebih cepat daripada biasanya di celah itu dirata-ratakan dengan frame di sekitarnya; kotak lain tidak disentuh.
// Semua frame celah harus sudah ada. Frame-nya menunggu di memori kartu grafis, atau di RAM kalau jatahnya habis. Semua piksel dihitung GPU.
#pragma once
#include "gpu.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class Softener {
public:
    static constexpr size_t kFewest = 16;                // celah yang lebih pendek tidak cukup panjang untuk diratakan
    static constexpr size_t kMostBytes = 1'300'000'000;  // untuk satu celah; 0,17 detik 4K pada 480 fps butuh 1 GB

    // gpuBytes: memori kartu grafis yang boleh dipakai untuk menunggu; selebihnya di RAM.
    Softener(int width, int height, bool fullRange, size_t gpuBytes = kMostBytes);  // genap
    ~Softener();
    size_t frameBytes() const;
    bool fits(size_t frames) const { return frames >= kFewest && frames * frameBytes() <= kMostBytes; }

    void add(const GpuBuf& nv12);  // frame berikutnya; sudah disalin saat kembali
    // Memberikan semua frame berurutan, lalu mengosongkan isinya. fill menyalin frame itu ke buffer pemanggil. give menjawab false: berhenti.
    void finish(const std::function<bool(const std::function<void(GpuBuf&)>& fill)>& give);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
