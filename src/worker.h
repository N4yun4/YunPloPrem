// Menjalankan yunploprem-cli.exe sebagai proses anak dan membaca kejadiannya.
#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using Event = std::vector<std::string>;  // jenis, lalu isinya; lihat docs/rencana-tahap-2.md, Tugas 1

// Menggabungkan argumen menjadi satu baris perintah menurut aturan kutip Windows.
std::wstring commandLine(const std::vector<std::wstring>&);

// Dipakai dari satu thread; tidak ada fungsi yang menunggu lama, kecuali destruktor (paling lama 5 detik).
class Worker {
public:
    // Tidak bisa dijalankan: std::runtime_error.
    Worker(const std::filesystem::path& program, const std::vector<std::wstring>& arguments);
    ~Worker();  // membatalkan render yang masih berjalan. Proses anak juga mati kalau aplikasi ini mati

    std::vector<Event> events();   // kejadian sejak panggilan terakhir
    bool ended();                  // proses sudah selesai dan semua kejadiannya sudah diambil
    int exitCode() const;
    void send(const char* word);   // jeda, lanjut, batal
    void kill();                   // berhenti seketika; hanya untuk proses yang tidak menulis berkas pengguna

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
