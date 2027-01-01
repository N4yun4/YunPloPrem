// Peredam loncatan bentuk, dengan gambar buatan. test_soften.exe laju: hanya ukuran waktunya.
#include "../src/soften.h"
#include "soften_cpu.h"
#include "uji.h"

#include <algorithm>
#include <chrono>
#include <random>

namespace {

using Gap = std::vector<Bytes>;

// Garis-garis halus yang bergeser pelan; kotak di tengah berganti terang dalam satu frame di tengah celah kalau jump.
Gap scene(int w, int h, int n, bool move, bool jump) {
    Gap g;
    for (int i = 0; i < n; ++i) {
        Bytes f(size_t(w) * size_t(h) * 3 / 2, 128);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            double v = 120 + 60 * std::sin((x + (move ? .25 * i : 0)) * .05);
            if (jump && std::abs(x - w / 2) < 40 && std::abs(y - h / 2) < 40) v = i < n / 2 ? 60 : 200;
            f[size_t(y) * size_t(w) + size_t(x)] = uint8_t(v);
        }
        if (jump) for (int y = h / 4 - 10; y < h / 4 + 10; ++y) for (int x = w / 4 * 2 - 20; x < w / 4 * 2 + 20; x += 2) f[size_t(h + y) * size_t(w) + size_t(x)] = i < n / 2 ? 90 : 170;
        g.push_back(std::move(f));
    }
    return g;
}

Gap through(Softener& s, const Gap& in) {
    Gap out;
    GpuBuf b(s.frameBytes());
    for (const auto& f : in) { upload(b, f.data(), f.size()); s.add(b); }
    s.finish([&](const auto& fill) { fill(b); out.push_back(download(b)); return true; });
    return out;
}

Gap onCpu(int w, int h, bool full, const Gap& in) {
    SoftenCpu s(w, h, full);
    Gap out;
    for (const auto& f : in) std::copy(f.begin(), f.end(), s.add());
    s.finish([&](const uint8_t* p) { out.emplace_back(p, p + s.frameBytes()); return true; });
    return out;
}

// Isi acak yang melompat di tempat dan waktu acak.
Gap noisy(int w, int h, int n, unsigned seed) {
    std::mt19937 dice(seed);
    Bytes base(size_t(w) * size_t(h) * 3 / 2);
    for (auto& v : base) v = uint8_t(dice() % 256);
    Gap g;
    for (int i = 0; i < n; ++i) {
        if (i % 7 == 3) for (int k = 0; k < 3; ++k) {
            const int x0 = int(dice() % unsigned(w)), y0 = int(dice() % unsigned(h));
            for (int y = y0; y < std::min(h, y0 + 70); ++y) for (int x = x0; x < std::min(w, x0 + 90); ++x) base[size_t(y) * size_t(w) + size_t(x)] = uint8_t(dice() % 256);
        }
        g.push_back(base);
    }
    return g;
}

void speed() {
    for (const auto& [w, h, n] : {std::tuple{1920, 1080, 80}, {3840, 2160, 80}}) {
        const Gap in = scene(w, h, 4, true, true);
        for (const size_t room : {Softener::kMostBytes, size_t(0)}) {
            Softener s(w, h, false, room);
            GpuBuf a(s.frameBytes()), b(s.frameBytes());
            upload(a, in[0].data(), a.bytes);
            upload(b, in[3].data(), b.bytes);
            double all = 0;
            for (int round = 0; round < 3; ++round) {  // putaran pertama termasuk mengambil memori
                const auto t = std::chrono::steady_clock::now();
                for (int i = 0; i < n; ++i) s.add(i < n / 2 ? a : b);
                s.finish([&](const auto& fill) { fill(b); return true; });
                all = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / n;
                upload(b, in[3].data(), b.bytes);
            }
            std::printf("%dx%d, menunggu di %s: %.2f ms per frame\n", w, h, room ? "kartu grafis" : "RAM", all);
        }
    }
}

