// Antrean klip: urutan, status, simpan dan muat. Tanpa jendela dan tanpa GPU.
#pragma once
#include "job.h"
#include "worker.h"

#include <functional>

enum class JobState { Waiting, Running, Paused, Done, Failed, Cancelled };

struct Job {
    int id = 0;
    std::filesystem::path source;
    JobSettings set;
    JobState state = JobState::Waiting;
    int64_t done = 0, total = 0;          // frame hasil
    std::string message;                  // alasan gagal
    std::vector<std::string> notes;       // pemberitahuan dari mesin
    std::filesystem::path out, part;
    int64_t bytes = 0;                    // ukuran hasil
    int width = 0, height = 0;            // 0 = belum diketahui
    double fps = 0, seconds = 0;          // seconds: seluruh klip asli
    double from = 0, to = 0;              // hanya bagian ini yang dirender, detik; to 0 = sampai habis
    double bytesPerFrame = 0;             // dari "Uji 1 detik"; 0 = belum ada

    double length() const { return std::max(0., (to > 0 ? to : seconds) - from); }
};

struct Original { double time; bool same; };   // satu frame klip, detik sejak awal uji; same: kembar dengan sebelumnya

struct Trial {                            // "Uji 1 detik" satu klip
    JobState state = JobState::Running;   // Running, Done, atau Failed
    double from = 0, to = 0;              // detik klip asli
    double fps = 0;                       // frame hasil per detik klip asli
    int64_t done = 0, total = 0;
    std::string message;
    std::vector<std::string> notes;
    std::filesystem::path out;
    std::vector<Original> originals;
    std::vector<Step> steps;              // isi tiap frame hasil; a dan b menunjuk originals
};

struct GpuUse { int load = 0, usedMiB = 0, totalMiB = 0, celsius = 0; };  // totalMiB 0 = belum diketahui

// Dipakai dari satu thread. Panggil poll() secara berkala.
class JobQueue {
public:
    // Antrean disimpan di folder/antrean.txt. Klip yang sedang dirender saat aplikasi mati kembali menunggu, dan .part-nya dihapus.
    JobQueue(std::filesystem::path folder, std::filesystem::path cli);
    ~JobQueue();

    int add(const std::filesystem::path&, const JobSettings& = {});  // mengembalikan id
    bool remove(int id);                       // false: sedang dirender
    bool move(int id, int to);
    bool change(int id, const JobSettings&);   // klip yang sudah selesai kembali menunggu
    bool trim(int id, double from, double to);  // seperti change; dirapikan ke dalam klip
    int copy(int id);                          // klip yang sama sekali lagi, tepat di bawahnya
    bool hurry(int id);                        // dirender berikutnya
    void sort();                               // menurut nama; yang sedang dirender tetap di tempatnya
    void clearDone();
    void describe(int id, int width, int height, double fps, double seconds);
    void measured(int id, double bytesPerFrame);
    void retry(int id);

    void start();
    void pause();
    void resume();
    void cancel();                             // klip yang berjalan dibatalkan, sisanya tetap menunggu
    bool poll();                               // true: ada yang berubah
    bool running() const, paused() const;

    // "Uji 1 detik" mulai dari detik ke-`at`, di dalam potongan yang akan dirender. Hasilnya di folder/uji dan dibuang
    // begitu pengaturan klip berubah, klipnya selesai dirender, atau aplikasi dibuka lagi. false: tidak bisa sekarang.
    bool tryOut(int id, double at);
    void stopTrial();                          // seketika; yang sudah selesai tetap ada
    int testing() const;                       // id klip yang sedang diuji; 0 = tidak ada
    const Trial* trial(int id) const;
    double secondsToTry(const Job&) const;     // perkiraan sisa, atau lama seluruhnya kalau belum berjalan; -1 = belum diketahui
    std::function<void(int id)> tried;         // uji selesai atau gagal

    const std::vector<Job>& jobs() const;
    const Job* find(int id) const;
    double framesPerSecond() const;            // laju 5 detik terakhir; 0 = belum ada
    double secondsOf(const Job&) const;        // perkiraan sisa waktu satu klip; -1 = belum diketahui
    double secondsLeft() const;                // seluruh klip yang menunggu dan berjalan
    int64_t bytesOf(const Job&) const;         // perkiraan ukuran hasil; -1 = belum diketahui
    // Drive tujuan yang ruangnya kurang untuk semua klip yang menunggu; kosong = cukup.
    std::string roomProblem() const;
    double progress() const;                   // 0-1 untuk seluruh render yang sedang berjalan
    const std::string& live() const;           // memori bersama berisi frame yang baru jadi; kosong = belum ada
    GpuUse gpu() const;
    void keepFree(int64_t bytes);              // render dijeda kalau ruang di drive tujuan kurang dari ini
    std::function<void(const Job&, double seconds)> ended;  // satu klip selesai, gagal, atau dibatalkan
    void say(const std::string&);              // pemberitahuan dari jendela, hilang setelah 8 detik
    const std::string& notice() const;         // misalnya antrean lama yang rusak

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
