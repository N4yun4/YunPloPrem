// Ubah warna di GPU: NV12/P010 dari pembaca video <-> RGB untuk mesin pembuat frame.
#pragma once
#include "trt_net.h"
#include "video_in.h"

enum class RgbFormat {
    Half,     // RIFE: fp16 [1,3,modelHeight,modelWidth], 0..1
    Rgba8,    // VFG: 4 byte per piksel
    Rgb10a2,  // VFG: 32 bit per piksel, R di 10 bit terbawah
};

struct ColorSpec {
    int width, height;            // ukuran video, genap
    int bits = 8;                 // masukan: 8 = NV12, 10 = P010. Keluaran selalu NV12 8 bit
    ColorInfo color;
    int modelWidth, modelHeight;  // ukuran gambar mesin; sisa di kanan dan bawah berisi salinan piksel terpinggir. Selain Half harus sama dengan ukuran video
    RgbFormat rgb = RgbFormat::Half;
};

// Semua fungsi hanya menaruh kerja di antrean; belum selesai saat kembali.
// Ukuran buffer yang salah: std::invalid_argument.
class ColorNets {
public:
    ColorNets(Loader&, const ColorSpec&);

    size_t sourceBytes, nv12Bytes, rgbBytes, smallBytes;
    int smallWidth, smallHeight;  // sisi panjang 480, atau ukuran asli kalau lebih kecil

    void toRgb(const GpuBuf& source, const GpuBuf& rgb, cudaStream_t);       // rgb: lihat RgbFormat
    void toNv12(const GpuBuf& rgb, const GpuBuf& nv12, cudaStream_t);
    void toSmall(const GpuBuf& source, const GpuBuf& gray, cudaStream_t);    // kecerahan 0-255, satu byte per piksel
    void to8bit(const GpuBuf& source, const GpuBuf& nv12, cudaStream_t);     // frame asli untuk disimpan

private:
    Net rgb_, nv12_, small_, eight_;
};
