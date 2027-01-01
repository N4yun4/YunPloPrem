// Uji pengenal huruf. test_text.exe [buatan|amv|hsin] [rinci]. "buatan" tanpa GPU; sisanya klip asli.
#include "../src/rife_engine.h"
#include "../src/text_guard.h"
#include "../src/timeline.h"
#include "uji.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <functional>
#include <map>
#include <sstream>

constexpr int W = 480, H = 270;

static SmallLuma scene() {  // latar yang tidak rata
    SmallLuma s{W, H, Bytes(size_t(W) * H)};
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) s.px[size_t(y) * W + x] = uint8_t(60 + (x / 9 + y / 7) % 5 * 6);
    return s;
}

// Tiga "huruf" bergaris di (x, y), dengan kepekatan 0 sampai 1.
static SmallLuma letters(SmallLuma s, double opacity, int x0 = 200, int y0 = 120) {
    for (int n = 0; n < 3; ++n)
        for (int y = 0; y < 20; ++y)
            for (int x = 0; x < 12; ++x) {
                if (!(x < 3 || x >= 9 || y / 3 % 3 == n)) continue;
                auto& p = s.px[size_t(y0 + y) * W + x0 + n * 15 + x];
                p = uint8_t(std::lround(p + (235 - p) * opacity));
            }
    return s;
}

using Scene = std::function<SmallLuma(int)>;

// Memutar n frame; kembar dikenali seperti di garis waktu. Hasil: luas area tiap pasangan (i, i + 1) yang dijaga.
static std::map<int64_t, int64_t> play(int n, const Scene& at, int64_t* waited = nullptr) {
    TextGuard g;
    std::map<int64_t, int64_t> got;
    int64_t ask = 0;
    SmallLuma last;
    auto take = [&](int64_t seen) {
        for (; ask < seen; ++ask) {
            const auto m = g.between(ask, ask + 1);
            if (!m) { if (waited) *waited = std::max(*waited, seen - ask - 1); return; }
            if (const auto on = std::count(m->on.begin(), m->on.end(), 1)) got[ask] = on;
        }
    };
    for (int i = 0; i < n; ++i) {
        const auto img = at(i);
        g.push(i, img, i && img.px == last.px);
        last = img;
        take(i);
    }
    g.finish();
    take(n - 1);
    if (ask != n - 1) throw std::runtime_error("penjaga tidak pernah menjawab");
    return got;
}

static SmallLuma alive(SmallLuma s, int i) {  // latar yang sedikit berubah, supaya tiap frame unik
    for (size_t k = 0; k < s.px.size(); ++k) s.px[k] = uint8_t(s.px[k] + (int(k / 37) + i) % 4);
    return s;
}

