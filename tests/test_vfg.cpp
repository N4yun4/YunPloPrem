// Uji mesin NVIDIA VFG dan pemilihan mesin. Jalankan dari folder proyek setelah tests/buat_acuan_vfg.py.
// test_vfg.exe [mutu|ukuran|cadangan|memori]; tanpa argumen menjalankan semuanya. test_vfg.exe laju: hanya ukuran waktunya.
#include "uji.h"
#include "../src/engine.h"
#include "../src/vfg_engine.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <thread>

namespace fs = std::filesystem;
static const EnginePaths paths;
constexpr size_t kHd = 1920 * 1080 * 3 / 2;

static GpuFrame frameOf(const uint8_t* p, size_t n) {
    GpuFrame f{GpuBuf(n), 0, 0, 0};
    upload(f.nv12, p, n);
    return f;
}
static GpuFrame frameOf(const Bytes& b) { return frameOf(b.data(), b.size()); }
static Bytes to10(const Bytes& in) {  // P010 dengan isi yang sama
    Bytes b(in.size() * 2, 0);
    for (size_t i = 0; i < in.size(); ++i) b[i * 2 + 1] = in[i];
    return b;
}
static Bytes flat(int y, size_t n = kHd) {
    Bytes b(n, 128);
    std::fill_n(b.begin(), n * 2 / 3, uint8_t(y));
    return b;
}
static std::unique_ptr<VfgEngine> open(EngineOptions o = {.width = 1920, .height = 1080}, VfgMode mode = VfgMode::High) {
    return VfgEngine::create(paths.vfg, paths.cache, o, mode);
}

// Terendah dari tiga waktu, terhadap VFG yang dijalankan lewat Python.
static void accuracy(const char* reference, const char* pair, int bits, VfgMode mode) {
    const auto e = open({.width = 1920, .height = 1080, .bits = bits}, mode);
    const Bytes raw = readFile(std::string("data/ref/") + pair + "_in.nv12");
    std::shared_ptr<Features> f[2];
    for (int i = 0; i < 2; ++i) {
        const Bytes one(raw.begin() + kHd * i, raw.begin() + kHd * (i + 1));
        f[i] = e->encode(frameOf(bits == 10 ? to10(one) : one));
    }
    GpuBuf out(e->nv12Bytes());
    Db low{999, 999};
    for (const char* t : {"0.125", "0.5", "0.875"}) {
        e->interpolate(*f[0], *f[1], std::stof(t), out);
        const Db d = psnrNv12(download(out), readFile(std::format("data/ref/{}_{}_{}.nv12", reference, pair, t)));
        low = {std::min(low.luma, d.luma), std::min(low.chroma, d.chroma)};
    }
    check(low.luma >= 50 && low.chroma >= 50, std::format("{} {} cocok dengan Python: luma {:.1f} dB, warna {:.1f} dB", reference, pair, low.luma, low.chroma));
}

