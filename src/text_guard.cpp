#include "text_guard.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>

namespace {
constexpr int kJump = 40;               // tingkat 0-255; berubah mendadak
constexpr int kQuiet = 10;              // tingkat; masih dianggap diam
constexpr double kStill = .9;           // bagian piksel yang harus diam
constexpr double kMoved = 25;           // selisih terkecil setelah digeser; di bawah ini hanya benda yang bergerak
constexpr int kShift = 10;              // piksel; pergeseran terjauh yang dicari
constexpr double kFade = .15;           // perubahan sebelum lompatannya, dibanding lompatannya
constexpr int kNear = 8;                // piksel di sekeliling area
constexpr double kRestless = .3;         // lompatan di sekitarnya pada frame tetangga; lebih dari ini = benda bergerak
constexpr int kPixels = 35, kSide = 5;  // huruf terkecil
constexpr size_t kSamples = 4000;       // cukup untuk mencari pergeseran
constexpr int kBefore = 4;              // frame unik sebelum a yang dilihat

using Plane = std::vector<uint8_t>;

// Nilai terbesar di kotak (2r+1) x (2r+1).
Plane grow(const Plane& in, int w, int h, int r) {
    Plane mid(in.size()), out(in.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t v = 0;
            for (int i = std::max(0, x - r); i <= std::min(w - 1, x + r); ++i) v |= in[size_t(y) * w + i];
            mid[size_t(y) * w + x] = v;
        }
    for (int y = 0; y < h; ++y)
        for (int j = std::max(0, y - r); j <= std::min(h - 1, y + r); ++j)
            for (int x = 0; x < w; ++x) out[size_t(y) * w + x] |= mid[size_t(j) * w + x];
    return out;
}

Plane shrink(Plane in, int w, int h, int r) {
    for (auto& v : in) v = !v;
    in = grow(in, w, h, r);
    for (auto& v : in) v = !v;
    return in;
}

struct Area { std::vector<int> all, jumped; int x0, y0, x1, y1; };  // letak piksel; jumped: yang melompat

std::vector<Area> areas(const Plane& big, int w, int h) {
    Plane left = shrink(grow(big, w, h, 2), w, h, 2);  // huruf yang berdekatan disatukan
    std::vector<Area> out;
    std::vector<int> todo;
    for (int i = 0; i < w * h; ++i) {
        if (!left[size_t(i)]) continue;
        Area a{{}, {}, w, h, 0, 0};
        left[size_t(i)] = 0;
        todo.assign(1, i);
        while (!todo.empty()) {
            const int p = todo.back(), x = p % w, y = p / w;
            todo.pop_back();
            a.all.push_back(p);
            if (big[size_t(p)]) a.jumped.push_back(p);
            a.x0 = std::min(a.x0, x); a.x1 = std::max(a.x1, x); a.y0 = std::min(a.y0, y); a.y1 = std::max(a.y1, y);
            for (int v = std::max(0, y - 1); v <= std::min(h - 1, y + 1); ++v)
                for (int u = std::max(0, x - 1); u <= std::min(w - 1, x + 1); ++u)
                    if (auto& q = left[size_t(v) * w + u]) { q = 0; todo.push_back(v * w + u); }
        }
        if (int(a.jumped.size()) >= kPixels && a.x1 - a.x0 + 1 >= kSide && a.y1 - a.y0 + 1 >= kSide) out.push_back(std::move(a));
    }
    return out;
}

bool quiet(const Area& a, const Plane& p, const Plane& q) {
    const auto n = std::count_if(a.jumped.begin(), a.jumped.end(), [&](int i) { return std::abs(p[size_t(i)] - q[size_t(i)]) < kQuiet; });
    return double(n) >= kStill * double(a.jumped.size());
}

// Apakah `from` ke `to` melanjutkan perubahan yang sudah berjalan sejak `past`?
bool fading(const Area& a, const Plane& past, const Plane& from, const Plane& to) {
    int64_t before = 0, jump = 0;
    for (const int i : a.jumped) {
        const int d = to[size_t(i)] - from[size_t(i)], e = from[size_t(i)] - past[size_t(i)];
        before += d > 0 ? e : -e;
        jump += std::abs(d);
    }
    return double(before) >= kFade * double(jump);
}

// Seberapa banyak piksel di dalam dan dekat area yang melompat juga di antara p dan q, dibanding areanya.
double restless(const Area& a, const Plane& p, const Plane& q, int w, int h) {
    int64_t n = 0;
    for (int y = std::max(0, a.y0 - kNear); y <= std::min(h - 1, a.y1 + kNear); ++y)
        for (int x = std::max(0, a.x0 - kNear); x <= std::min(w - 1, a.x1 + kNear); ++x) {
            const size_t i = size_t(y) * w + x;
            n += std::abs(p[i] - q[i]) > kJump;
        }
    return double(n) / double(a.jumped.size());
}

// Apakah isi area di `img` ada juga di `other`, sedikit bergeser?
bool moved(const Area& a, const Plane& img, const Plane& other, int w, int h) {
    const size_t skip = a.jumped.size() / kSamples + 1, n = (a.jumped.size() + skip - 1) / skip;
    const int64_t limit = int64_t(kMoved * kMoved * double(n));
    for (int dy = std::max(-kShift, -a.y0); dy <= std::min(kShift, h - 1 - a.y1); ++dy)
        for (int dx = std::max(-kShift, -a.x0); dx <= std::min(kShift, w - 1 - a.x1); ++dx) {
            int64_t sum = 0;
            for (size_t i = 0; i < a.jumped.size() && sum < limit; i += skip) {
                const int p = a.jumped[i], d = img[size_t(p)] - other[size_t(p + dy * w + dx)];
                sum += d * d;
            }
            if (sum < limit) return true;
        }
    return false;
}
}  // namespace

