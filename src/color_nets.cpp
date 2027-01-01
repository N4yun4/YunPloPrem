#include "color_nets.h"

#include <immintrin.h>

#include <algorithm>
#include <cmath>
#include <deque>

namespace trt = nvinfer1;
using trt::Dims, trt::DataType, trt::ITensor;
using Op = trt::ElementWiseOperation;

namespace {

// Satuan: nilai 8 bit. Contoh 10 bit limited: hitam 64/4 = 16.
struct Range { float yScale, yZero, cScale; };

Range rangeOf(const ColorInfo& c, int bits) {
    if (!c.fullRange) return {219, 16, 224};
    const float top = bits == 10 ? 1023 / 4.f : 255;
    return {top, 0, top};
}

struct Matrix { float r, g, b; };
Matrix matrixOf(const ColorInfo& c) {
    const LumaWeights w = weightsOf(c);
    return {float(w.r), float(w.g), float(w.b)};
}

// Menyusun jaringan. Isi konstanta harus hidup sampai jaringannya selesai dibangun, jadi disimpan di `keep`.
struct Graph {
    trt::INetworkDefinition& n;
    std::deque<std::vector<char>>& keep;

    trt::Weights weights(const std::vector<float>& v, DataType type) {
        std::vector<char>& to = keep.emplace_back();
        if (type == DataType::kFLOAT) to.assign(reinterpret_cast<const char*>(v.data()), reinterpret_cast<const char*>(v.data() + v.size()));
        else for (const float f : v) {
            const auto half = uint16_t(_mm_cvtsi128_si32(_mm_cvtps_ph(_mm_set_ss(f), _MM_FROUND_TO_NEAREST_INT)));
            to.push_back(char(half));
            to.push_back(char(half >> 8));
        }
        return {type, to.data(), int64_t(v.size())};
    }
    ITensor* with(ITensor* x, float v, Op op) {
        Dims one{x->getDimensions().nbDims, {}};
        std::fill_n(one.d, one.nbDims, 1);
        return n.addElementWise(*x, *n.addConstant(one, weights({v}, x->getType()))->getOutput(0), op)->getOutput(0);
    }
    ITensor* clamp(ITensor* x, float lo, float hi) { return with(with(x, lo, Op::kMAX), hi, Op::kMIN); }
    ITensor* slice(ITensor* x, Dims from, Dims size) {
        Dims step{size.nbDims, {}};
        std::fill_n(step.d, step.nbDims, 1);
        return n.addSlice(*x, from, size, step)->getOutput(0);
    }
    ITensor* cast(ITensor* x, DataType t) { return n.addCast(*x, t)->getOutput(0); }
    // Konvolusi size x size dengan langkah yang sama; bobot berurutan [keluar][masuk][baris][kolom].
    ITensor* conv(ITensor* x, int outputs, int size, const std::vector<float>& m, const std::vector<float>& shift) {
        const auto w = weights(m, x->getType()), b = weights(shift, x->getType());
        auto* c = n.addConvolutionNd(*x, outputs, Dims{2, {size, size}}, w, b);
        c->setStrideNd(Dims{2, {size, size}});
        return c->getOutput(0);
    }
    ITensor* average(ITensor* x, int size) {
        auto* p = n.addPoolingNd(*x, trt::PoolingType::kAVERAGE, Dims{2, {size, size}});
        p->setStrideNd(Dims{2, {size, size}});
        return p->getOutput(0);
    }
    ITensor* bytes(ITensor* x) {
        x = n.addUnary(*clamp(x, 0, 255), trt::UnaryOperation::kROUND)->getOutput(0);
        return cast(x, DataType::kUINT8);
    }
    // [1,4,H,W] 0..1 -> satu kata 32 bit per piksel.
    ITensor* pack(ITensor* x, RgbFormat f) {
        if (f == RgbFormat::Rgba8) {
            auto* t = n.addShuffle(*with(x, 255, Op::kPROD));
            t->setFirstTranspose(trt::Permutation{{0, 2, 3, 1}});
            return bytes(t->getOutput(0));
        }
        x = cast(n.addUnary(*clamp(with(x, 1023, Op::kPROD), 0, 1023), trt::UnaryOperation::kROUND)->getOutput(0), DataType::kINT32);
        const int32_t place[] = {1, 1 << 10, 1 << 20, -(1 << 30)};  // alpha 3 << 30 sebagai int32 bertanda
        std::vector<char>& to = keep.emplace_back(reinterpret_cast<const char*>(place), reinterpret_cast<const char*>(place + 4));
        auto* c = n.addConstant(Dims{4, {1, 4, 1, 1}}, trt::Weights{DataType::kINT32, to.data(), 4});
        x = n.addElementWise(*x, *c->getOutput(0), Op::kPROD)->getOutput(0);
        return n.addReduce(*x, trt::ReduceOperation::kSUM, 1u << 1, false)->getOutput(0);
    }
    // Kebalikannya, tanpa alpha: fp16 [1,3,H,W] 0..1. Semua bilangan bulat sampai 2048 tepat di fp16.
    ITensor* unpack(ITensor* in, const ColorSpec& s) {
        const int64_t h = s.height, w = s.width;
        ITensor* x = cast(in, DataType::kHALF);
        if (s.rgb == RgbFormat::Rgba8) x = with(slice(x, Dims{4, {0, 0, 0, 0}}, Dims{4, {1, h, w, 3}}), 1 / 255.f, Op::kPROD);
        else {
            auto byte = [&](int i) { return slice(x, Dims{4, {0, 0, 0, i}}, Dims{4, {1, h, w, 1}}); };
            auto high = [&](ITensor* b, float unit) {  // bagian atas satu byte
                return n.addUnary(*with(b, 1 / unit, Op::kPROD), trt::UnaryOperation::kFLOOR)->getOutput(0);
            };
            auto join = [&](ITensor* low, ITensor* b, ITensor* top, float unit, float scale) {  // low + (b mod unit) * scale
                ITensor* rest = n.addElementWise(*b, *with(top, unit, Op::kPROD), Op::kSUB)->getOutput(0);
                return n.addElementWise(*low, *with(rest, scale, Op::kPROD), Op::kSUM)->getOutput(0);
            };
            ITensor *b1 = byte(1), *b2 = byte(2), *b3 = byte(3);
            ITensor *t1 = high(b1, 4), *t2 = high(b2, 16), *t3 = high(b3, 64);
            ITensor* parts[] = {join(byte(0), b1, t1, 4, 256), join(t1, b2, t2, 16, 64), join(t2, b3, t3, 64, 16)};
            auto* c = n.addConcatenation(parts, 3);
            c->setAxis(3);
            x = with(c->getOutput(0), 1 / 1023.f, Op::kPROD);
        }
        auto* t = n.addShuffle(*x);
        t->setFirstTranspose(trt::Permutation{{0, 3, 1, 2}});
        return t->getOutput(0);
    }
    bool output(ITensor* x) {
        x->setName("keluar");
        n.markOutput(*x);
        return true;
    }

