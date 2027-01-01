// Uji garis waktu dengan gambar buatan. Tanpa GPU; dikompilasi dengan Debug CRT untuk memeriksa memori.
#include "../src/timeline.h"
#include "uji.h"

#include <crtdbg.h>

#include <algorithm>
#include <format>
#include <functional>
#include <set>

static const Rational k480{480, 1};
static TimelineOptions old(Rational target = k480) { TimelineOptions o{target}; o.even = false; return o; }  // perilaku v0.3.0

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
    std::set<int64_t> kept;             // gambar yang masih dipegang, seperti di pipeline
    int64_t oldest = 0;
    auto take = [&](int64_t newest) {
        kept.insert(newest);
        const auto got = t.drain();
        for (const auto& s : got) {
            r.order &= kept.contains(s.a) && kept.contains(s.b) && s.a >= oldest && s.b >= s.a && s.b <= newest && (s.a == s.b || (s.t > 0 && s.t < 1));
            if (!r.steps.empty()) r.order &= s.a >= r.steps.back().a;
            r.steps.push_back(s);
        }
        const auto need = t.needed();
        std::erase_if(kept, [&](int64_t i) { return !std::binary_search(need.begin(), need.end(), i); });
        r.order &= kept.size() == need.size();
        if (!need.empty()) { r.order &= need.front() >= oldest; oldest = need.front(); }
        r.held &= need.size() <= size_t(o.even && o.dedupe ? Timeline::kKept : Timeline::kAhead + 1);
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
static void sane(const Out& r, const std::string& name) { check(r.order && r.held, name + ": urutan benar, gambar yang disimpan terbatas"); }

static void regular() {
    const auto r = run(at(60, 10, [](int i) { return scene(1, i * 3); }), old());
    bool ok = r.steps.size() == 80;
    for (size_t k = 0; ok && k < 80; ++k) {
        const auto& s = r.steps[k];
        if (k % 8 == 0 || k > 72) ok = !ai(s) && s.a == int64_t(k / 8);
        else ok = s.a == int64_t(k / 8) && s.b == s.a + 1 && std::abs(s.t - double(k % 8) / 8) < 1e-5;
    }
    check(ok, std::format("60 -> 480: 80 langkah, tiap ke-8 asli, t naik 0,125 ({} langkah)", r.steps.size()));
    sane(r, "60 -> 480");

    const Rational ntsc = outputFps({60000, 1001}, 480);
    const auto n = run(at(60000 / 1001., 600, [](int i) { return scene(1, i * 3); }), old(ntsc));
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
    const auto r = run(v, old({1000, 1}));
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
        const auto s = run(images(pos), old());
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
    const auto r = run(dot, old());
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
    const auto hard = run(at(60, 40, [](int i) { return scene(i < 20 ? 1 : 2, i * 3); }), old());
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

// Langkah yang mengulang gambar sebelumnya persis, dari langkah `from` sampai sebelum `to`.
static int64_t dead(const Out& r, size_t from = 0, size_t to = SIZE_MAX) {
    int64_t n = 0;
    for (size_t k = std::max<size_t>(from, 1); k < std::min(to, r.steps.size()); ++k) n += !ai(r.steps[k]) && !ai(r.steps[k - 1]) && r.steps[k].a == r.steps[k - 1].a;
    return n;
}

static void even() {
    // pos[i] = gambar keberapa yang tampil di frame sumber i; cut sebelum gambar ke-`cut`.
    auto clip = [](const std::vector<int>& pos, int cut = INT_MAX) { return at(60, int(pos.size()), [&, cut](int i) { const int p = pos[size_t(i)]; return scene(p < cut ? 1 : 2, p * 5); }); };
    auto rhythm = [](const std::vector<int>& gaps, int frames) { std::vector<int> v; for (int k = 0; int(v.size()) < frames; ++k) v.insert(v.end(), size_t(gaps[size_t(k) % gaps.size()]), k); return v; };
    auto sampled = [](double fps, int frames) { std::vector<int> v; for (int i = 0; i < frames; ++i) v.push_back(int(i * fps / 60 + 1e-6)); return v; };
    struct Case { const char* name; std::vector<int> pos; double spread; };
    for (const auto& c : {Case{"game 45 fps", sampled(45, 360), .06}, Case{"game 47 fps", sampled(47, 360), .06}, Case{"game 53 fps", sampled(53, 360), .06},
                          Case{"film 24 fps", sampled(24, 360), .04}, Case{"anime 2 frame film", rhythm({5}, 360), .01}, Case{"anime 3 frame film", rhythm({7, 8}, 360), .04},
                          Case{"anime 4 frame film", rhythm({10}, 360), .01}, Case{"denia-cutscene", rhythm({4, 3, 5, 4, 3, 4, 3, 4}, 360), .07}}) {
        const auto r = run(clip(c.pos), {k480}), v = run(clip(c.pos), old());
        sane(r, c.name);
        sane(v, std::string(c.name) + ", mati");
        const auto p = path(r, c.pos);
        double sum = 0, squares = 0;
        const size_t a = 400, b = 2400;     // tepinya meregang, jadi tidak dihitung
        for (size_t k = a; k < b; ++k) { const double s = p[k] - p[k - 1]; sum += s; squares += s * s; }
        const double mean = sum / double(b - a), spread = std::sqrt(std::max(0., squares / double(b - a) - mean * mean)) / mean;
        check(r.steps.size() == 2880 && v.steps.size() == 2880 && !dead(r) && spread <= c.spread,
              std::format("{}: {} frame mati (dulu {}), sebaran kecepatan {:.3f}", c.name, dead(r), dead(v), spread));
    }

    // Jeda sendirian di tengah gerakan: tersendat, diisi. Jeda panjang: memang diam.
    for (const int n : {5, 8, 10, 11, 30, 200}) {
        std::vector<int> pos;
        for (int i = 0; i < 30; ++i) pos.insert(pos.end(), i == 15 ? size_t(n) : 1, i);
        const auto r = run(clip(pos), {k480});
        sane(r, std::format("jeda {} frame", n));
        check(n <= 10 ? !dead(r) : std::abs(dead(r) - (n * 8 - 1)) <= 8, std::format("jeda {} frame: {} frame mati", n, dead(r)));
    }

    for (const auto& gaps : {std::vector<int>{1}, std::vector<int>{1, 1, 2}, std::vector<int>{5}, std::vector<int>{7, 8}}) {
        const auto pos = rhythm(gaps, 240);
        const int cut = pos[120] + (pos[120] == pos[119]);
        const auto at0 = std::find(pos.begin(), pos.end(), cut) - pos.begin();
        const auto r = run(clip(pos, cut), {k480});
        const std::string name = std::format("cut di irama {}", gaps.back());
        sane(r, name);
        const size_t k = size_t(at0) * 8;
        check(r.cuts == std::vector<int64_t>{at0} && !crosses(r, at0) && !ai(r.steps[k]) && r.steps[k].a == at0 && r.steps[k - 1].a < at0, name + ": cut tepat di tempatnya");
        check(!dead(r) && !ai(r.steps[k - 1]) && !ai(r.steps.back()), std::format("{}: {} frame mati, gambar terakhir tepat sebelum cut dan di akhir klip", name, dead(r)));
        const auto p = path(r, pos);
        double slow = 9, fast = 0;
        const double normal = double(pos[100] - pos[20]) / 640;
        for (size_t i = 100; i < k; ++i) { slow = std::min(slow, (p[i] - p[i - 1]) / normal); fast = std::max(fast, (p[i] - p[i - 1]) / normal); }
        check(slow > .7 && fast < 1.25, std::format("{}: kecepatan {:.2f} sampai {:.2f} kali", name, slow, fast));
    }

    // Anime: kamera bergeser tiap frame, tokohnya digambar tiap 2 sampai 4 frame. Atau gambar yang ditahan berisi derau kompresi.
    struct Held { const char* name; double fps; int cels; bool pan; std::vector<int> film; int wide = 200; };  // film[i]: frame film di frame sumber i
    for (const auto& c : {Held{"kamera bergeser, tokoh tiap 2", 24, 2, true, sampled(60, 200)}, Held{"kamera bergeser, tokoh tiap 3", 24, 3, true, sampled(60, 200)},
                          Held{"kamera bergeser, tokoh tiap 4", 24, 4, true, sampled(60, 200)}, Held{"kamera bergeser, film di 30 fps", 30, 2, true, sampled(48, 200)},
                          Held{"kamera bergeser, film di 60 fps", 60, 2, true, sampled(24, 400)}, Held{"kamera bergeser, tokohnya kecil", 24, 2, true, sampled(60, 200), 60}, Held{"ditahan 4 frame, berderau", 60, 4, false, sampled(60, 400)},
                          Held{"ditahan 8 frame, berderau", 60, 8, false, sampled(60, 400)}}) {
        std::vector<int> pos;
        for (const int f : c.film) pos.push_back(f / c.cels);
        const auto r = run(at(c.fps, int(pos.size()), [&](int i) {
            const int film = c.film[size_t(i)];
            SmallLuma s = scene(1, c.pan ? film : 0);
            const SmallLuma who = scene(3, pos[size_t(i)] * 20);
            for (int y = 0; y < 270; ++y) std::copy_n(who.px.begin() + y * 480 + 140, c.wide, s.px.begin() + y * 480 + 140);
            if (!c.pan) for (size_t k = 0; k < s.px.size() / 10; ++k) s.px[k] = uint8_t(s.px[k] + (uint32_t(k * 31 + size_t(i) * 7919) * 2654435761u >> 29) % 6);
            return s;
        }), {k480});
        sane(r, c.name);
        const auto p = path(r, pos);
        int held = 0;
        for (size_t k = 1; k < p.size(); ++k) if (p[k] - p[k - 1] < 1e-6 && !held++) std::cout << "       diam pertama di " << k << ", langkah " << r.steps[k].a << " ke " << r.steps[k].b << "\n";
        check(!held && r.cuts.empty(), std::format("{}: tokohnya diam di {} dari {} frame", c.name, held, p.size()));
    }

    // Satu gambar di antara dua lompatan: efek cepat disambung, kilatan putih tetap sendiri.
    for (const int jump : {35, 90}) {
        const auto r = run(at(60, 40, [&](int i) { return scene(1, i * 2, i == 20 ? jump : 0); }), {k480});
        sane(r, "gambar sendirian");
        check(jump < 45 ? !dead(r) && r.cuts.size() == 1 : dead(r) == 7 && r.cuts == std::vector<int64_t>{20, 21}, std::format("gambar sendirian, beda {}: {} frame mati, {} cut", jump, dead(r), r.cuts.size()));
    }

    {   // Gambar diam yang lama di antara dua cut adalah slide, bukan efek.
        const auto r = run(at(60, 80, [&](int i) { return scene(1, i < 20 ? i : i < 45 ? 20 : i - 24, i >= 20 && i < 45 ? 35 : 0); }), {k480});
        check(r.cuts == std::vector<int64_t>{20, 45}, std::format("slide diam di antara dua cut: {} cut", r.cuts.size()));
    }

    // Klip tanpa kembaran: di luar lima frame sebelum cut dan akhir, sama persis dengan tanpa perataan.
    const auto plain = at(60, 60, [](int i) { return scene(i < 30 ? 1 : 2, i * 3); });
    const auto r = run(plain, {k480}), v = run(plain, old());
    bool same = r.steps.size() == v.steps.size() && r.cuts == v.cuts;
    for (size_t k = 0; same && k < 480; ++k) if (k / 8 % 30 < 25) same = r.steps[k].a == v.steps[k].a && r.steps[k].b == v.steps[k].b && r.steps[k].t == v.steps[k].t;
    check(same, "klip tanpa kembaran: hanya menjelang cut yang berubah");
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
    regular(); rates(); variable(); duplicates(); even(); gentle(); contrast(); cuts(); edges();
#ifdef _DEBUG
    _CrtMemCheckpoint(&after);
    check(_CrtCheckMemory() && !_CrtMemDifference(&diff, &before, &after), "tidak ada memori yang rusak atau bocor");
#endif
    return verdict();
} catch (const std::exception& e) {
    std::cout << "GAGAL  " << e.what() << std::endl;
    return 1;
}
