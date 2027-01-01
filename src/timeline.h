// Menentukan isi tiap frame hasil: frame asli, atau tebakan di antara dua frame. Tidak memakai GPU.
#pragma once
#include "engine.h"

#include <cstdint>
#include <memory>
#include <vector>

enum class CutLevel { Off, Low, Medium, High };

struct TimelineOptions {
    Rational target;                    // fps hasil
    bool dedupe = true;
    int maxGap = 4;                     // 1-5: jarak terjauh antar frame unik yang masih diisi gerakan
    CutLevel cut = CutLevel::Medium;
    bool even = true;                   // ratakan irama dan isi semua jeda; hanya berlaku bersama dedupe
};

struct Step { int64_t a, b; float t; }; // a == b: pakai frame a apa adanya

// Menahan paling banyak 6 frame ke depan; dengan even, paling banyak 10 frame unik. Pilihan atau urutan frame yang salah: std::invalid_argument.
class Timeline {
public:
    static constexpr int kAhead = 6, kKept = 10;

    explicit Timeline(const TimelineOptions&);
    ~Timeline();
    void push(int64_t index, double time, double duration, const SmallLuma&);  // berurutan, waktunya naik
    void finish();
    std::vector<Step> drain();                  // langkah yang sudah pasti, berurutan
    std::vector<int64_t> needed() const;        // frame yang gambarnya masih bisa dipakai, berurutan; yang lain boleh dilepas
    int64_t duplicates() const;                 // frame yang gambarnya sama dengan sebelumnya
    const std::vector<int64_t>& cuts() const;   // frame pertama sesudah tiap cut atau flash

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 60000/1001 dan 480 -> 480000/1001. Target di bawah fps sumber: std::invalid_argument.
Rational outputFps(Rational source, int target);
