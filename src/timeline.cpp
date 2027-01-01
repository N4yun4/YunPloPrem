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
constexpr double kPause = .17;          // detik; jeda sependek ini di antara dua gambar adalah gerakan (4 frame film)
constexpr double kAlone = 45;           // gambar yang diapit dua cut disambung ke tetangga yang bedanya di bawah ini; lebih dari itu kilatan
constexpr double kHeld = .3;             // tokoh ditahan, hanya kamera yang bergeser: bedanya paling banyak sekian kali beda gambar di kedua sisinya
constexpr double kNoise = 4;            // gambar ditahan yang berubah karena kompresi: beda blok terbesar
constexpr size_t kLook = 4;             // paling banyak sekian gambar tertahan berturut-turut
constexpr double kCreep = .5;            // beda blok di bawah ini benar-benar diam; di atasnya gerakan atau pudar yang sangat pelan
constexpr size_t kSide = 4;             // celah di tiap sisi yang dipakai untuk meratakan waktu
constexpr double kEdge = 1e-4;          // detik; lebih dekat dari ini = waktu yang sama

[[noreturn]] void bad(const std::string& why) { throw std::invalid_argument(why); }

struct Change { double diff = 0, light = 0, calm = 0, worst = 0; };  // terhadap frame unik sebelumnya

struct Frame {
    int64_t index;
    double time;
    bool changed, fresh;                // gambarnya baru; dan dipakai sebagai ujung gerakan
    Change change;
};

// Gambar unik di mode rata.
struct Node {
    int64_t index;
    double time;
    int64_t gap;                        // jarak ke gambar unik sebelumnya, dalam frame sumber
    double shortest, longest;           // selang waktu antar frame sumber di celah itu
    Change change;
    bool first = false;                 // awal adegan
    bool slow = false;                  // berubah sangat pelan; celah sebelumnya selalu diisi
    bool fill = false;                  // celah sebelumnya diisi gerakan
    double shown = 0;                   // waktu tampilnya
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

struct Compared { double worst, mean, light, calm; };  // calm: seperempat blok paling tenang bedanya di bawah ini

Compared compare(const SmallLuma& a, const SmallLuma& b) {
    // Blok sekitar 30x30. Sisa di tepi dibagi rata supaya tidak ada blok setipis satu piksel.
    const int cols = std::max(1, (a.w + 15) / 30), rows = std::max(1, (a.h + 15) / 30);
    Compared c{};
    int64_t total = 0, light = 0;
    std::vector<double> blocks;
    for (int r = 0; r < rows; ++r)
        for (int k = 0; k < cols; ++k) {
            const int x0 = a.w * k / cols, x1 = a.w * (k + 1) / cols, y0 = a.h * r / rows, y1 = a.h * (r + 1) / rows;
            Sums sum;
            for (int y = y0; y < y1; ++y) add(sum, a.px.data() + size_t(y) * a.w + x0, b.px.data() + size_t(y) * a.w + x0, x1 - x0);
            blocks.push_back(double(sum.diff) / (int64_t(x1 - x0) * (y1 - y0)));
            c.worst = std::max(c.worst, blocks.back());
            total += sum.diff;
            light += sum.b - sum.a;
        }
    const double n = double(a.w) * a.h;
    c.mean = double(total) / n;
    c.light = std::abs(double(light)) / n;
    const auto quarter = blocks.begin() + ptrdiff_t(blocks.size() / 4);
    std::nth_element(blocks.begin(), quarter, blocks.end());
    c.calm = *quarter;
    return c;
}

template <class Get>
double median(const std::vector<Change>& v, Get get) {
    if (v.empty()) return 0;
    std::vector<double> x;
    for (const auto& c : v) x.push_back(get(c));
    const auto mid = x.begin() + ptrdiff_t(x.size() / 2);
    std::nth_element(x.begin(), mid, x.end());
    return (x.size() % 2) ? *mid : (*mid + *std::max_element(x.begin(), mid)) / 2;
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
    // Mode rata: line berisi gambar unik; yang sebelum `judged` sudah diketahui cut atau bukan, yang sebelum `sifted` bukan gambar tertahan, yang sebelum `sent` sudah dijadwalkan.
    std::deque<Node> line;
    size_t judged = 0, sifted = 0, sent = 0;
    double shortest = 1e9, longest = 0; // selang antar frame sumber sejak gambar unik terakhir
    int64_t lastIndex = 0;
    bool even = false;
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
        std::vector<Change> near(history.begin(), history.end());
        for (size_t i = v + 1, n = 0; i < q.size() && n < kAfter; ++i) if (q[i].changed) { near.push_back(q[i].change); ++n; }
        return isCut(q[v].change, near);
    }