static void quality() {
    for (const char* pair : {"hsin", "jing", "amv"}) accuracy("vfg-high", pair, 8, VfgMode::High);
    accuracy("vfg-high-10", "hsin", 10, VfgMode::High);
    accuracy("vfg-medium", "hsin", 8, VfgMode::Medium);

    const auto e = open();
    GpuBuf out(e->nv12Bytes()), tiny(100);
    const GpuFrame bad = frameOf(flat(128).data(), 100);
    const auto a = e->encode(frameOf(flat(128)));
    check(e->nv12Bytes() == kHd, "ukuran frame hasil benar");
    check(throws<std::invalid_argument>([&] { e->encode(bad); }), "ukuran masukan salah ditolak");
    check(throws<std::invalid_argument>([&] { e->small(bad); }), "ukuran masukan salah ditolak untuk gambar kecil");
    check(throws<std::invalid_argument>([&] { e->interpolate(*a, *a, .5f, tiny); }), "ukuran keluaran salah ditolak");
    for (const float t : {0.f, 1.f, 1.5f, -.1f, std::nanf("")})
        check(throws<std::invalid_argument>([&] { e->interpolate(*a, *a, t, out); }), std::format("t = {} ditolak", t));
    struct Other final : Features {} other;
    check(throws<std::invalid_argument>([&] { e->interpolate(*a, other, .5f, out); }), "frame dari mesin lain ditolak");

    // Alamat memori dipakai ulang di antara pasangan: isinya harus selalu yang baru.
    for (int i = 0; i < 3; ++i) {
        const Bytes f = flat(40 + 80 * i);
        const auto p = e->encode(frameOf(f)), q = e->encode(frameOf(f));
        e->interpolate(*p, *q, .5f, out);
        check(std::abs(download(out)[540 * 1920 + 960] - f[0]) <= 2, std::format("pasangan ke-{} memakai gambarnya sendiri", i + 1));
    }

    // Penjaga cut bawaan harus mati: garis waktu kita yang memutuskan. Kalau menyala, hasilnya sama persis dengan frame kedua.
    const auto dark = e->encode(frameOf(flat(30))), light = e->encode(frameOf(flat(220)));
    e->interpolate(*dark, *light, .5f, out);
    const int middle = download(out)[540 * 1920 + 960];
    check(middle > 40 && middle < 210, std::format("penjaga cut bawaan mati: tengah 30 dan 220 = {}", middle));

    // Hasil tidak bergantung pada apa yang dikerjakan sebelumnya.
    const Bytes raw = readFile("data/ref/hsin_in.nv12");
    const auto h0 = e->encode(frameOf(raw.data(), kHd)), h1 = e->encode(frameOf(raw.data() + kHd, kHd));
    e->interpolate(*h0, *h1, .25f, out);
    const Bytes first = download(out);
    e->interpolate(*dark, *h1, .75f, out);
    e->interpolate(*h0, *h1, .25f, out);
    const Db again = psnrNv12(first, download(out));
    check(again.luma >= 60, std::format("urutan pengerjaan tidak mengubah hasil: {:.1f} dB", again.luma));

    e->original(frameOf(raw.data(), kHd), out);
    check(download(out) == Bytes(raw.begin(), raw.begin() + kHd), "frame asli 8 bit tidak berubah sedikit pun");
    check(e->small(frameOf(flat(235))).px[1000] == 255, "gambar kecil: putih = 255");
}

// Potongan klip asli yang direntang ke ukuran apa pun. Pola buatan yang berulang tidak dipakai: geserannya bisa ditafsirkan ganda.
struct Scene {
    int w, h;
    Bytes src = readFile("data/ref/hsin_in.nv12");
    double at(double x, double y) const {
        const double zoom = std::max(w / 1920., h / 1080.);
        x = std::clamp(960 + (x - w / 2.) / zoom, 0., 1918.);
        y = std::clamp(540 + (y - h / 2.) / zoom, 0., 1078.);
        const int i = int(x), j = int(y);
        const double u = x - i, v = y - j;
        const uint8_t* p = src.data() + size_t(j) * 1920 + i;
        return (p[0] * (1 - u) + p[1] * u) * (1 - v) + (p[1920] * (1 - u) + p[1921] * u) * v;
    }
    Bytes picture(double shift) const {
        Bytes b(size_t(w) * h * 3 / 2, 128);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) b[size_t(y) * w + x] = uint8_t(std::lround(at(x - shift, y)));
        return b;
    }
    // Geseran yang paling cocok dengan bagian tengah gambar, dalam piksel.
    double shiftOf(const Bytes& b) const {
        double best = 1e18, found = -1;
        for (double s = -2; s <= 18; s += .25) {
            double sum = 0;
            for (int y = h / 4; y < h * 3 / 4; y += 7) for (int x = w / 4; x < w * 3 / 4; x += 5) sum += std::abs(b[size_t(y) * w + x] - at(x - s, y));
            if (sum < best) { best = sum; found = s; }
        }
        return found;
    }
};

