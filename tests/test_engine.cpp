// Uji mesin RIFE. Jalankan dari folder proyek setelah tests/buat_acuan_nv12.py.
// test_engine.exe [mutu|simpanan]; tanpa argumen menjalankan keduanya. Kedua bagian boleh berjalan bersamaan.
// test_engine.exe laju: hanya ukuran waktunya.
#include "uji.h"
#include "../src/rife_engine.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>

namespace fs = std::filesystem;
static const fs::path models = "models/onnx-campur-garis";
constexpr size_t kNv12 = 1920 * 1080 * 3 / 2;

static GpuFrame frameOf(const uint8_t* p, size_t n) {
    GpuFrame f{GpuBuf(n), 0, 0, 0};
    upload(f.nv12, p, n);
    return f;
}
static Bytes flat(int y, int c, size_t n = kNv12) {
    Bytes b(n, uint8_t(c));
    std::fill_n(b.begin(), n * 2 / 3, uint8_t(y));
    return b;
}
static Bytes to10(const uint8_t* p, size_t n) {  // P010 dengan isi yang sama
    Bytes b(n * 2, 0);
    for (size_t i = 0; i < n; ++i) b[i * 2 + 1] = p[i];
    return b;
}

// Terendah dari tiga waktu, terhadap RIFE asli di PyTorch.
static Db accuracy(RifeEngine& e, const std::string& pair, int bits = 8) {
    const Bytes raw = readFile("data/ref/" + pair + "_in.nv12");
    std::shared_ptr<Features> f[2];
    for (int i = 0; i < 2; ++i) {
        const uint8_t* p = raw.data() + kNv12 * i;
        const Bytes wide = bits == 10 ? to10(p, kNv12) : Bytes(p, p + kNv12);
        f[i] = e.encode(frameOf(wide.data(), wide.size()));
    }
    GpuBuf out(e.nv12Bytes());
    Db low{999, 999};
    for (const char* t : {"0.125", "0.5", "0.875"}) {
        e.interpolate(*f[0], *f[1], std::stof(t), out);
        const Db d = psnrNv12(download(out), readFile("data/ref/4.22.lite_" + pair + "_" + t + ".nv12"));
        low = {std::min(low.luma, d.luma), std::min(low.chroma, d.chroma)};
    }
    return low;
}

static void checkAccuracy(RifeEngine& e, const std::string& pair, const std::string& what, int bits = 8) {
    const Db d = accuracy(e, pair, bits);
    check(d.luma >= 45 && d.chroma >= 45, what + ": luma " + std::to_string(d.luma) + " dB, warna " + std::to_string(d.chroma) + " dB");
}

// Waktu mesin utuh, termasuk ubah warna. Harus berjalan sendiri.
static void speed() {
    const auto e = RifeEngine::create(models, "models/cache/cpp", {.width = 1920, .height = 1080});
    const Bytes raw = readFile("data/ref/hsin_in.nv12");
    const GpuFrame a = frameOf(raw.data(), kNv12), b = frameOf(raw.data() + kNv12, kNv12);
    GpuBuf out(kNv12);
    auto time = [](const char* name, int n, auto f) {
        for (int i = 0; i < n / 4; ++i) f();
        const auto s = std::chrono::steady_clock::now();
        for (int i = 0; i < n; ++i) f();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s).count() / n;
        std::printf("       %-12s %.2f ms\n", name, ms);
        return ms;
    };
    const auto fa = e->encode(a), fb = e->encode(b);
    const double flow = time("interpolate", 200, [&] { e->interpolate(*fa, *fb, .5f, out); });
    const double enc = time("encode", 100, [&] { e->encode(b); });
    time("small", 100, [&] { e->small(b); });
    time("original", 100, [&] { e->original(b, out); });
    std::printf("       8x: %.1f frame hasil/dtk tanpa baca dan simpan\n", 8000 / (enc + 7 * flow));
}

