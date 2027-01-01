// Uji mesin RIFE. Jalankan dari folder proyek setelah tests/buat_acuan_nv12.py.
// test_engine.exe [mutu|simpanan|ukuran|tepi|ramai]; tanpa argumen menjalankan semuanya. Bagian-bagiannya boleh berjalan bersamaan.
// Bagian ukuran memerlukan tests/buat_acuan_ukuran.py.
// test_engine.exe laju: hanya ukuran waktunya.
#include "uji.h"
#include "../src/rife_engine.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <random>
#include <thread>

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
static void speed(int w, int h, bool half) {
    size_t before, after, all;
    cuda(cudaMemGetInfo(&before, &all), "membaca VRAM");
    const auto e = RifeEngine::create(models, "models/cache/cpp", {.width = w, .height = h, .halfFlow = half});
    const Bytes raw = readFile(std::format("data/ref/ukuran_{}x{}_in.nv12", w, h));
    const size_t one = raw.size() / 2;
    std::printf("%dx%d%s\n", w, h, half ? " setengah" : "");
    const GpuFrame a = frameOf(raw.data(), one), b = frameOf(raw.data() + one, one);
    GpuBuf out(one);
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
    cuda(cudaMemGetInfo(&after, &all), "membaca VRAM");
    std::printf("       VRAM %zu MiB\n", (before - after) >> 20);
}

// Di dalam program, thread lain mengambil dan melepas memori GPU selagi mesin bekerja, juga saat frame pertama dibuat.
template <class Open>
static void crowded(Open open) {
    const Bytes gray = flat(90, 128);
    int failed = 0;
    std::string why;
    for (int i = 0; i < 8; ++i) {
        const auto e = open({.width = 1920, .height = 1080}).first;
        const GpuFrame f = frameOf(gray.data(), gray.size());
        GpuBuf out(kNv12);
        const std::jthread noise([](std::stop_token stop) {
            pickGpu();
            GpuBuf x(3 << 20), y(3 << 20);
            while (!stop.stop_requested()) cudaMemcpy(x.p, y.p, x.bytes, cudaMemcpyDeviceToDevice);  // cara ini merusak perekaman CUDA graph
        });
        try {
            const auto a = e->encode(f), b = e->encode(f);
            for (int k = 0; k < 5; ++k) e->interpolate(*a, *b, .5f, out);
        } catch (const std::exception& x) { ++failed; why = x.what(); }
    }
    check(!failed, "mesin bekerja selagi thread lain memakai GPU: " + std::to_string(failed) + " dari 8 gagal " + why.substr(0, 160));
}

// Piksel di 12 baris dan kolom paling pinggir yang lebih gelap daripada semua piksel sekitarnya di kedua frame sumber.
static int darkEdge(const Bytes& a, const Bytes& b, const Bytes& out, int w, int h) {
    int bad = 0;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        if (y >= 12 && y < h - 12 && x >= 12 && x < w - 12) continue;
        auto dark = [&](int step) {
            int low = 255;
            for (int v = std::max(0, y - 40); v < std::min(h, y + 41); v += step) for (int u = std::max(0, x - 40); u < std::min(w, x + 41); u += step)
                low = std::min<int>({low, a[size_t(v) * w + u], b[size_t(v) * w + u]});
            return out[size_t(y) * w + x] < low - 12;
        };
        bad += dark(4) && dark(1);  // yang jarang dulu supaya cepat, lalu semua piksel
    }
    return bad;
}

// Gambar terang yang bergeser keluar layar di ukuran yang ditambal: tambalannya tidak boleh ikut terbawa masuk.
template <class Open>
static void edges(Open open) {
    const Bytes big = readFile("data/ref/hsin_in.nv12");
    for (const auto& [w, h] : {std::pair{1000, 562}, {1280, 720}, {1900, 1000}}) for (const bool half : {false, true}) {
        const auto e = open({.width = w, .height = h, .halfFlow = half}).first;
        int worst = 0;
        for (const auto& [dx, dy] : {std::pair{24, 0}, {-24, 0}, {0, 24}, {0, -24}}) {
            auto picture = [&](int sx, int sy) {
                Bytes p(size_t(w) * h * 3 / 2, 128);
                const int x0 = (1920 - w) / 2, y0 = (1080 - h) / 2;
                for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
                    p[size_t(y) * w + x] = uint8_t(235 - big[size_t(std::clamp(y0 + y + sy, 0, 1079)) * 1920 + std::clamp(x0 + x + sx, 0, 1919)] / 2);
                return p;
            };
            const Bytes a = picture(0, 0), b = picture(dx, dy);
            const auto fa = e->encode(frameOf(a.data(), a.size())), fb = e->encode(frameOf(b.data(), b.size()));
            GpuBuf out(e->nv12Bytes());
            for (const float t : {.25f, .75f}) {
                e->interpolate(*fa, *fb, t, out);
                worst = std::max(worst, darkEdge(a, b, download(out), w, h));
            }
        }
        check(worst == 0, std::format("{}x{}{}: {} piksel gelap di tepi saat gambar terang bergeser", w, h, half ? " setengah" : "", worst));
    }
}

