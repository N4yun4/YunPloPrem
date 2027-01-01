// Hitungan peredam di CPU, seperti di v0.4.0. Hanya acuan uji: hasil src/soften.cpp harus sama persis.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <execution>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <cstdint>
#include <functional>
#include <vector>

class SoftenCpu {
public:
    static constexpr size_t kFewest = 16;             // celah yang lebih pendek tidak cukup panjang untuk diratakan

    SoftenCpu(int width, int height, bool fullRange);  // genap
    size_t frameBytes() const { return size_t(w_) * size_t(h_) * 3 / 2; }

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

namespace {

constexpr int kBox = 30;          // piksel
constexpr float kFloor = .35f;    // perubahan per frame yang dianggap biasa walau kotaknya hampir diam
constexpr float kOver = 2.2f;     // mulai diredam pada sekian kali perubahan biasa, penuh 2 tingkat di atasnya
constexpr float kLeast = .8f;     // perubahan per frame yang lebih kecil tidak terlihat
constexpr float kReach = .15f;    // bagian celah yang dirata-ratakan di tiap sisi

template <class F>
void parallel(size_t n, F f) {
    std::vector<size_t> all(n);
    std::iota(all.begin(), all.end(), size_t(0));
    std::for_each(std::execution::par, all.begin(), all.end(), f);
}

}  // namespace

SoftenCpu::SoftenCpu(int width, int height, bool fullRange)
    : w_(width), h_(height), columns_((width + kBox - 1) / kBox), rows_((height + kBox - 1) / kBox), scale_(fullRange ? 1.f : 255.f / 219) {
    if (width < 2 || height < 2 || width % 2 || height % 2) throw std::invalid_argument("Ukuran gambar harus genap.");
}

uint8_t* SoftenCpu::add() {
    if (count_ == frames_.size()) frames_.emplace_back(frameBytes());
    return frames_[count_++].data();
}

std::vector<float> SoftenCpu::mask(size_t n) const {
    const size_t boxes = size_t(columns_) * size_t(rows_);
    std::vector<float> change(n * boxes), m(n * boxes);
    // Perubahan rata-rata tiap kotak. Dihitung dari kelompok 2x2 piksel supaya bintik halus tidak ikut dihitung.
    parallel(n - 1, [&](size_t k) {
        const uint8_t *a = frames_[k].data(), *b = frames_[k + 1].data();
        const size_t pitch = size_t(w_);
        for (int row = 0; row < rows_; ++row) for (int col = 0; col < columns_; ++col) {
            const int x1 = std::min(w_, (col + 1) * kBox), y1 = std::min(h_, (row + 1) * kBox);
            int sum = 0;
            for (int y = row * kBox; y < y1; y += 2) {
                const uint8_t *p = a + size_t(y) * pitch, *q = b + size_t(y) * pitch;
                for (int x = col * kBox; x < x1; x += 2)
                    sum += std::abs(p[x] + p[x + 1] + p[x + w_] + p[x + w_ + 1] - q[x] - q[x + 1] - q[x + w_] - q[x + w_ + 1]);
            }
            change[(k + 1) * boxes + size_t(row * columns_ + col)] = float(sum) * scale_ / float((x1 - col * kBox) * (y1 - row * kBox));
        }
    });
    std::copy_n(change.begin() + ptrdiff_t(boxes), boxes, change.begin());

    const int count = int(n), reach = std::max(2, int(std::nearbyint(float(n) * kReach))), soft = reach / 2;
    std::vector<float> line(n), wide(n * boxes);
    for (size_t b = 0; b < boxes; ++b) {
        for (size_t k = 0; k < n; ++k) line[k] = change[k * boxes + b];
        const auto middle = line.begin() + ptrdiff_t((n - 1) / 2);
        std::nth_element(line.begin(), middle, line.end());
        const float usual = *middle + kFloor;
        for (int k = 0; k < count; ++k) {
            const float d = change[size_t(k) * boxes + b], jump = d > kLeast ? std::clamp(d / usual - kOver, 0.f, 2.f) / 2 : 0;
            if (jump > 0) for (int i = std::max(0, k - reach); i <= std::min(count - 1, k + reach); ++i) wide[size_t(i) * boxes + b] = std::max(wide[size_t(i) * boxes + b], jump);
        }
    }
    // Kotak di sekelilingnya ikut, lalu tepinya dihaluskan menurut waktu.
    std::vector<float> near(n * boxes);
    for (size_t k = 0; k < n; ++k) for (int y = 0; y < rows_; ++y) for (int x = 0; x < columns_; ++x) {
        float most = 0;
        for (int v = std::max(0, y - 1); v <= std::min(rows_ - 1, y + 1); ++v) for (int u = std::max(0, x - 1); u <= std::min(columns_ - 1, x + 1); ++u)
            most = std::max(most, wide[k * boxes + size_t(v * columns_ + u)]);
        near[k * boxes + size_t(y * columns_ + x)] = most;
    }
    for (size_t b = 0; b < boxes; ++b) for (int k = 0; k < count; ++k) {
        float sum = 0;
        for (int i = k - soft; i <= k + soft; ++i) sum += near[size_t(std::clamp(i, 0, count - 1)) * boxes + b];
        m[size_t(k) * boxes + b] = sum / float(2 * soft + 1);
    }
    return m;
}

bool SoftenCpu::blend(size_t i, size_t n, int reach, const float* m) {
    const int r = std::min({reach, int(i), int(n - 1 - i)});
    if (r < 1 || *std::max_element(m, m + columns_ * rows_) < .02f) return false;
    out_ = frames_[i];
    auto at = [&](int y, int x) { return m[std::clamp(y, 0, rows_ - 1) * columns_ + std::clamp(x, 0, columns_ - 1)]; };
    parallel(size_t(rows_), [&](size_t rowIndex) {
        const int row = int(rowIndex);
        for (int col = 0; col < columns_; ++col) {
            float most = 0;
            for (int y = row - 1; y <= row + 1; ++y) for (int x = col - 1; x <= col + 1; ++x) most = std::max(most, at(y, x));
            if (most <= 0) continue;
            // Satu kotak kecerahan, lalu kotak warnanya: lebar sama dalam byte, tinggi separuh.
            const int x0 = col * kBox, bytes = std::min(w_ - x0, kBox);
            for (const bool color : {false, true}) {
                const int y0 = row * kBox / (color ? 2 : 1), lines = std::min(h_ - row * kBox, kBox) / (color ? 2 : 1);
                for (int y = y0; y < y0 + lines; ++y) {
                    const size_t offset = size_t(color ? h_ + y : y) * size_t(w_) + size_t(x0);
                    uint32_t sum[kBox]{};
                    for (int j = -r; j <= r; ++j) {
                        const uint8_t* p = frames_[size_t(int(i) + j)].data() + offset;
                        const uint32_t weight = uint32_t(r + 1 - std::abs(j));
                        for (int x = 0; x < bytes; ++x) sum[x] += weight * p[x];
                    }
                    // Kekuatan antara pusat kotak berubah bertahap, supaya tidak ada tepi kotak.
                    const float v = ((color ? float(2 * y) + 1 : float(y) + .5f)) / kBox - .5f;
                    const int top = int(std::floor(v));
                    const float down = v - float(top);
                    float edge[3];
                    for (int k = 0; k < 3; ++k) edge[k] = at(top, col - 1 + k) * (1 - down) + at(top + 1, col - 1 + k) * down;
                    const float total = 1.f / float((r + 1) * (r + 1));
                    uint8_t* q = out_.data() + offset;
                    for (int x = 0; x < bytes; ++x) {
                        const float u = (color ? float(x / 2 * 2) + 1 : float(x) + .5f) / kBox - .5f;
                        const float strength = u < 0 ? edge[1] + (edge[0] - edge[1]) * -u : edge[1] + (edge[2] - edge[1]) * u;
                        q[x] = uint8_t(float(q[x]) + (float(sum[x]) * total - float(q[x])) * strength + .5f);
                    }
                }
            }
        }
    });
    return true;
}

void SoftenCpu::finish(const std::function<bool(const uint8_t*)>& give) {
    const size_t n = std::exchange(count_, 0);
    if (n < kFewest) {
        for (size_t i = 0; i < n; ++i) if (!give(frames_[i].data())) return;
        return;
    }
    const auto m = mask(n);
    const int reach = std::max(2, int(std::nearbyint(float(n) * kReach)));
    for (size_t i = 0; i < n; ++i) if (!give(blend(i, n, reach, &m[i * size_t(columns_) * size_t(rows_)]) ? out_.data() : frames_[i].data())) return;
}