    bool isCut(const Change& now, const std::vector<Change>& near) const {
        if (now.diff > kAlways * scale) return true;
        // Tokoh yang digambar tiap beberapa frame melompat berulang kali sementara latarnya tenang; cut mengubah hampir semuanya.
        if (even && now.calm <= kHeld * now.diff) {
            const auto alike = std::count_if(near.begin(), near.end(), [&](const Change& c) { return c.diff >= .5 * now.diff; });
            if (alike >= (near.size() < kBefore ? 1 : 2)) return false;
        }
        auto jump = [&](double limit, auto get) {
            const double x = get(now);
            return x > limit * scale && x > (kTimes * median(near, get) + kPlus) * scale;
        };
        return jump(kCut, [](const Change& c) { return c.diff; }) || jump(kFlash, [](const Change& c) { return c.light; });
    }

    bool moving(int64_t gap, double seconds) const { return gap <= opt.maxGap || seconds <= kPause; }
    bool joined(size_t i) const { return i > 0 && i < line.size() && !line[i].first && moving(line[i].gap, line[i].time - line[i - 1].time); }
    // Gambar terakhir sudah diam terlalu lama untuk disambung ke gambar berikutnya.
    bool resting() const { return !line.empty() && !moving(lastIndex - line.back().index + 1, lastTime - line.back().time); }

    void add(int64_t index, double time, const Change& c, bool slow) {
        line.push_back({index, time, line.empty() ? 0 : index - line.back().index, shortest, longest, c, line.empty(), slow});
        shortest = 1e9;
        longest = 0;
    }

    void judge() {
        for (; judged < line.size(); ++judged) {
            Node& f = line[judged];
            if (f.first) continue;      // frame pertama klip
            if (opt.cut != CutLevel::Off && (f.change.diff > kCut * scale || f.change.light > kFlash * scale)) {
                if (!done && !resting() && line.size() - judged - 1 < kAfter) return;
                std::vector<Change> near(history.begin(), history.end());
                for (size_t i = judged + 1; i < line.size() && i <= judged + kAfter; ++i) near.push_back(line[i].change);
                f.first = isCut(f.change, near);
            }
            if (f.first) {
                history.clear();
                if (judged < 1 || judged - 1 < sent || !line[judged - 1].first || !line[judged - 1].index || f.time - line[judged - 1].time > kPause) continue;
                // Satu gambar di antara dua cut akan diam. Biasanya itu efek yang berubah cepat di gerakan yang sama.
                Node& alone = line[judged - 1];
                Node& weak = alone.change.diff < f.change.diff ? alone : f;
                if (weak.change.diff < kAlone * scale) weak.first = false;
                continue;
            }
            history.push_back(f.change);
            if (history.size() > kBefore) history.pop_front();
        }
    }

