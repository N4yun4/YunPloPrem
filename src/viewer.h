// Pratinjau satu klip: posisi putar, gambar asli, gambar hasil pada waktu yang sama, dan frame yang sedang dirender.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

struct ID3D11Device;
struct ID3D11DeviceContext;

struct Watched {
    int id = 0;                          // 0 = tidak ada klip
    std::filesystem::path clip, result;  // result kosong: belum dirender
    double from = 0, to = 0;             // potongan yang dirender, detik klip asli; to 0 = sampai habis
    double stretch = 1;                  // detik berkas hasil per detik klip asli; lebih dari 1 untuk slow-mo
    std::string live;                    // memori bersama mesin yang sedang merender klip ini
    bool operator==(const Watched&) const = default;
};

// Dipakai dari satu thread. Waktu selalu dalam detik klip asli.
class Viewer {
public:
    Viewer(ID3D11Device*, ID3D11DeviceContext*, std::filesystem::path cli);
    ~Viewer();

    void show(const Watched&);           // boleh dipanggil tiap gambar
    bool poll();                         // true: gambar berubah
    int wait() const;                    // paling lama sekian milidetik sampai poll() berikutnya; -1 = tidak perlu
    float shown = 1280;                  // lebar gambar di layar, piksel
    double refresh = 60;                 // gambar per detik di layar
    bool loop = true;

    void play(bool);
    bool playing() const;
    void go(double t);
    void replay();                       // putar potongannya dari awal
    void step(int frames);               // per frame hasil, atau per frame asli kalau belum ada hasil
    double rate = 1. / 8;

    uint64_t before() const, after() const, live() const;   // ID3D11ShaderResourceView*; 0 = belum ada
    float aspect() const;
    double time() const, duration() const;                  // duration 0 = belum diketahui
    double start() const;                // waktu frame pertama potongan: klipnya tidak selalu punya frame tepat di `from`
    double still() const;                // awal frame klip asli yang tampil pada posisi sekarang
    int64_t frame() const, frames() const;                  // frame hasil (atau asli) yang tampil, dari 0
    bool watching() const;               // sedang atau baru saja diputar atau digeser
    bool opening() const;
    bool settled() const;                // gambar pada posisi sekarang sudah tampil
    const std::string& problem() const;
    void release();                      // menutup pembaca; gambar terakhir tetap tampil

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