static void sizes() {
    for (const auto& [w, h, bits] : {std::tuple{1920, 1080, 8}, {1280, 720, 8}, {1080, 1920, 8}, {3840, 2160, 8}, {1920, 804, 8}, {640, 480, 8}, {1918, 1078, 8}, {1080, 1920, 10}, {3840, 2160, 10}}) {
        const auto e = open({.width = w, .height = h, .bits = bits});
        const Scene scene{w, h};
        const Bytes from = scene.picture(0), to = scene.picture(16);
        const auto a = e->encode(frameOf(bits == 10 ? to10(from) : from)), b = e->encode(frameOf(bits == 10 ? to10(to) : to));
        GpuBuf out(e->nv12Bytes());
        double worst = 0, low = 999;
        for (int i = 1; i < 8; ++i) {
            e->interpolate(*a, *b, i / 8.f, out);
            const Bytes got = download(out), want = scene.picture(2 * i);
            worst = std::max(worst, std::abs(scene.shiftOf(got) - 2 * i));
            low = std::min(low, psnrNv12(got, want).luma);
        }
        check(worst <= .5, std::format("{}x{} {} bit: geser 16 piksel, posisi meleset paling jauh {} piksel, mutu terendah {:.1f} dB", w, h, bits, worst, low));
    }
}

static void fallback() {
    const EngineOptions hd{.width = 1920, .height = 1080};
    const fs::path broken = "build/vfg-rusak";
    fs::remove_all(broken);
    fs::create_directories(broken);
    for (const auto& f : fs::directory_iterator(paths.vfg)) std::ofstream(broken / f.path().filename()) << "bukan DLL";
    for (const fs::path& dir : {fs::path("tidak-ada"), broken}) {
        const auto c = createEngine({.vfg = dir}, hd);
        std::cout << "       alasan: " << c.whyNotVfg << std::endl;
        check(c.kind == EngineKind::Rife && !c.whyNotVfg.empty() && c.name.starts_with("RIFE"), "DLL di " + dir.string() + " tidak bisa dipakai: pindah ke RIFE dengan alasan");
        GpuBuf out(c.engine->nv12Bytes());
        const auto a = c.engine->encode(frameOf(flat(90)));
        c.engine->interpolate(*a, *a, .5f, out);
        check(std::abs(download(out)[540 * 1920 + 960] - 90) <= 2, "RIFE cadangan bekerja");
    }
    fs::remove_all(broken);
    check(throws<std::runtime_error>([&] { createEngine({.vfg = "tidak-ada", .rife = "tidak-ada"}, hd); }), "keduanya tidak ada: ditolak");
    check(throws<std::invalid_argument>([&] { createEngine(paths, {.width = 1921, .height = 1080}); }), "ukuran ganjil ditolak, bukan pindah mesin");
    const auto rife = createEngine(paths, hd, EngineKind::Rife);
    check(rife.kind == EngineKind::Rife && rife.whyNotVfg.empty(), "RIFE bisa diminta langsung");
    const auto high = createEngine(paths, hd), medium = createEngine(paths, hd, EngineKind::VfgMedium);
    check(high.kind == EngineKind::VfgHigh && high.whyNotVfg.empty(), "bawaannya " + high.name + high.whyNotVfg);
    check(medium.kind == EngineKind::VfgMedium && medium.whyNotVfg.empty(), medium.name + " bisa dipilih" + medium.whyNotVfg);
    const auto f = high.engine->encode(frameOf(flat(90)));
    GpuBuf out(kHd);
    check(throws<std::invalid_argument>([&] { rife.engine->interpolate(*f, *f, .5f, out); }), "frame VFG ditolak RIFE");
}