    // Isi video dalam satuan 8 bit: fp32 [1, H*3/2, W, 1].
    ITensor* source(const ColorSpec& s) {
        const int64_t rows = s.height * 3 / 2;
        const bool wide = s.bits == 10;
        ITensor* x = cast(n.addInput("masuk", DataType::kUINT8, Dims{4, {1, rows, s.width, wide ? 2 : 1}}), DataType::kFLOAT);
        if (!wide) return x;
        // P010: byte rendah, byte tinggi. Nilai 10 bit ada di atas, jadi dibagi 256 = satuan 8 bit.
        const Dims one{4, {1, rows, s.width, 1}};
        ITensor* low = slice(x, Dims{4, {0, 0, 0, 0}}, one);
        ITensor* high = slice(x, Dims{4, {0, 0, 0, 1}}, one);
        return n.addElementWise(*with(low, 1 / 256.f, Op::kPROD), *high, Op::kSUM)->getOutput(0);
    }
    ITensor* luma(ITensor* source, const ColorSpec& s) {
        auto* y = n.addShuffle(*slice(source, Dims{4, {0, 0, 0, 0}}, Dims{4, {1, s.height, s.width, 1}}));
        y->setReshapeDimensions(Dims{4, {1, 1, s.height, s.width}});
        return y->getOutput(0);
    }
};

bool defineRgb(Graph g, const ColorSpec& s) {
    const int64_t w = s.width, h = s.height;
    ITensor* in = g.source(s);
    auto* c = g.n.addShuffle(*g.slice(in, Dims{4, {0, h, 0, 0}}, Dims{4, {1, h / 2, w, 1}}));
    c->setReshapeDimensions(Dims{4, {1, h / 2, w / 2, 2}});
    c->setSecondTranspose(trt::Permutation{{0, 3, 1, 2}});
    // Warna diulang 2x2, dan nanti dirata-rata 2x2. Bolak-baliknya tidak mengaburkan warna, dan letak sampelnya tidak bergeser.
    auto* up = g.n.addResize(*c->getOutput(0));
    up->setResizeMode(trt::InterpolationMode::kNEAREST);
    up->setCoordinateTransformation(trt::ResizeCoordinateTransformation::kASYMMETRIC);
    up->setNearestRounding(trt::ResizeRoundMode::kFLOOR);
    up->setOutputDimensions(Dims{4, {1, 2, h, w}});
    ITensor* parts[] = {g.luma(in, s), up->getOutput(0)};
    auto* yuv = g.n.addConcatenation(parts, 2);
    yuv->setAxis(1);

    const Range r = rangeOf(s.color, s.bits);
    const Matrix k = matrixOf(s.color);
    const float y = 1 / r.yScale, c1 = 1 / r.cScale;
    const float rCr = 2 * (1 - k.r) * c1, bCb = 2 * (1 - k.b) * c1, gCb = -bCb * k.b / k.g, gCr = -rCr * k.r / k.g;
    const float dark = -r.yZero * y;
    std::vector<float> mix{y, 0, rCr, y, gCb, gCr, y, bCb, 0};
    std::vector<float> shift{dark - 128 * rCr, dark - 128 * (gCb + gCr), dark - 128 * bCb};
    if (s.rgb != RgbFormat::Half) {  // kanal keempat: alpha penuh
        mix.insert(mix.end(), 3, 0.f);
        shift.push_back(s.rgb == RgbFormat::Rgba8 ? 1 : 1 / 1023.f);
        return g.output(g.pack(g.conv(yuv->getOutput(0), 4, 1, mix, shift), s.rgb));
    }
    ITensor* rgb = g.conv(yuv->getOutput(0), 3, 1, mix, shift);
    auto* pad = g.n.addSlice(*rgb, Dims{4, {0, 0, 0, 0}}, Dims{4, {1, 3, s.modelHeight, s.modelWidth}}, Dims{4, {1, 1, 1, 1}});
    pad->setMode(trt::SampleMode::kCLAMP);  // tambalan hitam akan terbawa masuk saat gambar bergeser
    return g.output(g.cast(pad->getOutput(0), DataType::kHALF));
}

bool defineNv12(Graph g, const ColorSpec& s) {
    const int64_t w = s.width, h = s.height;
    ITensor* x;
    if (s.rgb == RgbFormat::Half) {
        x = g.n.addInput("masuk", DataType::kHALF, Dims{4, {1, 3, s.modelHeight, s.modelWidth}});
        x = g.clamp(g.slice(x, Dims{4, {0, 0, 0, 0}}, Dims{4, {1, 3, h, w}}), 0, 1);
    } else x = g.unpack(g.n.addInput("masuk", DataType::kUINT8, Dims{4, {1, h, w, 4}}), s);
    const Range r = rangeOf(s.color, 8);
    const Matrix k = matrixOf(s.color);
    // Semuanya fp16: di 0-255 selisihnya paling banyak 1/16 tingkat. Rata-rata warna 2x2 langsung di dalam konvolusinya.
    const float b = r.cScale / (2 * (1 - k.b)) / 4, c = r.cScale / (2 * (1 - k.r)) / 4;
    std::vector<float> chroma;
    for (const float v : {-k.r * b, -k.g * b, (1 - k.b) * b, (1 - k.r) * c, -k.g * c, -k.b * c}) chroma.insert(chroma.end(), 4, v);
    auto* y = g.n.addShuffle(*g.conv(x, 1, 1, {k.r * r.yScale, k.g * r.yScale, k.b * r.yScale}, {r.yZero}));
    y->setReshapeDimensions(Dims{3, {1, h, w}});
    auto* uv = g.n.addShuffle(*g.conv(x, 2, 2, std::move(chroma), {128, 128}));
    uv->setFirstTranspose(trt::Permutation{{0, 2, 3, 1}});
    uv->setReshapeDimensions(Dims{3, {1, h / 2, w}});
    ITensor* parts[] = {y->getOutput(0), uv->getOutput(0)};
    auto* out = g.n.addConcatenation(parts, 2);
    out->setAxis(1);
    return g.output(g.bytes(out->getOutput(0)));
}

bool defineSmall(Graph g, const ColorSpec& s, int w, int h) {
    const Range r = rangeOf(s.color, s.bits);
    ITensor* x = g.luma(g.source(s), s);
    if (const int whole = std::max(s.width, s.height) / 480; whole > 1) x = g.average(x, whole);
    if (const Dims d = x->getDimensions(); d.d[2] != h || d.d[3] != w) {
        auto* fit = g.n.addResize(*x);
        fit->setResizeMode(trt::InterpolationMode::kLINEAR);
        fit->setCoordinateTransformation(trt::ResizeCoordinateTransformation::kHALF_PIXEL);
        fit->setOutputDimensions(Dims{4, {1, 1, h, w}});
        x = fit->getOutput(0);
    }
    return g.output(g.bytes(g.with(g.with(x, r.yZero, Op::kSUB), 255 / r.yScale, Op::kPROD)));
}

bool define8bit(Graph g, const ColorSpec& s) {
    ITensor* x = g.source(s);
    if (s.color.fullRange) x = g.with(x, 255 / rangeOf(s.color, s.bits).yScale, Op::kPROD);
    return g.output(g.bytes(x));
}

void expect(const GpuBuf& b, size_t bytes) {
    if (b.bytes != bytes) throw std::invalid_argument("Ukuran frame tidak cocok dengan ukuran klip.");
}

}  // namespace

