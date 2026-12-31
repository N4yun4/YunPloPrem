// Frame satu video untuk pratinjau. Dibaca dan dibuka GPU di proses lain, jadi jendela tidak memuat FFmpeg maupun CUDA.
#pragma once
#include "share.h"
#include "worker.h"

class Player {  // dipakai dari satu thread; tidak ada yang menunggu
public:
    Player(const std::filesystem::path& cli, const std::filesystem::path& clip);
    ~Player();

    bool ready();                              // ukuran dan waktu frame sudah diketahui
    const std::string& problem() const { return problem_; }

    // Setelah ready():
    const ShareHead& head() const { return view_.head(); }
    int64_t frames() const { return head().frames; }
    double time(int64_t frame) const;          // frames() = akhir video
    int64_t at(double t) const;                // frame yang tampil pada waktu t
    void want(int64_t frame, int64_t stride);  // stride > 1: hanya kelipatannya yang diperlukan, untuk putar cepat
    bool has(int64_t frame) const { return view_.has(frame); }
    bool copy(int64_t frame, uint8_t* to) const { return view_.copy(frame, to); }  // false = belum siap

private:
    std::unique_ptr<Worker> worker_;
    ShareView view_;
    std::string problem_;
    int64_t frame_ = -1, stride_ = 0;
};
