// Uji garis waktu dengan gambar buatan. Tanpa GPU; dikompilasi dengan Debug CRT untuk memeriksa memori.
#include "../src/timeline.h"
#include "uji.h"

#include <crtdbg.h>

#include <algorithm>
#include <format>
#include <functional>
#include <set>

static const Rational k480{480, 1};

static SmallLuma flat(double v, int w = 480, int h = 270) { return {w, h, Bytes(size_t(w) * h, uint8_t(std::lround(v)))}; }

// Pola acak yang tetap untuk satu adegan, digeser x piksel.
static SmallLuma scene(int seed, int x, int light = 0) {
    SmallLuma s{480, 270, Bytes(480 * 270)};
    for (int y = 0; y < 270; ++y)
        for (int i = 0; i < 480; ++i) {
            const uint32_t h = (uint32_t((i + x) / 36) * 73856093u ^ uint32_t(y / 36) * 19349663u ^ uint32_t(seed) * 83492791u) * 2654435761u;
            s.px[size_t(y) * 480 + i] = uint8_t(std::min(255, int(60 + (h >> 25)) + light));
        }
    return s;
}

struct Src { double time, duration; SmallLuma img; };
struct Out { std::vector<Step> steps; std::vector<int64_t> cuts; bool order = true, held = true; };

static Out run(const std::vector<Src>& in, TimelineOptions o) {
    Timeline t(o);
    Out r;
    int64_t oldest = 0;
    auto take = [&](int64_t newest) {
        const auto got = t.drain();
        for (const auto& s : got) {
            r.order &= s.a >= oldest && s.b >= s.a && s.b <= newest && (s.a == s.b || (s.t > 0 && s.t < 1));
            if (!r.steps.empty()) r.order &= s.a >= r.steps.back().a;
            r.steps.push_back(s);
        }
        r.order &= t.oldestNeeded() >= oldest;
        oldest = t.oldestNeeded();
        r.held &= newest - oldest <= Timeline::kAhead;
    };
    for (size_t i = 0; i < in.size(); ++i) {
        t.push(int64_t(i), in[i].time, in[i].duration, in[i].img);
        take(int64_t(i));
    }
    t.finish();
    take(int64_t(in.size()) - 1);
    r.cuts = t.cuts();
    return r;
}

static std::vector<Src> at(double fps, int n, const std::function<SmallLuma(int)>& f) {
    std::vector<Src> v;
    for (int i = 0; i < n; ++i) v.push_back({i / fps, 1 / fps, f(i)});
    return v;
}
static double place(const Step& s) { return double(s.a) + double(s.b - s.a) * s.t; }
static bool ai(const Step& s) { return s.a != s.b; }
static bool crosses(const Out& r, int64_t cut) {
    return std::any_of(r.steps.begin(), r.steps.end(), [&](const Step& s) { return s.a < cut && s.b >= cut; });
}
static void sane(const Out& r, const std::string& name) { check(r.order && r.held, name + ": urutan benar, paling banyak 6 frame ditahan"); }

static void regular() {
    const auto r = run(at(60, 10, [](int i) { return scene(1, i * 3); }), {k480});
    bool ok = r.steps.size() == 80;
    for (size_t k = 0; ok && k < 80; ++k) {
        const auto& s = r.steps[k];
        if (k % 8 == 0 || k > 72) ok = !ai(s) && s.a == int64_t(k / 8);
        else ok = s.a == int64_t(k / 8) && s.b == s.a + 1 && std::abs(s.t - double(k % 8) / 8) < 1e-5;
    }
    check(ok, std::format("60 -> 480: 80 langkah, tiap ke-8 asli, t naik 0,125 ({} langkah)", r.steps.size()));
    sane(r, "60 -> 480");

    const Rational ntsc = outputFps({60000, 1001}, 480);
    const auto n = run(at(60000 / 1001., 600, [](int i) { return scene(1, i * 3); }), {ntsc});
    bool eight = n.steps.size() == 4800;
    for (size_t k = 0; eight && k < 4800; k += 8) eight = !ai(n.steps[k]) && n.steps[k].a == int64_t(k / 8);
    check(eight, "59,94 -> 479,52: tepat 8x selama 10 detik");
    const auto film = run(at(24000 / 1001., 240, [](int i) { return scene(1, i * 3); }), {k480});
    check(film.steps.size() == 4805, std::format("23,976 -> 480: 4805 frame untuk 10,01 detik (dapat {})", film.steps.size()));
    sane(film, "23,976 -> 480");
}

