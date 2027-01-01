// Pilihan aplikasi, disimpan di pengaturan/pilihan.txt. Baris yang tidak dikenal atau rusak diabaikan.
#pragma once
#include "job.h"

struct Preset { std::string name; JobSettings set; };

struct Prefs {
    JobSettings fresh;               // untuk klip yang ditambahkan berikutnya
    std::vector<Preset> presets;
    bool autoStart = false;          // render mulai begitu klip ditambahkan
    bool clearDone = false;          // klip selesai dihapus dari antrean saat aplikasi ditutup
    int keepGB = 5;                  // render dijeda kalau ruang disk kurang dari ini; 0 = mati
    bool notify = true, chime = true;
    int size = 100;                  // ukuran tampilan, persen
    std::string language;            // kode dari bahasa.h, atau windows = ikut Windows; kosong = belum pernah dipilih
    bool backdrop = true;            // latar dari gambar klip
    bool motion = true, loop = true;
    double rate = 1. / 8;            // laju putar pratinjau
    int x = 0, y = 0, w = 0, h = 0;  // letak jendela; w 0 = belum pernah disimpan
    bool maximized = false;

    bool found = false;              // berkasnya sudah ada

    explicit Prefs(std::filesystem::path file = {});  // memuat berkasnya kalau ada
    bool save() const;
    void reset();                    // semua kembali ke bawaan, kecuali preset, bahasa, dan letak jendela

private:
    std::filesystem::path file_;
};
