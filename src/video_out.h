// Menyimpan frame dari memori GPU ke MP4 dengan NVENC, beserta suara dari klip asli.
#pragma once
#include "video_in.h"

#include <format>

enum class Codec { H264, Hevc, Av1 };

constexpr double kRateBuffer = .25;  // detik; penyangga laju encoder kalau ada batas ukuran

struct OutOptions {
    Codec codec = Codec::H264;
    bool slowmo = false;   // frame yang sama ditulis sebagai 60 fps, tanpa suara
    bool audio = true;     // ikutkan suara klip asli
    int64_t maxBytes = 0;  // 0 = tanpa batas; 60 MB = 60.000.000
    Rational fps;          // fps hasil sebelum slow-mo
    int64_t fullAfter = 0; // khusus uji: berlaku seperti disk penuh setelah sekian byte
};

inline std::wstring outputTail(int target, bool slowmo) { return slowmo ? std::format(L"_slowmo{:.3g}x", target / 60.) : std::format(L"_{}fps", target); }

// 480fps\<nama>_480fps.mp4 atau <nama>_slowmo8x.mp4 di samping klip asli. Nama yang sudah dipakai diberi nomor.
std::filesystem::path outputPath(const std::filesystem::path& source, int target, bool slowmo);

// Dipakai dari satu thread. Tidak bisa menyimpan: std::runtime_error dengan alasan untuk pengguna.
// Dibuang tanpa finish(): tidak ada berkas yang tertinggal.
class VideoOut {
public:
    // start dan seconds sama dengan yang diberikan ke VideoIn::open. Folder hasil dibuat kalau belum ada.
    static std::unique_ptr<VideoOut> create(const std::filesystem::path& out, const std::filesystem::path& source,
                                            const VideoInfo&, const OutOptions&, double start = 0, double seconds = 0);
    ~VideoOut();

    void write(const GpuBuf& nv12);                  // NV12 8 bit seukuran VideoInfo
    std::filesystem::path finish();                  // melengkapi berkas; letaknya bisa bernomor kalau `out` sudah ada
    const std::filesystem::path& partial() const;    // berkas .part yang sedang ditulis
    const std::vector<std::string>& notices() const; // pemberitahuan untuk pengguna; bisa bertambah setelah finish()

private:
    struct Impl;
    explicit VideoOut(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
