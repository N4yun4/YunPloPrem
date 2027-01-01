// Mengenali huruf yang muncul atau hilang mendadak, dari gambar kecil saja. Tidak memakai GPU.
#pragma once
#include "engine.h"

#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

// Menunggu paling banyak kWait frame klip sesudah b. Urutan atau ukuran yang salah: std::invalid_argument.
class TextGuard {
public:
    static constexpr int kAhead = 4;    // frame unik sesudah b yang harus diam
    static constexpr int kWait = 10;    // frame klip; gambar yang membeku tidak memberi frame unik baru

    void push(int64_t index, const SmallLuma&, bool same);  // semua frame, berurutan; same: kembar dengan sebelumnya
    void finish();
    // Area huruf yang berganti di antara a dan b; kosong = tidak ada. Tanpa isi: belum cukup frame.
    // Ditanya berurutan: frame yang jauh sebelum a dilupakan.
    std::optional<TextMask> between(int64_t a, int64_t b);

private:
    struct Frame { int64_t index; SmallLuma img; };
    std::deque<Frame> unique_;
    int64_t seen_ = -1;
    bool done_ = false;
};
