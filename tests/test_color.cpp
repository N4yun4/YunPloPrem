// Uji ubah warna di GPU. Jalankan dari folder proyek setelah tools/buat_klip_uji.py.
// test_color.exe laju: hanya ukuran waktunya.
#include "uji.h"
#include "../src/color_nets.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace fs = std::filesystem;
static const fs::path cache = "models/cache/uji-warna";

struct Rig {
    ColorSpec spec;
    Log log;
    Loader loader{log, cache};
    ColorNets nets{loader, spec};
    Stream stream;
    GpuBuf source{nets.sourceBytes}, rgb{nets.rgbBytes}, nv12{nets.nv12Bytes}, gray{nets.smallBytes};

    explicit Rig(ColorSpec s) : spec(s) {}
    void wait() { cuda(cudaStreamSynchronize(stream.s), "menunggu"); }
    Bytes back(const Bytes& in) {  // YUV -> RGB -> NV12
        upload(source, in.data(), in.size());
        nets.toRgb(source, rgb, stream.s);
        nets.toNv12(rgb, nv12, stream.s);
        wait();
        return download(nv12);
    }
    std::vector<float> picture() {
        const Bytes b = download(rgb);
        std::vector<float> v(b.size() / 2);
        for (size_t i = 0; i < v.size(); ++i) v[i] = fromHalf(uint16_t(b[i * 2] | b[i * 2 + 1] << 8));
        return v;
    }
};

static ColorSpec hd(ColorInfo c, int bits = 8, int w = 1920, int h = 1080) {
    return {.width = w, .height = h, .bits = bits, .color = c, .modelWidth = 1920, .modelHeight = 1088};
}

static Bytes flat(int w, int h, int y, int cb, int cr) {
    Bytes b(size_t(w) * h * 3 / 2, uint8_t(y));
    for (size_t i = size_t(w) * h; i < b.size(); i += 2) { b[i] = uint8_t(cb); b[i + 1] = uint8_t(cr); }
    return b;
}

// P010: nilai 10 bit di bagian atas 16 bit.
static Bytes p010(const std::vector<int>& v) {
    Bytes b;
    b.reserve(v.size() * 2);
    for (const int x : v) { b.push_back(uint8_t(x << 6)); b.push_back(uint8_t(x >> 2)); }
    return b;
}

static bool near(const Bytes& got, int y, int cb, int cr, int tolerance) {
    const size_t luma = got.size() * 2 / 3;
    for (size_t i = 0; i < got.size(); ++i) {
        const int want = i < luma ? y : (i - luma) % 2 ? cr : cb;
        if (std::abs(got[i] - want) > tolerance) return false;
    }
    return true;
}

static std::string show(const Bytes& b) {
    const size_t l = b.size() * 2 / 3;
    return std::to_string(b[0]) + ", " + std::to_string(b[l]) + ", " + std::to_string(b[l + 1]);
}

static void solidColors() {
    struct Case { const char* name; ColorInfo c; int y, cb, cr; };
    for (const Case k : {Case{"BT.709 limited", {}, 63, 102, 240}, Case{"BT.601 limited", {.bt601 = true}, 81, 90, 240},
                         Case{"BT.709 full", {.fullRange = true}, 54, 99, 255}, Case{"BT.2020 limited", {.bt2020 = true}, 74, 97, 240}}) {
        Rig r(hd(k.c));
        std::vector<uint16_t> red(r.nets.rgbBytes / 2, 0);
        std::fill_n(red.begin(), red.size() / 3, toHalf(1));
        upload(r.rgb, red.data(), r.nets.rgbBytes);
        r.nets.toNv12(r.rgb, r.nv12, r.stream.s);
        r.wait();
        const Bytes got = download(r.nv12);
        check(near(got, k.y, k.cb, k.cr, 1), std::string("merah penuh, ") + k.name + ": " + show(got));

        r.back(flat(1920, 1080, k.y, k.cb, k.cr));
        const auto p = r.picture();
        const size_t plane = p.size() / 3, mid = 540 * 1920 + 960;
        check(std::abs(p[mid] - 1) < .01 && std::abs(p[mid + plane]) < .01 && std::abs(p[mid + 2 * plane]) < .01,
              std::string("kembali menjadi merah, ") + k.name);

        bool same = true;
        std::string seen;
        for (const int g : k.c.fullRange ? std::vector{0, 128, 255} : std::vector{16, 128, 235}) {
            const Bytes b = r.back(flat(1920, 1080, g, 128, 128));
            same &= near(b, g, 128, 128, 1);
            seen += " " + std::to_string(b[0]);
        }
        check(same, std::string("abu-abu kembali sama, ") + k.name + ":" + seen);
    }
}

