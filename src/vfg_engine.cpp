#include "vfg_engine.h"

#include "engine_base.h"

// Header NVIDIA mengekspor NvCVImage, sehingga semua fungsinya ikut ditautkan walau tidak dipakai. Ekspornya dikosongkan.
#define dllexport
#include <nvVideoEffects.h>
#undef dllexport
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <format>

namespace fs = std::filesystem;

namespace {

// DLL dimuat dari folder yang ditentukan dengan alamat lengkap, tanpa mengubah jalur pencarian DLL program.
// Sengaja tidak pernah dilepas: isinya memegang sumber daya CUDA sampai program selesai.
class Sdk {
public:
    explicit Sdk(const fs::path& libs) {
        // Urutannya menurut kebutuhan: NVVideoEffects mencari dua yang pertama dan fiturnya hanya lewat nama.
        load(libs / "cudart64_12.dll");
        const HMODULE image = load(libs / "NVCVImage.dll");
        load(libs / "nvVFXVideoFrameGeneration.dll");
        const HMODULE effects = load(libs / "NVVideoEffects.dll");
        get(image, "NvCVImage_Init", init);
        get(image, "NvCV_GetErrorStringFromCode", text);
        get(effects, "NvVFX_CreateEffect", create);
        get(effects, "NvVFX_DestroyEffect", destroy);
        get(effects, "NvVFX_SetU32", setU32);
        get(effects, "NvVFX_SetF32", setF32);
        get(effects, "NvVFX_SetCudaStream", setStream);
        get(effects, "NvVFX_SetImage", setImage);
        get(effects, "NvVFX_Load", loadModel);
        get(effects, "NvVFX_Run", run);
    }

    void check(NvCV_Status s, const char* what) const {
        if (s == NVCV_SUCCESS) return;
        std::string why;
        switch (s) {
        case NVCV_ERR_UNSUPPORTEDGPU: why = "kartu grafis ini tidak didukung (perlu RTX 40 atau 50)"; break;
        case NVCV_ERR_UNSUPPORTEDDRIVER: why = "driver NVIDIA terlalu lama"; break;
        case NVCV_ERR_RESOLUTION: why = "ukuran video ini tidak didukung"; break;
        case NVCV_ERR_MEMORY:
        case NVCV_ERR_CUDA_MEMORY: throw OutOfVram(std::format("Memori kartu grafis tidak cukup saat {} NVIDIA VFG.", what));
        default: { const char* t = text(s); why = t ? t : "sebab tidak diketahui"; }
        }
        throw std::runtime_error(std::format("NVIDIA VFG gagal saat {}: {} (kode {}).", what, why, int(s)));
    }

    decltype(&NvCVImage_Init) init;
    decltype(&NvCV_GetErrorStringFromCode) text;
    decltype(&NvVFX_CreateEffect) create;
    decltype(&NvVFX_DestroyEffect) destroy;
    decltype(&NvVFX_SetU32) setU32;
    decltype(&NvVFX_SetF32) setF32;
    decltype(&NvVFX_SetCudaStream) setStream;
    decltype(&NvVFX_SetImage) setImage;
    decltype(&NvVFX_Load) loadModel;
    decltype(&NvVFX_Run) run;

private:
    static HMODULE load(const fs::path& file) {
        DWORD old = 0;
        SetThreadErrorMode(SEM_FAILCRITICALERRORS, &old);  // berkas rusak: jangan memunculkan kotak pesan Windows
        const HMODULE m = LoadLibraryExW(fs::absolute(file).c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        const DWORD e = GetLastError();
        SetThreadErrorMode(old, nullptr);
        if (!m) throw std::runtime_error(std::format("NVIDIA VFG: {} tidak bisa dimuat (kode Windows {}).", file.filename().string(), e));
        return m;
    }
    template <class F>
    static void get(HMODULE m, const char* name, F& f) {
        f = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name)));
        if (!f) throw std::runtime_error(std::format("NVIDIA VFG: fungsi {} tidak ada di DLL.", name));
    }
};

struct Effect {
    const Sdk& sdk;
    NvVFX_Handle h = nullptr;
    explicit Effect(const Sdk& s) : sdk(s) { sdk.check(sdk.create("VideoFrameGeneration", &h), "membuka"); }
    ~Effect() { sdk.destroy(h); }
    Effect(const Effect&) = delete;
    Effect& operator=(const Effect&) = delete;
};