static void rates() {
    auto is = [](Rational s, int t, int64_t num, int64_t den) { const auto r = outputFps(s, t); return r.num == num && r.den == den; };
    check(is({60000, 1001}, 480, 480000, 1001) && is({24000, 1001}, 480, 480000, 1001) && is({2997, 100}, 240, 240000, 1001),
          "fps NTSC menghasilkan target NTSC");
    check(is({60, 1}, 480, 480, 1) && is({25, 1}, 480, 480, 1) && is({59500, 1000}, 480, 480, 1) && is({60, 1}, 60, 60, 1), "fps bulat dan fps lain tetap");
    auto bad = [](Rational s, int t) { return throws<std::invalid_argument>([&] { outputFps(s, t); }); };
    check(bad({60, 1}, 30) && bad({120, 1}, 100) && bad({60, 1}, 0) && bad({0, 1}, 480) && bad({60, 0}, 480), "target di bawah sumber dan fps kosong ditolak");
}

static void variable() {
    std::vector<Src> v;
    double t = 0;
    for (int i = 0; const double d : {.010, .030, .020, .020}) { v.push_back({t, d, scene(1, 4 * i++)}); t += d; }
    const auto r = run(v, {{1000, 1}});
    bool ok = r.steps.size() == 80;
    for (size_t k = 0; ok && k < 60; ++k) {
        const double ms = double(k), want = ms < 10 ? ms / 10 : ms < 40 ? 1 + (ms - 10) / 30 : 2 + (ms - 40) / 20;
        ok = std::abs(place(r.steps[k]) - want) < 1e-4;
    }
    check(ok, "VFR 10, 30, 20 ms: t cocok dengan waktunya");
    sane(r, "VFR");
}

// Posisi gerakan tiap langkah, dari posisi frame sumbernya.
static std::vector<double> path(const Out& r, const std::vector<int>& pos) {
    std::vector<double> p;
    for (const auto& s : r.steps) p.push_back(pos[size_t(s.a)] + (pos[size_t(s.b)] - pos[size_t(s.a)]) * double(s.t));
    return p;
}

static void duplicates() {
    std::vector<int> twos;
    for (int i = 0; i < 60; ++i) twos.push_back(i / 2);
    auto images = [](const std::vector<int>& pos) { return at(60, int(pos.size()), [&](int i) { return scene(1, pos[size_t(i)] * 5); }); };
    const auto r = run(images(twos), {k480});
    auto p = path(r, twos);
    p.resize(480 - 16);     // frame unik terakhir ditahan
    check(std::set(p.begin(), p.end()).size() == p.size(), "gerakan 30 fps di 60 fps: semua posisi berbeda");
    sane(r, "gerakan 30 fps");

    const std::vector<int> odd{0, 1, 1, 2, 3, 3, 3, 4};
    const auto q = path(run(images(odd), {k480}), odd);
    bool rising = q.size() == 64;
    for (size_t k = 1; rising && k <= 56; ++k) rising = q[k] > q[k - 1];
    check(rising, "tersendat tidak teratur: semua celah terisi");

    const auto off = run(images(odd), {k480, false});
    check(std::count_if(off.steps.begin(), off.steps.end(), ai) == 49, "pembersih duplikat mati: tiap pasang frame diisi");

    // Gambar yang sama selama n frame di antara dua gerakan.
    auto still = [&](int n) {
        std::vector<int> pos{0, 1, 2};
        pos.insert(pos.end(), size_t(n - 1), 2);
        for (int i = 3; i < 8; ++i) pos.push_back(i);
        const auto s = run(images(pos), {k480});
        sane(s, std::format("diam {} frame", n));
        return std::count_if(s.steps.begin(), s.steps.end(), [&](const Step& x) { return ai(x) && x.a >= 2 && x.a < 2 + n; });
    };
    check(still(4) == 31, "diam 4 frame: diisi gerakan");
    check(still(5) == 0, "diam 5 frame: tidak ada langkah AI");
    check(still(200) == 0, "diam 200 frame: tidak ada langkah AI");
}