static void padding() {
    Rig r(hd({}, 8, 1000, 562));
    const Bytes in = flat(1000, 562, 120, 110, 150), out = r.back(in);
    check(near(out, 120, 110, 150, 1), "ukuran 1000x562 kembali sama");
    const auto p = r.picture();
    bool clean = true;
    for (int c = 0; c < 3; ++c)
        for (int y = 0; y < 1088; ++y)
            for (int x = 0; x < 1920; ++x) clean &= p[(size_t(c) * 1088 + y) * 1920 + x] == p[(size_t(c) * 1088 + 561) * 1920 + 999];
    check(clean, "sisa di luar gambar berisi warna tepinya");
    check(r.nets.smallWidth == 480 && r.nets.smallHeight == 270, "gambar kecil 1000x562 menjadi 480x270");
    check(throws<std::invalid_argument>([&] { r.nets.toRgb(r.nv12, r.nv12, r.stream.s); }), "ukuran buffer salah ditolak");
}

static void tenBit() {
    Rig ten(hd({}, 10)), eight(hd({}));
    // Tangga 10 bit yang tepat sama dengan nilai 8 bit, supaya kedua jalur harus menghasilkan gambar yang sama.
    Bytes in8(eight.nets.sourceBytes);
    std::vector<int> in10(in8.size());
    for (size_t i = 0; i < in8.size(); ++i) { in8[i] = uint8_t(60 + i / 7 % 120); in10[i] = in8[i] * 4; }
    const Bytes a = eight.back(in8), b = ten.back(p010(in10));
    check(a == b, "10 bit dan 8 bit menghasilkan warna yang sama");

    std::vector<int> steps(in10.size());
    for (size_t i = 0; i < steps.size(); ++i) steps[i] = int(64 + i % 877);
    const Bytes raw = p010(steps);
    upload(ten.source, raw.data(), raw.size());
    ten.nets.to8bit(ten.source, ten.nv12, ten.stream.s);
    ten.wait();
    const Bytes got = download(ten.nv12);
    bool ok = true;
    for (size_t i = 0; i < got.size(); ++i) ok &= std::abs(got[i] - steps[i] / 4.0) <= 0.5;
    check(ok, "frame asli 10 bit dibulatkan ke 8 bit terdekat");
}

// Format 32 bit per piksel untuk VFG.
static void packed() {
    for (const auto f : {RgbFormat::Rgba8, RgbFormat::Rgb10a2}) {
        const bool ten = f == RgbFormat::Rgb10a2;
        const std::string name = ten ? "RGB10A2" : "RGBA8";
        ColorSpec s = hd({}, 8, 1000, 562);
        s.modelWidth = 1000; s.modelHeight = 562;
        Rig half(s);
        s.rgb = f;
        Rig r(s);
        // Jingga: ketiga kanal berbeda, jadi urutan yang tertukar ketahuan.
        half.back(flat(1000, 562, 140, 70, 180));
        r.back(flat(1000, 562, 140, 70, 180));
        const auto want = half.picture();
        const Bytes got = download(r.rgb);
        uint32_t word;
        std::memcpy(&word, got.data() + (281 * 1000 + 500) * 4, 4);
        const int top = ten ? 1023 : 255, step = ten ? 10 : 8;
        bool same = word >> (3 * step) == (ten ? 3u : 255u);
        std::string seen;
        for (int c = 0; c < 3; ++c) {
            const int v = word >> (c * step) & top;
            same &= std::abs(v - want[size_t(c) * 1000 * 562 + 281 * 1000 + 500] * top) <= 1;
            seen += " " + std::to_string(v);
        }
        check(same, name + ": urutan kanal dan alpha benar," + seen);

        Bytes in(half.nets.sourceBytes);
        for (size_t i = 0; i < in.size(); ++i) in[i] = uint8_t(60 + i / 7 % 120);
        const Bytes a = half.back(in), b = r.back(in);
        int worst = 0;
        for (size_t i = 0; i < a.size(); ++i) worst = std::max(worst, std::abs(a[i] - b[i]));
        check(worst <= 1, name + ": bolak-balik sama dengan fp16, selisih terbesar " + std::to_string(worst));
    }
    ColorSpec bad = hd({});
    bad.rgb = RgbFormat::Rgba8;
    check(throws<std::invalid_argument>([&] { Rig r(bad); }), "format 32 bit dengan sisa ditolak");
}

