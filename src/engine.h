// Bentuk umum mesin pembuat frame, dan pemilihan mesinnya. Gambar tetap di memori GPU dari masuk sampai keluar.
#pragma once
#include "video_in.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct Features { virtual ~Features() = default; };  // satu frame yang sudah disiapkan mesin, di memori GPU

struct SmallLuma {  // kecerahan 0-255; sisi panjang 480
    int w = 0, h = 0;
    std::vector<uint8_t> px;
};

struct TextMask {  // area huruf, seukuran gambar kecil; on kosong = tidak ada huruf
    int w = 0, h = 0;
    std::vector<uint8_t> on;
};

struct EngineOptions {
    int width, height;
    int bits = 8;
    ColorInfo color;
    bool halfFlow = false;  // RIFE saja: gerakan dihitung di setengah ukuran, lebih hemat memori
};

// Dipakai dari satu thread. Semua fungsi selesai bekerja saat kembali.
// Ukuran buffer atau t yang salah, atau Features dari mesin lain: std::invalid_argument. Kegagalan GPU: std::runtime_error.
class FrameEngine {
public:
    virtual ~FrameEngine() = default;
    virtual size_t nv12Bytes() const = 0;                         // ukuran satu frame hasil
    virtual SmallLuma small(const GpuFrame&) = 0;
    virtual std::shared_ptr<Features> encode(const GpuFrame&) = 0;
    // t di antara 0 dan 1, tidak termasuk ujungnya.
    virtual void interpolate(const Features& a, const Features& b, float t, GpuBuf& nv12Out) = 0;
    virtual void original(const GpuFrame&, GpuBuf& nv12Out) = 0;  // frame asli apa adanya; 10 bit menjadi 8 bit
};

enum class EngineKind { VfgHigh, VfgMedium, Rife };

struct EnginePaths {
    std::filesystem::path vfg = "build/vfg";                      // DLL NVIDIA VFX
    std::filesystem::path rife = "models/onnx-campur-garis";
    std::filesystem::path cache = "models/cache/cpp";
};

struct EngineChoice {
    std::unique_ptr<FrameEngine> engine;
    EngineKind kind;
    std::string name;
    std::string whyNotVfg;  // terisi hanya kalau VFG diminta tetapi tidak bisa dipakai
};

// Kalau VFG tidak bisa dipakai, memakai RIFE. Kalau RIFE juga tidak bisa: std::runtime_error dengan kedua alasannya.
EngineChoice createEngine(const EnginePaths&, const EngineOptions&, EngineKind want = EngineKind::VfgHigh);