template <class Open>
static void sizes(Open open) {
    for (const auto& [w, h] : {std::pair{1280, 720}, {1000, 562}, {1920, 1080}, {1080, 1920}, {2560, 1440}, {3840, 2160}, {1440, 2560}, {2160, 3840}}) {
        const std::string name = std::format("{}x{}", w, h);
        const Bytes raw = readFile("data/ref/ukuran_" + name + "_in.nv12");
        const size_t n = raw.size() / 2;
        const Bytes a(raw.begin(), raw.begin() + n), b(raw.begin() + n, raw.end());
        for (const bool half : {false, true}) {
            const auto e = open({.width = w, .height = h, .halfFlow = half}).first;
            const auto fa = e->encode(frameOf(a.data(), n)), fb = e->encode(frameOf(b.data(), n));
            GpuBuf out(e->nv12Bytes());
            e->interpolate(*fa, *fb, .5f, out);
            const Bytes got = download(out);
            const Db d = psnrNv12(got, readFile("data/ref/ukuran_" + name + (half ? "_setengah" : "") + ".nv12"));
            check(d.luma >= 45 && d.chroma >= 45, std::format("{}{} cocok dengan PyTorch: luma {:.1f} dB, warna {:.1f} dB", name, half ? " setengah" : "", d.luma, d.chroma));
            const int dark = darkEdge(a, b, got, w, h);
            check(dark == 0, std::format("{}{}: {} piksel gelap di tepi", name, half ? " setengah" : "", dark));
        }
    }
    for (const auto& [w, h] : {std::pair{2160, 4096}, {4096, 2160}})
        check(throws<std::runtime_error>([&] { open({.width = w, .height = h}); }), std::format("{}x{} ditolak", w, h));
}

int main(int argc, char** argv) try {
    const std::string part = argc > 1 ? argv[1] : "";
    if (part == "laju") {
        pickGpu();
        for (const auto& [w, h] : {std::pair{1920, 1080}, {3840, 2160}}) for (const bool half : {false, true}) speed(w, h, half);
        return 0;
    }
    const fs::path cache = "models/cache/uji-cpp" + part;
    fs::remove_all(cache);
    auto open = [&](EngineOptions o = {.width = 1920, .height = 1080}) {
        const auto s = std::chrono::steady_clock::now();
        auto e = RifeEngine::create(models, cache, o);
        return std::pair{std::move(e), std::chrono::duration<double>(std::chrono::steady_clock::now() - s).count()};
    };

    if (part.empty() || part == "ukuran") sizes(open);
    if (part.empty() || part == "tepi") edges(open);
    if (part.empty() || part == "ramai") crowded(open);
    if (part.empty() || part == "mutu") {
        {
            const auto e = open().first;
            for (const char* pair : {"hsin", "jing"}) checkAccuracy(*e, pair, std::string(pair) + " cocok dengan PyTorch");

            GpuBuf out(e->nv12Bytes()), tiny(100);
            check(throws<OutOfVram>([] { GpuBuf huge(size_t(1) << 45); }), "memori GPU habis dikenali sebagai OutOfVram");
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
        check(throws<std::runtime_error>([&] { RifeEngine::create("tidak-ada", cache, {.width = 1920, .height = 1080}); }), "model yang tidak ada ditolak");
    }

    if (part.empty() || part == "simpanan") {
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
            std::vector<Bytes> broken;
            for (const auto& f : files) broken.push_back(readFile(f.first.string()));
            const std::string kind = whole ? "acak" : "satu byte rusak";
            check(!files.empty(), "ada simpanan untuk dirusak (" + kind + ")");
            checkAccuracy(*open().first, "hsin", "simpanan " + kind + ", hasil tetap benar");
            // Isinya yang diperiksa, bukan waktu buka: waktu ikut terpengaruh program lain yang memakai GPU.
            int stale = 0;
            for (size_t i = 0; i < files.size(); ++i) stale += readFile(files[i].first.string()) == broken[i];
            check(!stale, "simpanan " + kind + ": sudah ditulis ulang, " + std::to_string(stale) + " dari " + std::to_string(files.size()) + " masih rusak");
        }
    }
    fs::remove_all(cache);
    return verdict();
} catch (const std::exception& e) {
    std::cout << "GAGAL  pengecualian: " << e.what() << std::endl;
    return 1;
}
