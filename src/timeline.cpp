#include "timeline.h"

#include <emmintrin.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <format>
#include <stdexcept>
#include <utility>

namespace {
constexpr double kSame = 1.5;           // beda blok terbesar yang masih dianggap kembar
constexpr double kCut = 12, kFlash = 20;    // beda gambar dan beda kecerahan, tingkat 0-255
constexpr double kAlways = 60;          // gambar sebeda ini selalu cut, juga saat adegan berganti tiap frame
constexpr double kTimes = 3, kPlus = 2;     // harus sekian kali lebih besar daripada tetangganya
constexpr size_t kBefore = 8, kAfter = 4;   // tetangga yang dilihat
constexpr double kEdge = 1e-4;          // detik; lebih dekat dari ini = waktu yang sama

[[noreturn]] void bad(const std::string& why) { throw std::invalid_argument(why); }

struct Change { double diff = 0, light = 0; };  // terhadap frame unik sebelumnya

struct Frame {
    int64_t index;
    double time;
    bool changed, fresh;                // gambarnya baru; dan dipakai sebagai ujung gerakan
    Change change;
};

struct Sums { int64_t diff = 0, a = 0, b = 0; };

// Ditulis dengan SSE karena MSVC /O2 salah menjumlah versi C++ biasanya pada gambar berkontras tinggi.
void add(Sums& s, const uint8_t* p, const uint8_t* q, int n) {
    const __m128i zero = _mm_setzero_si128();
    auto total = [](__m128i v) { return _mm_cvtsi128_si32(v) + _mm_cvtsi128_si32(_mm_srli_si128(v, 8)); };
    auto step = [&](__m128i x, __m128i y) {
        s.diff += total(_mm_sad_epu8(x, y));
        s.a += total(_mm_sad_epu8(x, zero));
        s.b += total(_mm_sad_epu8(y, zero));
    };
    int i = 0;
    for (; i + 16 <= n; i += 16)
        step(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(q + i)));
    if (i == n) return;
    alignas(16) uint8_t x[16]{}, y[16]{};
    std::copy(p + i, p + n, x);
    std::copy(q + i, q + n, y);
    step(_mm_load_si128(reinterpret_cast<const __m128i*>(x)), _mm_load_si128(reinterpret_cast<const __m128i*>(y)));
}

struct Compared { double worst, mean, light; };

Compared compare(const SmallLuma& a, const SmallLuma& b) {
    // Blok sekitar 30x30. Sisa di tepi dibagi rata supaya tidak ada blok setipis satu piksel.
    const int cols = std::max(1, (a.w + 15) / 30), rows = std::max(1, (a.h + 15) / 30);
    Compared c{};
    int64_t total = 0, light = 0;
    for (int r = 0; r < rows; ++r)
        for (int k = 0; k < cols; ++k) {
            const int x0 = a.w * k / cols, x1 = a.w * (k + 1) / cols, y0 = a.h * r / rows, y1 = a.h * (r + 1) / rows;
            Sums sum;
            for (int y = y0; y < y1; ++y) add(sum, a.px.data() + size_t(y) * a.w + x0, b.px.data() + size_t(y) * a.w + x0, x1 - x0);
            c.worst = std::max(c.worst, double(sum.diff) / (int64_t(x1 - x0) * (y1 - y0)));
            total += sum.diff;
            light += sum.b - sum.a;
        }
    const double n = double(a.w) * a.h;
    c.mean = double(total) / n;
    c.light = std::abs(double(light)) / n;
    return c;
}

template <class Get>
double median(const std::vector<Change>& v, Get get) {
    if (v.empty()) return 0;
    std::vector<double> x;
    for (const auto& c : v) x.push_back(get(c));
    const auto mid = x.begin() + ptrdiff_t(x.size() / 2);
    std::nth_element(x.begin(), mid, x.end());
    return x.size() % 2 ? *mid : (*mid + *std::max_element(x.begin(), mid)) / 2;
}
}

struct Timeline::Impl {
    TimelineOptions opt;
    double scale = 1;                   // pengali ambang cut dan flash
    std::deque<Frame> q;                // q[0]: awal gerakan, atau frame yang sedang ditampilkan
    std::deque<Change> history;         // sampai q[0], sejak cut terakhir
    SmallLuma last;                     // frame unik terakhir
    std::vector<Step> out;
    std::vector<int64_t> cuts;
    double lastTime = 0, end = 0;
    int64_t next = 0, count = 0, same = 0;  // frame hasil berikutnya, frame sumber yang masuk, dan yang kembar
    bool still = false, done = false;   // still: tampilkan apa adanya sampai frame unik berikutnya

    double at(int64_t k) const { return double(k) * double(opt.target.den) / double(opt.target.num); }

    void show(double until) {
        for (; at(next) < until - kEdge; ++next) out.push_back({q[0].index, q[0].index, 0});
    }

    void move(const Frame& to) {
        const Frame& from = q[0];
        for (; at(next) < to.time - kEdge; ++next) {
            const double t = at(next);
            if (t < from.time + kEdge) out.push_back({from.index, from.index, 0});
            else out.push_back({from.index, to.index, float((t - from.time) / (to.time - from.time))});
        }
    }

    void pop(size_t n) {
        for (; n; --n) {
            q.pop_front();
            if (!cuts.empty() && cuts.back() == q[0].index) { history.clear(); continue; }  // adegan baru
            if (!q[0].changed) continue;
            history.push_back(q[0].change);
            if (history.size() > kBefore) history.pop_front();
        }
    }

