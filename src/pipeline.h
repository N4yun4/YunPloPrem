// Merangkai baca, pembuatan frame, dan simpan menjadi satu render.
#pragma once
#include "engine.h"
#include "timeline.h"
#include "video_out.h"

#include <functional>
#include <stop_token>

struct RenderOptions {
    std::filesystem::path source, out;   // out kosong: outputPath
    int target = 480;
    OutOptions save;                     // fps diisi render
    TimelineOptions time;                // target diisi render
    bool soften = true;                  // redam bentuk yang meloncat di celah lebar; hanya bersama time.even
    EngineKind engine = EngineKind::VfgHigh;
    EnginePaths paths;
    double start = 0, seconds = 0;       // seconds 0 = sampai habis
    double tail = 0;                     // detik sesudah potongan yang ikut dibaca, supaya frame terakhirnya punya tujuan gerak
    bool planOnly = false;               // hanya menghitung, tanpa membuat atau menyimpan frame
    int64_t vramMiB = 0;                 // khusus uji: mesin yang butuh lebih dari ini gagal di tengah render
};

struct Report {
    std::filesystem::path out;
    std::string engine;
    int64_t sourceFrames = 0, duplicates = 0, frames = 0, made = 0;  // made: frame buatan AI
    int64_t repeated = 0;                // frame hasil yang mengulang gambar sebelumnya persis
    std::vector<double> cuts;            // detik sejak awal potongan
    double seconds = 0;                  // lama render, tanpa membuka mesin
};

struct Watcher {
    std::function<void(const std::string&)> note = [](const std::string&) {};    // pemberitahuan untuk pengguna
    std::function<void(const VideoInfo&, const std::string& engine, Rational fps)> begin = [](const VideoInfo&, const std::string&, Rational) {};
    std::function<void(int64_t done, int64_t total)> progress = [](int64_t, int64_t) {};  // dari thread penyimpan; menahannya menjeda render
    std::function<void(const GpuBuf& nv12, const VideoInfo&)> picture = [](const GpuBuf&, const VideoInfo&) {};  // tiap frame yang disimpan, NV12 8 bit
    std::function<void(const std::filesystem::path&)> writing = [](const std::filesystem::path&) {};  // berkas .part yang dibuat
    std::function<void(double time, bool same)> source = [](double, bool) {};     // tiap frame klip sebelum dipakai step; same: kembar dengan sebelumnya
    std::function<void(const Step&)> step = [](const Step&) {};                  // isi tiap frame hasil, dari thread mesin
};

struct Cancelled : std::exception { const char* what() const noexcept override { return "Dibatalkan."; } };

// Pilihan yang salah: std::invalid_argument. Gagal: std::runtime_error. Dihentikan lewat stop: Cancelled.
// Di semua kegagalan tidak ada berkas hasil yang tertinggal.
Report render(const RenderOptions&, std::stop_token stop, const Watcher&);