void TextGuard::push(int64_t index, const SmallLuma& img, bool same) {
    if (done_ || index <= seen_) throw std::invalid_argument("Frame harus berurutan.");
    if (img.w <= 0 || img.h <= 0 || img.px.size() != size_t(img.w) * size_t(img.h) ||
        (!unique_.empty() && (img.w != unique_.back().img.w || img.h != unique_.back().img.h)))
        throw std::invalid_argument("Ukuran gambar kecil salah.");
    seen_ = index;
    if (!same || unique_.empty()) unique_.push_back({index, img});
    // Yang ditanyakan garis waktu tidak pernah setua ini.
    while (unique_.size() > 64) unique_.pop_front();
}

void TextGuard::finish() { done_ = true; }

std::optional<TextMask> TextGuard::between(int64_t a, int64_t b) {
    if (a >= b || b > seen_) throw std::invalid_argument("Pasangan frame salah.");
    auto shown = [&](int64_t index) {  // letak gambar yang tampil di frame itu
        const auto at = std::upper_bound(unique_.begin(), unique_.end(), index, [](int64_t i, const Frame& f) { return i < f.index; });
        return at - unique_.begin() - 1;
    };
    while (shown(a) > kBefore) unique_.pop_front();
    const ptrdiff_t from = shown(a), to = shown(b);
    if (from < 0 || from == to) return TextMask{};

    const auto& first = unique_[size_t(from)].img;
    const auto& second = unique_[size_t(to)].img;
    const int w = first.w, h = first.h;
    Plane big(first.px.size());
    int count = 0;
    for (size_t i = 0; i < big.size(); ++i) count += big[i] = std::abs(second.px[i] - first.px[i]) > kJump;
    if (count < kPixels) return TextMask{};

    // Gambar yang harus sama diamnya: sesudah b untuk yang muncul, sebelum a untuk yang hilang.
    std::vector<const Plane*> after, before;
    const ptrdiff_t size = ptrdiff_t(unique_.size());
    for (ptrdiff_t i = to + 1; i < size && i <= to + kAhead && unique_[size_t(i)].index <= b + kWait; ++i) after.push_back(&unique_[size_t(i)].img.px);
    for (ptrdiff_t i = from - 1; i >= 0 && i >= from - kBefore; --i) before.push_back(&unique_[size_t(i)].img.px);
    const bool enough = int(after.size()) == kAhead || seen_ >= b + kWait;
    if (before.empty()) return TextMask{};  // tanpa frame sebelumnya, pudar tidak bisa dibedakan

    TextMask mask{w, h, Plane(big.size())};
    bool any = false, unsure = false;
    for (const Area& area : areas(big, w, h)) {
        auto stays = [&](const std::vector<const Plane*>& v, const Plane& p) { return std::all_of(v.begin(), v.end(), [&](const Plane* q) { return quiet(area, p, *q); }); };
        const bool comes = stays(after, second.px) && !fading(area, *before[0], first.px, second.px) && !moved(area, second.px, first.px, w, h);
        const bool goes = !comes && int(before.size()) == kBefore && stays(before, first.px) &&
                          (after.empty() || !fading(area, *after[0], second.px, first.px)) && !moved(area, first.px, second.px, w, h);
        if (!comes && !goes) continue;
        if (restless(area, *before[0], first.px, w, h) > kRestless || (!after.empty() && restless(area, second.px, *after[0], w, h) > kRestless)) continue;
        if (comes ? !enough : after.empty() && seen_ < b + kWait) {
            if (!done_) unsure = true;
            continue;
        }
        any = true;
        for (const int i : area.all) mask.on[size_t(i)] = 1;
    }
    if (unsure) return {};
    if (!any) return TextMask{};
    mask.on = grow(mask.on, w, h, 2);  // tepi halus dan bayangan huruf
    return mask;
}