static void synthetic() {
    const auto bg = scene();
    auto only = [](const std::map<int64_t, int64_t>& m, int64_t i) { return m.size() == 1 && m.begin()->first == i; };
    auto text = [&](int i, bool on) { return alive(on ? letters(bg, 1) : bg, i); };

    int64_t waited = 0;
    auto m = play(30, [&](int i) { return text(i, i >= 12); }, &waited);
    check(only(m, 11) && m[11] > 500 && m[11] < 2500, std::format("huruf muncul tertangkap, luas {} piksel", m.empty() ? 0 : m.begin()->second));
    check(waited > 0 && waited <= TextGuard::kAhead, std::format("menunggu {} frame", waited));
    check(only(play(30, [&](int i) { return text(i, i < 12); }), 11), "huruf hilang tertangkap");
    check(only(play(30, [&](int i) { return i < 12 ? alive(letters(bg, 1), i) : alive(letters(bg, 1, 212, 118), i); }), 11), "kata yang berganti tertangkap");
    check(play(40, [&](int i) { return alive(letters(bg, std::clamp((i - 10) / 8., 0., 1.)), i); }).empty(), "memudar masuk 8 frame dibiarkan");
    check(play(40, [&](int i) { return alive(letters(bg, std::clamp((20 - i) / 8., 0., 1.)), i); }).empty(), "memudar keluar 8 frame dibiarkan");
    check(play(40, [&](int i) { return alive(letters(bg, std::clamp((i - 10) / 3., 0., 1.)), i); }).empty(), "memudar masuk 3 frame dibiarkan");
    check(play(40, [&](int i) { return alive(letters(bg, 1, 20 + 6 * i), i); }).empty(), "benda bergerak 6 piksel per frame dibiarkan");
    check(play(36, [&](int i) { return alive(letters(bg, 1, 20 + 30 * (i / 3)), i); }).empty(), "gambar yang ditahan 3 frame dibiarkan");
    check(play(20, [&](int i) { return text(i, i >= 1); }).empty(), "huruf di frame kedua dibiarkan");
    check(play(20, [&](int i) { return text(i, i >= 19); }).empty(), "huruf di frame terakhir dibiarkan");
    check(play(20, [&](int i) { return text(i, true); }).empty(), "huruf yang sudah ada sejak awal dibiarkan");

    // 24 fps di dalam 60 fps: tiap gambar tampil 2 atau 3 kali.
    m = play(80, [&](int i) { return text(i * 2 / 5, i * 2 / 5 >= 12); }, &(waited = 0));
    check(only(m, 29) && waited <= TextGuard::kWait, std::format("huruf muncul di klip berframe kembar tertangkap, menunggu {} frame", waited));
    // Kata di atas gambar yang membeku: tidak ada frame unik lagi sesudahnya.
    auto frozen = [&](int i) { return i < 10 ? alive(bg, i) : i < 12 ? alive(bg, 10) : alive(letters(bg, 1), 10); };
    check(only(play(40, frozen, &(waited = 0)), 11) && waited <= TextGuard::kWait, std::format("huruf di atas gambar beku tertangkap, menunggu {} frame", waited));
    check(play(60, [&](int i) { return alive(letters(bg, 1, 60 + 40 * (i / 8 % 5)), i / 8); }).size() <= 7, "gambar yang ditahan 8 frame tidak macet");

    const SmallLuma one{1, 1, {9}}, wide{2000, 1, Bytes(2000)};
    for (const auto& s : {one, wide}) {
        TextGuard g;
        for (int i = 0; i < 12; ++i) { auto t = s; std::fill(t.px.begin(), t.px.end(), uint8_t(i < 6 ? 0 : 255)); g.push(i, t, false); }
        g.finish();
        check(g.between(5, 6)->on.empty(), std::format("gambar {}x{} aman", s.w, s.h));
    }
    TextGuard g;
    g.push(0, one, false);
    check(throws<std::invalid_argument>([&] { g.push(0, one, false); }) && throws<std::invalid_argument>([&] { g.push(1, wide, false); }) &&
          throws<std::invalid_argument>([&] { g.between(0, 1); }), "urutan, ukuran, dan pasangan yang salah ditolak");

    // Keadaan terburuk: seluruh layar melompat lalu diam.
    TextGuard slow;
    for (int i = 0; i < 20; ++i) { auto t = alive(bg, i); if (i >= 10) for (auto& p : t.px) p = uint8_t(p + 100); slow.push(i, t, false); }
    const auto s = std::chrono::steady_clock::now();
    slow.between(9, 10);
    std::cout << std::format("       pasangan terberat {:.1f} ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s).count());
}

// Baris: <frame sebelum> <muncul|hilang|pudar>; selain itu keterangan.
static std::map<int64_t, std::string> marked(const char* file) {
    std::ifstream f(file);
    if (!f) throw std::runtime_error(std::string("tidak ada: ") + file);
    std::map<int64_t, std::string> v;
    for (std::string line, kind; std::getline(f, line);) {
        if (line.starts_with('#')) continue;
        std::istringstream s(line);
        if (int64_t n; s >> n >> kind) v[n] = kind;
    }
    return v;
}

static void clip(const char* name, const char* file, const std::map<int64_t, std::string>& want, int64_t wrong, bool print) {
    const auto in = VideoIn::open(std::filesystem::path("data/klip") / file);
    const auto& i = in->info();
    const auto engine = RifeEngine::create("models/onnx-campur-garis", "models/cache/cpp", {i.width, i.height, i.bits, i.color});
    Timeline line({outputFps(i.fps, 480)});
    TextGuard guard;
    std::deque<std::pair<int64_t, int64_t>> ask;
    std::map<int64_t, TextMask> got;
    int64_t frames = 0, held = 0;
    double spent = 0;
    auto take = [&] {
        for (const auto& s : line.drain()) if (s.a != s.b && (ask.empty() || ask.back().first != s.a)) ask.emplace_back(s.a, s.b);
        for (; !ask.empty(); ask.pop_front()) {
            const auto m = guard.between(ask[0].first, ask[0].second);
            if (!m) break;
            if (!m->on.empty()) got[ask[0].first] = *m;
        }
        held = std::max(held, frames - 1 - (ask.empty() ? line.oldestNeeded() : ask[0].first));
    };
    while (const auto f = in->next()) {
        const auto img = engine->small(*f);
        const auto same = line.duplicates();
        line.push(f->index, f->time, f->duration, img);
        ++frames;
        const auto s = std::chrono::steady_clock::now();
        guard.push(f->index, img, line.duplicates() != same);
        take();
        spent += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s).count();
    }
    line.finish();
    guard.finish();
    take();
    int64_t sudden = 0, caught = 0, faded = 0, extra = 0;
    for (const auto& [at, kind] : want) if (kind != "pudar") { ++sudden; caught += got.contains(at); } else faded += got.contains(at);
    for (const auto& [at, m] : got) extra += !want.contains(at);
    if (print) for (const auto& [at, m] : got) {
        int x0 = m.w, y0 = m.h, x1 = 0, y1 = 0;
        for (int k = 0; k < m.w * m.h; ++k) if (m.on[size_t(k)]) { x0 = std::min(x0, k % m.w); x1 = std::max(x1, k % m.w); y0 = std::min(y0, k / m.w); y1 = std::max(y1, k / m.w); }
        std::cout << std::format("  {} {} {} {} {} {}\n", at, x0, y0, x1 - x0 + 1, y1 - y0 + 1, std::count(m.on.begin(), m.on.end(), 1));
    }
    std::cout << std::format("       {}: {} frame, {} dijaga, paling banyak {} frame ditahan, {:.3f} ms per frame\n", name, frames, got.size(), held, spent / double(frames));
    check(caught == sudden, std::format("{}: {} dari {} kejadian mendadak tertangkap", name, caught, sudden));
    check(!faded, std::format("{}: {} huruf memudar ikut tertangkap", name, faded));
    check(extra <= wrong, std::format("{}: {} salah tangkap (batas {})", name, extra, wrong));
}

int main(int argc, char** argv) try {
    const std::string part = argc > 1 ? argv[1] : "";
    const bool print = argc > 2;
    if (part.empty() || part == "buatan") synthetic();
    if (part != "buatan") pickGpu();
    if (part.empty() || part == "amv") clip("amv", "video_v12.mp4", marked("data/teks_v12.txt"), 10, print);
    if (part.empty() || part == "hsin") clip("hsin", "h4_131_D_24m50_8s.mp4", {}, 3, print);
    return verdict();
} catch (const std::exception& e) {
    std::cout << "GAGAL  " << e.what() << std::endl;
    return 1;
}