int biggest(const Gap& g, size_t at) {
    int most = 0;
    for (size_t i = 1; i < g.size(); ++i) most = std::max(most, std::abs(g[i][at] - g[i - 1][at]));
    return most;
}

}  // namespace

int main(int argc, char**) {
    pickGpu();
    if (argc > 1) { speed(); return 0; }
    for (const auto& [w, h, n, full] : {std::tuple{640, 360, 40, false}, {1000, 562, 83, true}, {362, 642, 17, false}, {1920, 1080, 27, false}}) {
        const Gap in = noisy(w, h, n, unsigned(w + n)), want = onCpu(w, h, full, in);
        Softener gpu(w, h, full), ram(w, h, full, 0), some(w, h, full, size_t(w) * size_t(h) * 3 / 2 * 9);
        check(want != in && through(gpu, in) == want, std::to_string(w) + "x" + std::to_string(h) + ", " + std::to_string(n) + " frame: sama persis dengan hitungan CPU");
        check(through(ram, in) == want && through(some, in) == want && through(ram, in) == want, "    juga kalau frame-nya menunggu di RAM, sebagian atau semua");
    }
    for (const auto& [w, h] : {std::pair{640, 360}, {1000, 562}, {362, 642}}) {
        const std::string size = std::to_string(w) + "x" + std::to_string(h) + ": ";
        Softener s(w, h, false);
        const auto calm = scene(w, h, 40, true, false), still = scene(w, h, 40, false, false), hard = scene(w, h, 40, true, true);
        check(through(s, calm) == calm, size + "gerakan rata tidak disentuh");
        check(through(s, still) == still, size + "gambar diam tidak disentuh");
        const auto out = through(s, hard);
        const size_t middle = size_t(h / 2) * size_t(w) + size_t(w / 2), color = size_t(h + h / 4) * size_t(w) + size_t(w / 4 * 2);
        check(out.size() == hard.size() && out.front() == hard.front() && out.back() == hard.back(), size + "jumlah frame sama, frame pertama dan terakhir utuh");
        check(biggest(out, middle) <= 30 && biggest(hard, middle) == 140, size + "loncatan terang 140 menjadi " + std::to_string(biggest(out, middle)) + " per frame");
        check(biggest(out, color) <= 20 && biggest(hard, color) == 80, size + "loncatan warna 80 menjadi " + std::to_string(biggest(out, color)) + " per frame");
        bool same = true, edge = true;
        for (size_t i = 0; i < out.size(); ++i) for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const size_t k = size_t(y) * size_t(w) + size_t(x);
            if (std::abs(x - w / 2) > 140 || std::abs(y - h / 2) > 140) same &= out[i][k] == hard[i][k];
            else if (std::abs(x - w / 2) > 42 || std::abs(y - h / 2) > 42) edge &= std::abs(out[i][k] - hard[i][k]) <= 3;
        }
        check(same, size + "bagian yang jauh sama persis");
        check(edge, size + "bagian di dekatnya hampir sama");
        check(through(s, hard) == out, size + "celah berikutnya tidak terpengaruh celah sebelumnya");
    }
    Softener s(640, 360, false);
    const auto few = scene(640, 360, 15, true, true);
    check(through(s, few) == few, "celah kurang dari 16 frame tidak disentuh");
    int given = 0;
    GpuBuf b(s.frameBytes());
    for (const auto& f : scene(640, 360, 20, true, true)) { upload(b, f.data(), f.size()); s.add(b); }
    s.finish([&](const auto&) { return ++given < 3; });
    check(given == 3, "berhenti saat diminta");
    check(s.fits(16) && !s.fits(15) && !Softener(3840, 2160, false).fits(160) && Softener(3840, 2160, false).fits(82), "batas jumlah frame dan memori");
    check(throws<std::invalid_argument>([] { Softener(641, 360, false); }), "ukuran ganjil ditolak");
    return verdict();
}