ColorNets::ColorNets(Loader& loader, const ColorSpec& s) {
    if (s.width <= 0 || s.height <= 0 || s.width % 2 || s.height % 2 || s.width > s.modelWidth || s.height > s.modelHeight || (s.bits != 8 && s.bits != 10))
        throw std::invalid_argument("Ukuran atau format gambar tidak sah.");
    const bool half = s.rgb == RgbFormat::Half;
    if (!half && (s.width != s.modelWidth || s.height != s.modelHeight)) throw std::invalid_argument("Ukuran atau format gambar tidak sah.");
    nv12Bytes = size_t(s.width) * s.height * 3 / 2;
    sourceBytes = nv12Bytes * (s.bits == 10 ? 2 : 1);
    rgbBytes = size_t(s.modelWidth) * s.modelHeight * (half ? 6 : 4);
    const int side = std::max(s.width, s.height);
    const double shrink = std::min(1.0, 480.0 / side);
    smallWidth = std::max(1, int(std::lround(s.width * shrink)));
    smallHeight = std::max(1, int(std::lround(s.height * shrink)));
    smallBytes = size_t(smallWidth) * smallHeight;

    constexpr int version = 3;  // naikkan kalau susunan jaringannya berubah
    const int key[] = {version, s.width, s.height, s.bits, s.color.bt601 + 2 * s.color.bt2020, s.color.fullRange, s.modelWidth, s.modelHeight};
    const uint64_t id = digest(key, sizeof key);
    std::deque<std::vector<char>> keep;
    auto load = [&](const std::string& name, auto define) {
        return loader.load(name, id, [&](trt::INetworkDefinition& n) { return define(Graph{n, keep}); });
    };
    const std::string kind = half ? "" : s.rgb == RgbFormat::Rgba8 ? "-rgba8" : "-rgb10";
    rgb_ = load("warna-rgb" + kind, [&](Graph g) { return defineRgb(g, s); });
    nv12_ = load("warna-nv12" + kind, [&](Graph g) { return defineNv12(g, s); });
    small_ = load("warna-kecil", [&](Graph g) { return defineSmall(g, s, smallWidth, smallHeight); });
    if (s.bits == 10) eight_ = load("warna-8bit", [&](Graph g) { return define8bit(g, s); });
}

