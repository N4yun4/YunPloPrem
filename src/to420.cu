// Bagian GPU dari video_in.cpp: gambar yang dibuka prosesor (RGB, 4:4:4, 4:2:2, lebih dari 8 bit) menjadi NV12 atau P010.
// Setelah mengubah berkas ini: python tools/buat_kernel.py, yang memperbarui to420_ptx.h.
typedef unsigned char u8;
typedef unsigned int u32;

// Sama dengan Picture di video_in.cpp.
struct Part {            // satu komponen: R, G, B atau Y, Cb, Cr
    const u8* data;
    int pitch, step;     // byte ke baris dan nilai berikutnya
    int shift, mask;
    int wide, swapped;   // dua byte per nilai; byte tinggi di depan
    int across, down;    // pangkat dua jarak antar nilai dalam piksel
    int w, h;            // ukuran komponen
};
struct Picture {
    Part part[3];
    float to[3][4];      // baris: Y, Cb, Cr
    int w, h, left, top; // ukuran hasil dan potongan pinggir
    int rgb, deep;       // deep: hasil 10 bit
};

__device__ int within(int v, int n) { return v < 0 ? 0 : v >= n ? n - 1 : v; }

__device__ float get(const Part& p, int x, int y) {
    const u8* q = p.data + (size_t)within(y, p.h) * p.pitch + (size_t)within(x, p.w) * p.step;
    const u32 v = !p.wide ? q[0] : p.swapped ? q[0] << 8 | q[1] : q[0] | q[1] << 8;
    return (float)(v >> p.shift & p.mask);
}

// Warna untuk blok 2x2 yang mulai di (x, y). Seperti 4:2:0 biasa, letaknya di piksel kiri, di tengah antara dua baris.
__device__ __noinline__ float rowOf(const Part& p, int x, int y) {
    if (p.across == 0) return (get(p, x - 1, y) + 2 * get(p, x, y) + get(p, x + 1, y)) / 4;
    if (p.across == 1) return get(p, x >> 1, y);
    return x & 2 ? (get(p, x >> 2, y) + get(p, (x >> 2) + 1, y)) / 2 : get(p, x >> 2, y);
}
__device__ float chroma(const Part& p, int x, int y) {
    if (p.down == 0) return (rowOf(p, x, y) + rowOf(p, x, y + 1)) / 2;
    if (p.down == 1) return rowOf(p, x, y >> 1);
    return .75f * rowOf(p, x, y >> 2) + .25f * rowOf(p, x, (y >> 2) + (y & 2 ? 1 : -1));
}

__device__ float mix(const float* m, float a, float b, float c) { return m[0] * a + m[1] * b + m[2] * c + m[3]; }

__device__ void put(u8* out, size_t at, float v, int deep) {
    const int top = deep ? 1023 : 255, n = within((int)floorf(v + .5f), top + 1);
    if (deep) ((unsigned short*)out)[at] = (unsigned short)(n << 6);
    else out[at] = (u8)n;
}

// Satu utas per blok 2x2 piksel.
extern "C" __global__ void to420(Picture p, u8* out) {
    const int x = (blockIdx.x * blockDim.x + threadIdx.x) * 2, y = (blockIdx.y * blockDim.y + threadIdx.y) * 2;
    if (x >= p.w || y >= p.h) return;
    const int fx = x + p.left, fy = y + p.top;
    for (int j = 0; j < 2; ++j) for (int i = 0; i < 2; ++i) {
        const float a = get(p.part[0], fx + i, fy + j);
        const float v = p.rgb ? mix(p.to[0], a, get(p.part[1], fx + i, fy + j), get(p.part[2], fx + i, fy + j)) : mix(p.to[0], a, 0, 0);
        put(out, (size_t)(y + j) * p.w + x + i, v, p.deep);
    }
    const float a = p.rgb ? chroma(p.part[0], fx, fy) : 0, b = chroma(p.part[1], fx, fy), c = chroma(p.part[2], fx, fy);
    const size_t at = (size_t)(p.h + y / 2) * p.w + x;
    put(out, at, mix(p.to[1], a, b, c), p.deep);
    put(out, at + 1, mix(p.to[2], a, b, c), p.deep);
}