static void gentle() {
    // Titik 40x40 di 1080p = 10x10 di gambar kecil, bergerak 8 piksel layar per frame.
    const auto dot = at(60, 60, [](int i) {
        auto s = flat(40);
        for (int y = 100; y < 110; ++y) for (int x = 0; x < 10; ++x) s.px[size_t(y) * 480 + 50 + i * 2 + x] = 200;
        return s;
    });
    const auto r = run(dot, {k480});
    check(std::count_if(r.steps.begin(), r.steps.end(), ai) == 59 * 7, "titik kecil bergerak di layar diam: tidak ada yang dianggap kembar");

    for (const double rate : {.1, .3, .5, .9}) {
        const auto v = at(60, 120, [&](int i) { return flat(130 - i * rate); });
        const auto f = run(v, {k480});
        double most = 0, before = 130;
        for (const auto& s : f.steps) {
            const double a = v[size_t(s.a)].img.px[0], b = v[size_t(s.b)].img.px[0], now = a + (b - a) * s.t;
            most = std::max(most, std::abs(now - before));
            before = now;
        }
        check(f.steps.size() == 960 && most <= 1.5 && f.cuts.empty(), std::format("fade {:.1f} tingkat per frame: lompatan terbesar {:.2f}", rate, most));
    }
}

static void contrast() {
    int missed = 0;
    for (int d = 13; d <= 255; ++d)
        for (const bool up : {true, false}) {
            const auto r = run(at(60, 8, [&](int i) { return flat((i < 4) == up ? 0 : d); }), {k480});
            missed += r.cuts != std::vector<int64_t>{4} || crosses(r, 4);
        }
    check(!missed, std::format("cut dengan beda 13 sampai 255 tingkat, terang dan gelap: {} terlewat", missed));

    // Bintik acak hitam putih. MSVC /O2 pernah salah menjumlah gambar sekontras ini: beda 85 terbaca 13.
    auto noise = [](uint32_t seed) {
        auto s = flat(0);
        for (auto& p : s.px) p = uint8_t((seed = seed * 1664525u + 1013904223u) >> 24);
        return s;
    };
    TimelineOptions low{k480};
    low.cut = CutLevel::Low;
    const auto r = run(at(60, 20, [&](int i) { return noise(i < 10 ? 1 : 2); }), low);
    check(r.cuts == std::vector<int64_t>{10}, "cut antar gambar berkontras tinggi");
}

static void cuts() {
    const auto hard = run(at(60, 40, [](int i) { return scene(i < 20 ? 1 : 2, i * 3); }), {k480});
    check(hard.cuts == std::vector<int64_t>{20} && !crosses(hard, 20), "cut tertangkap, tidak ada langkah yang menyeberang");
    bool hold = hard.steps.size() == 320;
    for (size_t k = 152; hold && k < 160; ++k) hold = !ai(hard.steps[k]) && hard.steps[k].a == 19;
    check(hold && !ai(hard.steps[160]) && hard.steps[160].a == 20, "frame terakhir ditahan tepat sampai cut");
    sane(hard, "cut");

    for (const int gap : {2, 3, 4, 5}) {
        const auto r = run(at(60, 40, [&](int i) { return i < 20 ? scene(1, std::min(i, 20 - gap) * 5) : scene(2, i * 5); }), {k480});
        check(r.cuts == std::vector<int64_t>{20} && !crosses(r, 20), std::format("cut setelah {} frame yang sama", gap));
        sane(r, "cut setelah duplikat");
    }
    const auto twos = run(at(60, 60, [](int i) { return scene(i < 30 ? 1 : 2, i / 2 * 8); }), {k480});
    check(twos.cuts == std::vector<int64_t>{30}, std::format("gerakan cepat 30 fps di 60 fps: hanya cut asli yang tertangkap ({})", twos.cuts.size()));

    const auto flash = run(at(60, 40, [](int i) { return scene(1, i, i == 20 ? 90 : 0); }), {k480});
    check(!crosses(flash, 20) && !crosses(flash, 21), "flash satu frame: tidak ada langkah yang menyeberang");
    const auto strobe = run(at(60, 40, [](int i) { return i < 10 || i >= 30 ? scene(1, i) : flat(i % 2 ? 235 : 16); }), {k480});
    bool mixed = false;
    for (int64_t c = 10; c <= 30; ++c) mixed |= crosses(strobe, c);
    check(!mixed, "strobo hitam putih tiap frame: tidak ada frame campuran");
    const auto veil = run(at(60, 40, [](int i) { return i < 20 ? scene(1, i) : scene(2, i, std::max(0, 75 - (i - 20) * 15)); }), {k480});
    check(veil.cuts == std::vector<int64_t>{20}, std::format("cut dengan selubung putih yang memudar: satu cut ({})", veil.cuts.size()));
    const auto early = run(at(60, 12, [](int i) { return scene(i < 1 ? 1 : 2, i); }), {k480});
    check(early.cuts == std::vector<int64_t>{1}, "cut di frame kedua");
    const auto late = run(at(60, 12, [](int i) { return scene(i < 11 ? 1 : 2, i); }), {k480});
    check(late.cuts == std::vector<int64_t>{11}, "cut di frame terakhir");

    TimelineOptions none{k480};
    none.cut = CutLevel::Off;
    const auto o = run(at(60, 40, [](int i) { return scene(i < 20 ? 1 : 2, i * 3); }), none);
    check(o.cuts.empty() && crosses(o, 20), "penjaga cut mati");

    // Pergantian halus: beda rata-rata 10, di antara ambang Tinggi (8,4) dan Sedang (12).
    auto soft = [](CutLevel level) {
        TimelineOptions x{k480};
        x.cut = level;
        return run(at(60, 40, [](int i) { return flat(i < 20 ? 100 : 110); }), x).cuts.size();
    };
    check(soft(CutLevel::High) == 1 && soft(CutLevel::Medium) == 0 && soft(CutLevel::Low) == 0, "Tinggi lebih peka daripada Sedang");
}