static void convert(Net& net, const GpuBuf& in, size_t inBytes, const GpuBuf& out, size_t outBytes, cudaStream_t s) {
    expect(in, inBytes);
    expect(out, outBytes);
    net.bind("masuk", in.p);
    net.bind("keluar", out.p);
    net.run(s, "ubah warna");
}

void ColorNets::toRgb(const GpuBuf& source, const GpuBuf& rgb, cudaStream_t s) { convert(rgb_, source, sourceBytes, rgb, rgbBytes, s); }
void ColorNets::toNv12(const GpuBuf& rgb, const GpuBuf& nv12, cudaStream_t s) { convert(nv12_, rgb, rgbBytes, nv12, nv12Bytes, s); }
void ColorNets::toSmall(const GpuBuf& source, const GpuBuf& gray, cudaStream_t s) { convert(small_, source, sourceBytes, gray, smallBytes, s); }

void ColorNets::to8bit(const GpuBuf& source, const GpuBuf& nv12, cudaStream_t s) {
    if (eight_.ctx) return convert(eight_, source, sourceBytes, nv12, nv12Bytes, s);
    expect(source, sourceBytes);
    expect(nv12, nv12Bytes);
    cuda(cudaMemcpyAsync(nv12.p, source.p, nv12Bytes, cudaMemcpyDeviceToDevice, s), "menyalin frame asli");
}