// Header 2020 belum mengenal format 10 bit. Nilainya dari DLL 0.2.1.0: NVCV_RGB10A2 dan NVCV_P32.
constexpr auto kRgb10a2 = NvCVImage_PixelFormat(13);
constexpr auto kPacked32 = NvCVImage_ComponentType(11);

// NvCVImage tanpa pembuka dan penutup bawaannya; memorinya selalu milik kita.
union Image {
    NvCVImage v;
    Image() { std::memset(static_cast<void*>(this), 0, sizeof *this); }
    ~Image() {}
};

struct VfgFeatures final : Features {
    GpuBuf rgb;
    explicit VfgFeatures(size_t n) : rgb(n) {}
};

ColorSpec specOf(const EngineOptions& o) {
    return {.width = o.width, .height = o.height, .bits = o.bits, .color = o.color, .modelWidth = o.width, .modelHeight = o.height,
            .rgb = o.bits == 10 ? RgbFormat::Rgb10a2 : RgbFormat::Rgba8};
}

}  // namespace

struct VfgEngine::Impl {
    Sdk sdk;          // paling awal: DLL yang tidak ada langsung ketahuan
    EngineBase base;
    Effect effect{sdk};
    EngineOptions options;
    GpuBuf out{base.colors.rgbBytes};
    Image previous, current, result;  // SDK menyimpan alamat deskriptornya, bukan menyalinnya seperti kata header 2020

    Impl(const fs::path& libs, const fs::path& cache, const EngineOptions& o, VfgMode mode) : sdk(libs), base(cache, specOf(o)), options(o) {
        sdk.check(sdk.setStream(effect.h, "CudaStream", base.stream.s), "memilih antrean GPU");
        set("InputWidth", unsigned(o.width));
        set("InputHeight", unsigned(o.height));
        set("Mode", unsigned(mode));
        set("AutomaticShotChangeDetectionEnabled", 0);  // cut sudah diurus garis waktu
        bind("SrcImage0", previous, out);
        bind("SrcImage1", current, out);
        bind("DstImage0", result, out);
        sdk.check(sdk.loadModel(effect.h), "memuat model");
        set("FrameMultiplier", 0);  // posisi waktu diberikan langsung
        set("ShotChange", 0);
    }

    void set(const char* name, unsigned v) { sdk.check(sdk.setU32(effect.h, name, v), name); }
    void bind(const char* name, Image& im, const GpuBuf& b) {
        const bool ten = options.bits == 10;
        sdk.check(sdk.init(&im.v, unsigned(options.width), unsigned(options.height), options.width * 4, b.p, ten ? kRgb10a2 : NVCV_RGBA,
                           ten ? kPacked32 : NVCV_U8, NVCV_INTERLEAVED, NVCV_CUDA), "menyiapkan gambar");
        sdk.check(sdk.setImage(effect.h, name, &im.v), name);
    }
};

VfgEngine::VfgEngine(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VfgEngine::~VfgEngine() = default;

std::unique_ptr<VfgEngine> VfgEngine::create(const fs::path& libs, const fs::path& cache, const EngineOptions& options, VfgMode mode) {
    return std::unique_ptr<VfgEngine>(new VfgEngine(std::make_unique<Impl>(libs, cache, options, mode)));
}

size_t VfgEngine::nv12Bytes() const { return impl_->base.colors.nv12Bytes; }
SmallLuma VfgEngine::small(const GpuFrame& frame) { return impl_->base.small(frame); }
void VfgEngine::original(const GpuFrame& frame, GpuBuf& nv12Out) { impl_->base.original(frame, nv12Out); }

std::shared_ptr<Features> VfgEngine::encode(const GpuFrame& frame) {
    auto& b = impl_->base;
    auto f = std::make_shared<VfgFeatures>(b.colors.rgbBytes);
    b.colors.toRgb(frame.nv12, f->rgb, b.stream.s);
    b.wait();
    return f;
}

void VfgEngine::interpolate(const Features& a, const Features& b, float t, GpuBuf& nv12Out) {
    auto& m = *impl_;
    m.base.checkRequest(t, nv12Out);
    m.bind("SrcImage0", m.previous, own<VfgFeatures>(a).rgb);
    m.bind("SrcImage1", m.current, own<VfgFeatures>(b).rgb);
    m.sdk.check(m.sdk.setF32(m.effect.h, "Timestep", t), "mengatur waktu");
    m.sdk.check(m.sdk.run(m.effect.h, 1), "membuat frame");
    m.base.colors.toNv12(m.out, nv12Out, m.base.stream.s);
    m.base.wait();
}