    // Anime menggambar tokohnya tiap 2 sampai 4 frame sementara kameranya bergeser tiap frame. Gambar di antaranya dilewati
    // supaya tokohnya bergerak terus; geseran kameranya ikut terisi.
    void sift() {
        const bool closed = done || resting();
        while (sifted < judged) {
            const Node& f = line[sifted];
            if (!sifted || f.first || f.slow) { ++sifted; continue; }
            const Node& before = line[sifted - 1];
            auto small = [&](const Node& big) { return f.change.diff <= kHeld * big.change.diff || (f.change.worst <= kHeld * big.change.worst && f.change.diff <= .6 * big.change.diff); };
            bool held = before.first || small(before);
            for (size_t i = sifted + 1; held; ++i) {
                if (i >= judged && !(closed && judged == line.size())) return;  // belum tahu gambar berikutnya
                if (i >= judged) { held = done && !before.first && end - before.time <= kPause + kEdge; break; }            // tertahan sampai klipnya habis
                if (i > sifted + kLook || line[i].time - before.time > kPause + kEdge) { held = false; break; }
                if (line[i].first) { held = !before.first; break; }             // tertahan sampai cut
                if (small(line[i])) break;
            }
            if (!held) { ++sifted; continue; }
            if (sifted + 1 < line.size()) {
                Node& after = line[sifted + 1];
                after.gap += f.gap;
                after.shortest = std::min(after.shortest, f.shortest);
                after.longest = std::max(after.longest, f.longest);
            }
            line.erase(line.begin() + ptrdiff_t(sifted));
            --judged;
        }
    }

    // Waktu gambar i setelah iramanya diratakan. Rekaman 47 fps di berkas 60 fps memberi jarak 1 1 1 2 padahal geraknya sama besar.
    double flat(size_t i) const {
        if (!joined(i)) return line[i].time;
        size_t a = i, b = i;
        int64_t lo = INT64_MAX, hi = 0;
        double least = 1e9, most = 0;
        auto fits = [&](size_t k) {     // celah sebelum gambar k
            if (!joined(k)) return false;
            const int64_t l = std::min(lo, line[k].gap), h = std::max(hi, line[k].gap);
            if (h - l > 2 || h > 2 * l) return false;
            lo = l; hi = h;
            least = std::min(least, line[k].shortest);
            most = std::max(most, line[k].longest);
            return true;
        };
        bool left = true, right = true;
        for (size_t s = 0; s < kSide; ++s) {
            right = right && fits(b + 1);
            b += right;
            left = left && fits(a);
            a -= left;
        }
        if (b - a < 3 || lo == hi || most > 1.3 * least) return line[i].time;  // terakhir: VFR, waktunya sudah benar
        double x = 0, y = 0, xx = 0, xy = 0;
        const double many = double(b - a + 1);
        for (size_t k = a; k <= b; ++k) {
            const double u = double(k) - double(i), v = double(line[k].index - line[i].index);
            x += u; y += v; xx += u * u; xy += u * v;
        }
        const double off = std::clamp((y * xx - x * xy) / (many * xx - x * x), -1., 1.);
        return line[i].time + off * (line[b].time - line[a].time) / double(line[b].index - line[a].index);
    }

    void schedule(size_t i) {
        Node& f = line[i];
        f.fill = joined(i) || f.slow;
        f.shown = f.time;
        if (!joined(i)) return;
        const double unit = (f.time - line[i - 1].time) / double(f.gap);
        f.shown = flat(i);
        // Gambar terakhir adegan dimundurkan sampai tepat sebelum cut; beberapa celah terakhirnya ikut melambat sedikit.
        size_t tip = i;
        while (tip < i + kSide && joined(tip + 1)) ++tip;
        const bool cut = tip + 1 < line.size() ? line[tip + 1].first : done;
        const double stop = tip + 1 < line.size() ? line[tip + 1].time : end;
        if (cut && tip < i + kSide && stop - line[tip].time < kPause + kEdge) {
            size_t from = i - 1;
            while (from + kSide > tip && joined(from)) --from;
            const double to = at(int64_t(std::ceil((stop - kEdge) / at(1))) - 1), a = line[from].shown, b = flat(tip);
            if (to > b && b > a) f.shown = a + (f.shown - a) * (to - a) / (b - a);
        } else if (tip > i) f.shown = std::min(f.shown, line[i + 1].time - .25 * unit);
        f.shown = std::max(f.shown, std::min(line[i - 1].shown + .25 * unit, f.time));
    }

