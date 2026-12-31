// Alat kecil yang dipakai semua uji C++.
#pragma once
#include "../src/gpu.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifdef _DEBUG
#include <crtdbg.h>
// Memori rusak atau bocor dilaporkan ke stderr, bukan lewat kotak pesan.
inline const bool memoryChecked = [] {
    for (const int kind : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) { _CrtSetReportMode(kind, _CRTDBG_MODE_FILE); _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR); }
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
    return true;
}();
#endif

using Bytes = std::vector<uint8_t>;
inline int failures = 0;

inline void check(bool ok, const std::string& what) {
    std::cout << (ok ? "lolos  " : "GAGAL  ") << what << std::endl;
    failures += !ok;
}

template <class E, class F>
bool throws(F f) {
    try { f(); } catch (const E&) { return true; } catch (...) {}
    return false;
}

inline int verdict() {
    std::cout << (failures ? "ADA YANG GAGAL: " + std::to_string(failures) : "SEMUA LOLOS") << std::endl;
    return failures != 0;
}

inline Bytes readFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("tidak ada: " + p.string());
    return {std::istreambuf_iterator<char>(f), {}};
}

inline Bytes download(const GpuBuf& g) {
    Bytes b(g.bytes);
    cuda(cudaMemcpy(b.data(), g.p, b.size(), cudaMemcpyDeviceToHost), "menyalin untuk uji");
    return b;
}

inline void upload(GpuBuf& g, const void* p, size_t n) {
    if (n != g.bytes) throw std::runtime_error("ukuran unggahan uji salah");
    cuda(cudaMemcpy(g.p, p, n, cudaMemcpyHostToDevice), "menyalin untuk uji");
}

// PSNR data 8 bit; 999 kalau sama persis.
inline double psnr(const uint8_t* a, const uint8_t* b, size_t n) {
    double sum = 0;
    for (size_t i = 0; i < n; ++i) { const double d = double(a[i]) - b[i]; sum += d * d; }
    return sum ? 10 * std::log10(255.0 * 255 * double(n) / sum) : 999;
}

struct Db { double luma, chroma; };
inline Db psnrNv12(const Bytes& a, const Bytes& b) {
    if (a.size() != b.size() || a.empty()) return {-1, -1};
    const size_t y = a.size() * 2 / 3;
    return {psnr(a.data(), b.data(), y), psnr(a.data() + y, b.data() + y, a.size() - y)};
}

inline uint16_t toHalf(float v) {  // cukup untuk 0..2
    if (v < 6.2e-5f) return uint16_t(std::lround(v * 16777216.f));
    int e;
    const float m = std::frexp(v, &e);
    return uint16_t(((e + 14) << 10) + std::lround((m * 2 - 1) * 1024));
}

inline float fromHalf(uint16_t h) {
    const int e = h >> 10 & 31, m = h & 1023;
    const float v = e ? std::ldexp(float(m | 1024), e - 25) : std::ldexp(float(m), -24);
    return h & 0x8000 ? -v : v;
}