    // Sudah cukup frame sesudah v untuk menilainya?
    bool ready(size_t v) const {
        const auto after = std::count_if(q.begin() + ptrdiff_t(v) + 1, q.end(), [](const Frame& f) { return f.changed; });
        return done || size_t(after) >= kAfter || q.size() > size_t(kAhead);
    }

    bool isCut(size_t v) const {
        if (opt.cut == CutLevel::Off || !q[v].changed) return false;
        if (q[v].change.diff > kAlways * scale) return true;
        std::vector<Change> near(history.begin(), history.end());
        for (size_t i = v + 1, n = 0; i < q.size() && n < kAfter; ++i) if (q[i].changed) { near.push_back(q[i].change); ++n; }
        auto jump = [&](double limit, auto get) {
            const double x = get(q[v].change);
            return x > limit * scale && x > (kTimes * median(near, get) + kPlus) * scale;
        };
        return jump(kCut, [](const Change& c) { return c.diff; }) || jump(kFlash, [](const Change& c) { return c.light; });
    }

    // Mengeluarkan semua langkah yang sudah pasti.
    void advance() {
        while (!q.empty()) {
            if (still) {
                if (q.size() == 1) {
                    if (!done) return;
                    // Panjang hasil = panjang klip, dibulatkan ke frame terdekat.
                    for (const int64_t total = std::llround(end / at(1)); next < total; ++next) out.push_back({q[0].index, q[0].index, 0});
                    q.clear();
                    return;
                }
                if (q[1].changed && (cuts.empty() || cuts.back() != q[1].index)) {
                    if (!ready(1)) return;
                    if (isCut(1)) cuts.push_back(q[1].index);
                }
                show(q[1].time);
                still = !q[1].fresh;
                pop(1);
                continue;
            }
            size_t v = 1;
            while (v < q.size() && !q[v].fresh) ++v;
            if (v > size_t(opt.maxGap)) { still = true; continue; }
            if (v == q.size()) {
                if (!done) return;
                still = true;
                continue;
            }
            if (!ready(v)) return;
            if (isCut(v)) {
                cuts.push_back(q[v].index);
                still = true;
                continue;
            }
            move(q[v]);
            pop(v);
        }
    }
};

Timeline::Timeline(const TimelineOptions& o) : impl_(std::make_unique<Impl>()) {
    if (o.target.num <= 0 || o.target.den <= 0) bad("Fps hasil harus lebih dari 0.");
    if (o.maxGap < 1 || o.maxGap >= kAhead) bad(std::format("maxGap harus 1 sampai {}.", kAhead - 1));
    impl_->opt = o;
    impl_->scale = o.cut == CutLevel::Low ? 1.5 : o.cut == CutLevel::High ? .7 : 1;
}

Timeline::~Timeline() = default;

void Timeline::push(int64_t index, double time, double duration, const SmallLuma& img) {
    auto& m = *impl_;
    if (m.done) bad("Garis waktu sudah selesai.");
    if (img.w <= 0 || img.h <= 0 || img.px.size() != size_t(img.w) * size_t(img.h)) bad("Ukuran gambar kecil salah.");
    if (!std::isfinite(time) || !(duration > 0) || !std::isfinite(duration)) bad("Waktu frame salah.");
    Frame f{index, time, true, true, {}};
    if (m.count) {
        if (time <= m.lastTime || index <= m.q.back().index) bad("Frame harus berurutan.");
        if (img.w != m.last.w || img.h != m.last.h) bad("Ukuran gambar berubah di tengah klip.");
        const auto c = compare(m.last, img);
        f.changed = c.worst > kSame;
        m.same += !f.changed;
        f.fresh = f.changed || !m.opt.dedupe;
        f.change = {c.mean, c.light};
    }
    if (f.changed) m.last = img;
    m.lastTime = time;
    m.end = time + duration;
    ++m.count;
    m.q.push_back(f);
    m.advance();
}

void Timeline::finish() {
    impl_->done = true;
    impl_->advance();
}

std::vector<Step> Timeline::drain() { return std::exchange(impl_->out, {}); }

int64_t Timeline::oldestNeeded() const {
    const auto& m = *impl_;
    if (!m.out.empty()) return m.out.front().a;
    return m.q.empty() ? INT64_MAX : m.q.front().index;
}

int64_t Timeline::duplicates() const { return impl_->same; }
const std::vector<int64_t>& Timeline::cuts() const { return impl_->cuts; }

Rational outputFps(Rational s, int target) {
    if (s.num <= 0 || s.den <= 0 || target <= 0) bad("Fps harus lebih dari 0.");
    // 23,976, 29,97, 59,94, dan sejenisnya: bulat setelah dikali 1001/1000.
    const double fps = double(s.num) / double(s.den), full = fps * 1.001;
    const bool ntsc = std::abs(fps - std::round(fps)) > .01 && std::abs(full - std::round(full)) < .005;
    const Rational r = ntsc ? Rational{int64_t(target) * 1000, 1001} : Rational{target, 1};
    if (double(r.num) / double(r.den) < fps * (1 - 1e-4))
        bad(std::format("Target {} fps lebih rendah daripada klipnya ({:.2f} fps).", target, fps));
    return r;
}
