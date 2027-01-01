// Meredam bentuk yang meloncat di satu celah antara dua gambar asli, misalnya tangan yang tiba-tiba berganti pose.
// Kotak 30x30 piksel yang berubah jauh lebih cepat daripada biasanya di celah itu dirata-ratakan dengan frame di sekitarnya; kotak lain tidak disentuh.
// Semua frame celah harus sudah ada, jadi frame-nya menunggu di RAM, bukan di memori kartu grafis. Tidak memakai GPU.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

class Softener {
public:
    static constexpr size_t kFewest = 16;             // celah yang lebih pendek tidak cukup panjang untuk diratakan
    static constexpr size_t kMostBytes = 1'300'000'000;  // RAM untuk satu celah; 0,17 detik 4K pada 480 fps butuh 1 GB

    Softener(int width, int height, bool fullRange);  // genap
    size_t frameBytes() const { return size_t(w_) * size_t(h_) * 3 / 2; }
    bool fits(size_t frames) const { return frames >= kFewest && frames * frameBytes() <= kMostBytes; }

    uint8_t* add();                                   // tempat NV12 frame berikutnya, diisi pemanggil sebelum add atau finish
    // Memberikan semua frame berurutan, lalu mengosongkan isinya. Penunjuknya berlaku selama panggilan itu. give menjawab false: berhenti.
    void finish(const std::function<bool(const uint8_t* nv12)>& give);

private:
    std::vector<float> mask(size_t n) const;          // n x baris x kolom, 0..1
    bool blend(size_t i, size_t n, int reach, const float* mask);  // ke out_; false: frame ini tidak berubah

    int w_, h_, columns_, rows_;
    float scale_;                                     // kecerahan video ke 0-255
    size_t count_ = 0;
    std::vector<std::vector<uint8_t>> frames_;        // dipakai ulang di celah berikutnya
    std::vector<uint8_t> out_;
};