int main(int argc, char** argv) try {
    const std::string part = argc > 1 ? argv[1] : "";
    if (part == "laju") { speed(); return 0; }
    const fs::path cache = "models/cache/uji-cpp" + part;
    fs::remove_all(cache);
    auto open = [&](EngineOptions o = {.width = 1920, .height = 1080}) {
        const auto s = std::chrono::steady_clock::now();
        auto e = RifeEngine::create(models, cache, o);
        return std::pair{std::move(e), std::chrono::duration<double>(std::chrono::steady_clock::now() - s).count()};
    };

    if (part != "simpanan") {
        {
            const auto e = open().first;
            for (const char* pair : {"hsin", "jing"}) checkAccuracy(*e, pair, std::string(pair) + " cocok dengan PyTorch");

            GpuBuf out(e->nv12Bytes()), tiny(100);
            check(e->nv12Bytes() == kNv12, "ukuran frame hasil benar");
            const Bytes gray = flat(128, 128);
            const GpuFrame good = frameOf(gray.data(), gray.size()), bad = frameOf(gray.data(), 100);
            const auto a = e->encode(good);
            check(throws<std::invalid_argument>([&] { e->encode(bad); }), "ukuran masukan salah ditolak");
            check(throws<std::invalid_argument>([&] { e->small(bad); }), "ukuran masukan salah ditolak untuk gambar kecil");
            check(throws<std::invalid_argument>([&] { e->interpolate(*a, *a, .5f, tiny); }), "ukuran keluaran salah ditolak");
            for (const float t : {0.f, 1.f, 1.5f, -.1f, std::nanf("")})
                check(throws<std::invalid_argument>([&] { e->interpolate(*a, *a, t, out); }), "t = " + std::to_string(t) + " ditolak");

            // Pasangan baru setelah pasangan lama dilepas tidak boleh memakai ciri lama.
            for (int i = 0; i < 3; ++i) {
                const Bytes f = flat(40 + 80 * i, 128);
                const auto p = e->encode(frameOf(f.data(), f.size())), q = e->encode(frameOf(f.data(), f.size()));
                e->interpolate(*p, *q, .5f, out);
                check(std::abs(download(out)[540 * 1920 + 960] - f[0]) <= 2, "pasangan ke-" + std::to_string(i + 1) + " memakai gambarnya sendiri");
            }

            const Bytes raw = readFile("data/ref/hsin_in.nv12");
            const GpuFrame f = frameOf(raw.data(), kNv12);
            e->original(f, out);
            check(download(out) == Bytes(raw.begin(), raw.begin() + kNv12), "frame asli 8 bit tidak berubah sedikit pun");
            const SmallLuma s = e->small(f), white = e->small(frameOf(flat(235, 128).data(), kNv12));
            check(s.w == 480 && s.h == 270 && s.px.size() == 480 * 270 && white.px[1000] == 255, "gambar kecil 480x270, putih = 255");
        }
        checkAccuracy(*open({.width = 1920, .height = 1080, .bits = 10}).first, "hsin", "10 bit cocok dengan PyTorch", 10);
        check(throws<std::runtime_error>([&] { open({.width = 2560, .height = 1440}); }), "ukuran yang belum didukung ditolak");
        check(throws<std::runtime_error>([&] { RifeEngine::create("tidak-ada", cache, {.width = 1920, .height = 1080}); }), "model yang tidak ada ditolak");
    }

    if (part != "mutu") {
        // Kecepatan membuka: bangun dari nol dibanding dari simpanan.
        fs::remove_all(cache);
        const double cold = open().second, warm = open().second;
        check(warm < cold / 2, "membuka dari simpanan lebih cepat: " + std::to_string(cold) + " -> " + std::to_string(warm) + " dtk");

        // Rusak seluruhnya, lalu rusak satu byte di tengah: keduanya harus dibangun ulang dan tetap benar.
        for (const bool whole : {true, false}) {
            std::vector<std::pair<fs::path, uintmax_t>> files;
            for (const auto& f : fs::directory_iterator(cache)) files.emplace_back(f.path(), f.file_size());
            std::mt19937 rng(7);
            for (const auto& [p, size] : files) {
                std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
                if (whole) { for (uintmax_t i = 0; i < size; i += 4) { const auto r = rng(); f.write(reinterpret_cast<const char*>(&r), 4); } }
                else { f.seekg(size / 2); const char c = char(f.get() ^ 0xFF); f.seekp(size / 2); f.put(c); }
            }
            const std::string kind = whole ? "acak" : "satu byte rusak";
            check(!files.empty(), "ada simpanan untuk dirusak (" + kind + ")");
            checkAccuracy(*open().first, "hsin", "simpanan " + kind + ", hasil tetap benar");
            check(open().second < cold / 2, "simpanan " + kind + ": sudah ditulis ulang");
        }
    }
    fs::remove_all(cache);
    return verdict();
} catch (const std::exception& e) {
    std::cout << "GAGAL  pengecualian: " << e.what() << std::endl;
    return 1;
}
