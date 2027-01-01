// Membaca klip lewat FFmpeg. Dekodernya NVDEC; yang tidak bisa dibuka NVDEC (AVI RGB, ProRes, 4:4:4, dan sejenisnya)
// dibuka prosesor, lalu diubah ke NV12 atau P010 di GPU. Frame selalu diberikan di memori GPU.
#pragma once
#include "gpu.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct Rational { int64_t num = 0, den = 1; };

struct ColorInfo {             // tanpa bt601 dan bt2020: BT.709
    bool bt601 = false, fullRange = false, bt2020 = false;
    int primaries = 0, transfer = 0;  // nomor baku (H.273) seperti tertulis di klip; 0 = tidak ditulis
};

struct LumaWeights { double r, g, b; };  // bagian merah, hijau, dan biru di dalam kecerahan
inline LumaWeights weightsOf(const ColorInfo& c) {
    return c.bt2020 ? LumaWeights{.2627, .6780, .0593} : c.bt601 ? LumaWeights{.299, .587, .114} : LumaWeights{.2126, .7152, .0722};
}

struct VideoInfo {
    int width = 0, height = 0;    // selalu genap
    int bits = 8;                 // 8 = NV12, 10 = P010
    Rational fps;                 // untuk VFR: rata-rata
    bool variableFps = false;
    int64_t frames = 0;           // perkiraan jumlah frame di potongan yang diminta
    double origin = 0;            // waktu frame pertama di dalam berkas, untuk mencocokkan suara
    double duration = 0;          // panjang potongan, dihitung dari frame pertama
    ColorInfo color;
    int rotation = 0;             // derajat searah jarum jam saat ditampilkan, 0-359
    Rational pixel{1, 1};         // lebar banding tinggi satu piksel saat ditampilkan, sebelum diputar
    std::vector<std::string> notices;
};

struct GpuFrame {
    GpuBuf nv12;                  // rapat: width x height luma, lalu separuhnya CbCr berselang; 10 bit = 2 byte per nilai
    int64_t index;                // dari 0
    double time, duration;        // detik, frame pertama = 0
};

class VideoIn {
public:
    // Membaca frame dengan waktu [start, start + seconds), dihitung dari frame pertama klip. seconds <= 0: sampai habis.
    // Klip yang tidak bisa dipakai: std::runtime_error dengan alasan untuk pengguna.
    static std::unique_ptr<VideoIn> open(const std::filesystem::path& file, double start = 0, double seconds = 0);
    ~VideoIn();

    const VideoInfo& info() const;
    // Boleh dipanggil dari thread lain daripada open. nullptr = habis; klip rusak = std::runtime_error.
    std::shared_ptr<GpuFrame> next();

    // Untuk pratinjau. Waktu tiap frame potongan ini, dan di ujungnya waktu berakhirnya frame terakhir.
    std::vector<double> times() const;
    int64_t keyBefore(int64_t index) const;  // frame terdekat sebelum atau pada `index` yang bisa dibaca tanpa frame lain
    void seek(int64_t index);                // next() berikutnya memberi frame ini
    // Kalau diisi dan menjawab false, frame itu tetap diberikan tetapi tanpa gambar (nv12.p kosong); jauh lebih cepat.
    // from sampai to: frame itu, beserta frame hilang tepat sebelumnya. Ditanya satu frame lebih awal daripada next().
    std::function<bool(int64_t from, int64_t to)> wanted;

private:
    struct Impl;
    explicit VideoIn(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