static void edges() {
    const auto one = run(at(60, 1, [](int) { return scene(1, 0); }), {k480});
    check(one.steps.size() == 8 && std::none_of(one.steps.begin(), one.steps.end(), ai), "satu frame: ditampilkan selama jatahnya");
    check(run({}, {k480}).steps.empty(), "tidak ada frame: tidak ada langkah");
    const auto odd = run(at(60, 20, [](int i) { auto s = flat(0, 203, 480); for (auto& p : s.px) p = uint8_t(i * 5); return s; }), {k480});
    check(odd.steps.size() == 160 && ai(odd.steps[1]), "gambar kecil tegak berukuran ganjil");
    const auto black = run(at(60, 30, [](int) { return flat(16); }), {k480});
    check(black.steps.size() == 240 && std::none_of(black.steps.begin(), black.steps.end(), ai), "layar hitam terus: tanpa AI");

    auto bad = [](auto f) { return throws<std::invalid_argument>(f); };
    check(bad([] { Timeline({{0, 1}}); }) && bad([] { Timeline({k480, true, 0}); }) && bad([] { Timeline({k480, true, 6}); }), "pilihan yang salah ditolak");
    check(bad([] { Timeline t({k480}); t.push(0, 0, .1, flat(1)); t.push(1, 0, .1, flat(1)); }), "waktu yang tidak naik ditolak");
    check(bad([] { Timeline t({k480}); t.push(0, 0, .1, flat(1)); t.push(1, .1, .1, flat(1, 240, 135)); }), "ukuran gambar yang berubah ditolak");
    check(bad([] { Timeline t({k480}); t.push(0, 0, .1, {480, 270, {}}); }), "gambar kosong ditolak");
    check(bad([] { Timeline t({k480}); t.finish(); t.push(0, 0, .1, flat(1)); }), "frame setelah selesai ditolak");
}

int main() try {
#ifdef _DEBUG
    for (const int kind : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
    _CrtMemState before, after, diff;
    _CrtMemCheckpoint(&before);
#endif
    regular(); rates(); variable(); duplicates(); gentle(); contrast(); cuts(); edges();
#ifdef _DEBUG
    _CrtMemCheckpoint(&after);
    check(_CrtCheckMemory() && !_CrtMemDifference(&diff, &before, &after), "tidak ada memori yang rusak atau bocor");
#endif
    return verdict();
} catch (const std::exception& e) {
    std::cout << "GAGAL  " << e.what() << std::endl;
    return 1;
}