    void advanceEven() {
        judge();
        sift();
        const bool closed = done || resting();
        while (sent < sifted && (sent + kSide + 1 < sifted || (closed && sifted == line.size()))) {
            schedule(sent);
            const Node& f = line[sent];
            if (sent) {
                if (f.first) cuts.push_back(f.index);
                if (f.fill) move({f.index, f.shown, true, true, {}});
                else show(f.shown);
                q.pop_front();
            }
            q.push_back({f.index, f.shown, true, true, {}});
            ++sent;
        }
        for (; sent > kSide + 2; --sent, --sifted, --judged) line.pop_front();
        if (!closed || sent < line.size() || q.empty()) return;
        if (!done) return show(lastTime);
        for (const int64_t total = std::llround(end / at(1)); next < total; ++next) out.push_back({q[0].index, q[0].index, 0});
        q.clear();
        line.clear();
    }

    // Mengeluarkan semua langkah yang sudah pasti.
    void advance() {
        if (even) return advanceEven();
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
    impl_->even = o.even && o.dedupe;
    impl_->scale = o.cut == CutLevel::Low ? 1.5 : o.cut == CutLevel::High ? .7 : 1;
}

Timeline::~Timeline() = default;

void Timeline::push(int64_t index, double time, double duration, const SmallLuma& img) {
    auto& m = *impl_;
    if (m.done) bad("Garis waktu sudah selesai.");
    if (img.w <= 0 || img.h <= 0 || img.px.size() != size_t(img.w) * size_t(img.h)) bad("Ukuran gambar kecil salah.");
    if (!std::isfinite(time) || !(duration > 0) || !std::isfinite(duration)) bad("Waktu frame salah.");
    bool slow = false;
    Frame f{index, time, true, true, {}};
    if (m.count) {
        if (time <= m.lastTime || index <= m.lastIndex) bad("Frame harus berurutan.");
        if (img.w != m.last.w || img.h != m.last.h) bad("Ukuran gambar berubah di tengah klip.");
        const auto c = compare(m.last, img);
        f.changed = c.worst > kSame;
        if (m.even) {
            const Node& l = m.line.back();
            if (f.changed && c.worst <= kNoise && c.mean <= (l.first ? .5 : .07 * l.change.diff) && time - l.time <= kPause) f.changed = false;
            // Setelah diam lama, gerakan dimulai dari frame tepat sebelumnya, bukan dari awal diamnya.
            if (f.changed && m.resting() && m.line.back().index != m.lastIndex) m.add(m.lastIndex, m.lastTime, {}, false);
            slow = !f.changed && c.worst > kCreep && !m.moving(index - m.line.back().index + 1, 2 * time - m.lastTime - m.line.back().time);
        }
        m.same += !f.changed;
        f.fresh = f.changed || !m.opt.dedupe;
        f.change = {c.mean, c.light, c.calm, c.worst};
    }
    if (f.changed || slow) m.last = img;
    if (m.count) {
        m.shortest = std::min(m.shortest, time - m.lastTime);
        m.longest = std::max(m.longest, time - m.lastTime);
    }
    m.lastTime = time;
    m.lastIndex = index;
    m.end = time + duration;
    ++m.count;
    if (!m.even) m.q.push_back(f);
    else if (f.changed || slow) {
        m.add(index, time, f.change, slow);
    }
    m.advance();
}

void Timeline::finish() {
    impl_->done = true;
    impl_->advance();
}

std::vector<Step> Timeline::drain() { return std::exchange(impl_->out, {}); }

std::vector<int64_t> Timeline::needed() const {
    const auto& m = *impl_;
    std::vector<int64_t> v;
    for (const auto& s : m.out) v.insert(v.end(), {s.a, s.b});
    for (const auto& f : m.q) v.push_back(f.index);
    for (size_t i = m.sent; i < m.line.size(); ++i) v.push_back(m.line[i].index);
    if (m.even && m.resting()) v.push_back(m.lastIndex);
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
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