static void smallPicture() {
    Rig r(hd({}));
    Bytes in = flat(1920, 1080, 16, 128, 128);
    for (int y = 0; y < 1080; ++y)
        for (int x = 0; x < 1920; ++x) in[size_t(y) * 1920 + x] = uint8_t(16 + (x * 3 + y * 5) / 41 % 200);
    upload(r.source, in.data(), in.size());
    r.nets.toSmall(r.source, r.gray, r.stream.s);
    r.wait();
    const Bytes got = download(r.gray);
    double worst = 0;
    for (int y = 0; y < 270; ++y)
        for (int x = 0; x < 480; ++x) {
            double sum = 0;
            for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) sum += in[size_t(y * 4 + j) * 1920 + x * 4 + i];
            worst = std::max(worst, std::abs(got[size_t(y) * 480 + x] - (sum / 16 - 16) * 255 / 219));
        }
    check(got.size() == 480 * 270 && worst <= 0.51, "gambar kecil = rata-rata 4x4, selisih terbesar " + std::to_string(worst));
}

static void realFrames() {
    struct Clip { const char* file; double start; };
    for (const Clip c : {Clip{"data/klip/h4_131_D_24m50_8s.mp4", 3}, Clip{"data/klip/mines jing.mp4", 15.4}, Clip{"data/klip/video_v12.mp4", 19.2},
                         Clip{"data/buatan/bt601.mp4", 0}, Clip{"data/buatan/bt2020.mp4", 0}, Clip{"data/buatan/bt709_full.mp4", 0}, Clip{"data/buatan/ukuran_1000x562.mp4", 0}}) {
        const auto in = VideoIn::open(c.file, c.start, 1);
        const auto& v = in->info();
        Rig r(hd(v.color, v.bits, v.width, v.height));
        Db low{999, 999};
        for (int i = 0; const auto f = in->next(); ++i) {
            if (i % 10) continue;
            const Bytes src = download(f->nv12);
            const Db d = psnrNv12(r.back(src), src);
            low = {std::min(low.luma, d.luma), std::min(low.chroma, d.chroma)};
        }
        check(low.luma >= 48 && low.chroma >= 42, fs::path(c.file).filename().string() + " bolak-balik: luma " + std::to_string(low.luma) +
                                                      " dB, warna " + std::to_string(low.chroma) + " dB");
    }
}

static void speed() {
    Rig r(hd({}));
    const Bytes in = flat(1920, 1080, 100, 100, 150);
    upload(r.source, in.data(), in.size());
    auto time = [&](const char* name, auto f) {
        constexpr int n = 300;
        for (int i = 0; i < 50; ++i) f();
        r.wait();
        const auto s = std::chrono::steady_clock::now();
        for (int i = 0; i < n; ++i) { f(); r.wait(); }
        std::printf("       %s: %.3f ms per frame\n", name, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s).count() / n);
    };
    time("NV12 -> RGB", [&] { r.nets.toRgb(r.source, r.rgb, r.stream.s); });
    time("RGB -> NV12", [&] { r.nets.toNv12(r.rgb, r.nv12, r.stream.s); });
    time("gambar kecil", [&] { r.nets.toSmall(r.source, r.gray, r.stream.s); });
}

int main(int argc, char** argv) {
    pickGpu();
    if (argc > 1 && std::string(argv[1]) == "laju") { speed(); return 0; }
    fs::remove_all(cache);
    for (const auto test : {solidColors, padding, tenBit, packed, smallPicture, realFrames, speed})
        try { test(); } catch (const std::exception& e) { check(false, std::string("pengecualian: ") + e.what()); }
    fs::remove_all(cache);
    return verdict();
}