// Pembaca dan penyimpan memakai GPU selagi mesin bekerja, juga saat frame pertama dibuat.
static void crowded() {
    const Bytes raw = readFile("data/ref/hsin_in.nv12");
    for (const auto kind : {EngineKind::VfgHigh, EngineKind::VfgMedium}) {
        int failed = 0;
        std::string why;
        for (int i = 0; i < 5; ++i) {
            const auto c = createEngine(paths, {.width = 1920, .height = 1080}, kind);
            const std::jthread noise([](std::stop_token stop) {
                pickGpu();
                GpuBuf x(3 << 20), y(3 << 20);
                while (!stop.stop_requested()) cudaMemcpy(x.p, y.p, x.bytes, cudaMemcpyDeviceToDevice);
            });
            try {
                const auto a = c.engine->encode(frameOf(raw.data(), kHd)), b = c.engine->encode(frameOf(raw.data() + kHd, kHd));
                GpuBuf out(kHd);
                for (int k = 0; k < 5; ++k) c.engine->interpolate(*a, *b, .5f, out);
            } catch (const std::exception& x) { ++failed; why = x.what(); }
        }
        check(!failed, std::format("{} bekerja selagi thread lain memakai GPU: {} dari 5 gagal {}", kind == EngineKind::VfgHigh ? "High" : "Medium", failed, why.substr(0, 160)));
    }
}

static size_t usedMiB() {
    size_t available, total;
    cuda(cudaMemGetInfo(&available, &total), "membaca VRAM");
    return (total - available) >> 20;
}

static void memory() {
    pickGpu();
    const size_t before = usedMiB();
    size_t start = 0;
    {
        const auto e = open();
        const Bytes raw = readFile("data/ref/hsin_in.nv12");
        GpuBuf out(kHd);
        auto last = e->encode(frameOf(raw.data(), kHd));
        for (int i = 0; i < 1000; ++i) {
            if (i == 50) start = usedMiB();
            if (i % 7 == 0) last = e->encode(frameOf(raw.data() + kHd * (i / 7 % 2), kHd));
            e->interpolate(*last, *last, (i % 7 + 1) / 8.f, out);
        }
        const size_t end = usedMiB();
        check(end <= start + 16, std::format("1.000 frame: VRAM {} -> {} MiB", start, end));
        std::cout << std::format("       mesin High 1080p memakai {} MiB", end - before) << std::endl;
    }
    for (int i = 0; i < 3; ++i) open({.width = 640, .height = 480});
    const size_t left = usedMiB();
    for (int i = 0; i < 5; ++i) open({.width = 640, .height = 480});
    check(usedMiB() <= left + 16, std::format("buka-tutup lima kali: VRAM {} -> {} MiB", left, usedMiB()));
}

// Waktu mesin utuh, termasuk ubah warna. Harus berjalan sendiri.
static void speed() {
    const Bytes raw = readFile("data/ref/hsin_in.nv12");
    const GpuFrame a = frameOf(raw.data(), kHd), b = frameOf(raw.data() + kHd, kHd);
    GpuBuf out(kHd);
    for (const auto kind : {EngineKind::VfgHigh, EngineKind::VfgMedium, EngineKind::Rife}) {
        const auto begin = std::chrono::steady_clock::now();
        const auto c = createEngine(paths, {.width = 1920, .height = 1080}, kind);
        const double load = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        auto time = [](int n, auto f) {
            for (int i = 0; i < n / 4; ++i) f(i);
            const auto s = std::chrono::steady_clock::now();
            for (int i = 0; i < n; ++i) f(i);
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s).count() / n;
        };
        const auto fa = c.engine->encode(a), fb = c.engine->encode(b);
        const double one = time(200, [&](int i) { c.engine->interpolate(*fa, *fb, (i % 7 + 1) / 8.f, out); });
        const double enc = time(60, [&](int) { c.engine->encode(b); });
        std::cout << std::format("       {}: buka {:.2f} dtk, siapkan {:.2f} ms, buat {:.2f} ms, 8x {:.1f} frame hasil/dtk\n", c.name, load, enc, one, 8000 / (enc + 7 * one));
    }
}

int main(int argc, char** argv) try {
    const std::string part = argc > 1 ? argv[1] : "";
    if (part == "laju") { speed(); return 0; }
    if (part.empty() || part == "cadangan") fallback();  // paling awal: DLL yang benar belum dimuat
    if (part.empty() || part == "mutu") quality();
    if (part.empty() || part == "ukuran") sizes();
    if (part.empty() || part == "ramai") crowded();
    if (part.empty() || part == "memori") memory();
    return verdict();
} catch (const std::exception& e) {
    std::cout << "GAGAL  pengecualian: " << e.what() << std::endl;
    return 1;
}
