// Bagian GPU dari soften.cpp. Setelah mengubah berkas ini: python tools/buat_kernel.py, yang memperbarui soften_ptx.h.
typedef unsigned char u8;
typedef unsigned int u32;

enum { kBox = 30 };  // piksel; sama dengan soften.cpp

__device__ int clampTo(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }

// Jumlah perubahan kecerahan tiap kotak, dari kelompok 2x2 piksel. Satu blok 15x15 utas per kotak.
extern "C" __global__ void change(const u8* a, const u8* b, int w, int h, int columns, u32* sums) {
    __shared__ u32 sum;
    const bool first = !threadIdx.x && !threadIdx.y;
    if (first) sum = 0;
    __syncthreads();
    const int x = (blockIdx.x * 15 + threadIdx.x) * 2, y = (blockIdx.y * 15 + threadIdx.y) * 2;
    if (x < w && y < h) {
        const u8 *p = a + (size_t)y * w + x, *q = b + (size_t)y * w + x;
        atomicAdd(&sum, (u32)abs(p[0] + p[1] + p[w] + p[w + 1] - q[0] - q[1] - q[w] - q[w + 1]));
    }
    __syncthreads();
    if (first) sums[blockIdx.y * columns + blockIdx.x] = sum;
}

// Rata-rata berbobot segitiga dari 2r+1 frame, dicampur ke `out` menurut kekuatan di `mask`. `out` sudah berisi frame tengahnya.
// Satu blok 30x15 utas: blok x % 3 = 0 dan 1 separuh kotak kecerahan, 2 kotak warnanya.
extern "C" __global__ void blend(const u8* const* frames, int r, const float* mask, int w, int h, int columns, int rows, u8* out) {
    const int col = blockIdx.x / 3, part = blockIdx.x % 3, row = blockIdx.y;
    const bool color = part == 2;
    float near[3][3], most = 0;
    for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) {
        near[i][k] = mask[clampTo(row - 1 + i, rows - 1) * columns + clampTo(col - 1 + k, columns - 1)];
        most = fmaxf(most, near[i][k]);
    }
    if (most <= 0) return;
    const int x = threadIdx.x, px = col * kBox + x, y = color ? row * kBox / 2 + threadIdx.y : row * kBox + part * 15 + threadIdx.y;
    if (px >= w || y >= (color ? h / 2 : h)) return;
    const size_t at = (size_t)(color ? h + y : y) * w + px;
    u32 sum = 0;
    for (int j = -r; j <= r; ++j) sum += (u32)(r + 1 - abs(j)) * frames[r + j][at];
    // Kekuatan antara pusat kotak berubah bertahap, supaya tidak ada tepi kotak.
    const float v = (color ? (float)(2 * y) + 1 : (float)y + .5f) / kBox - .5f;
    const int top = (int)floorf(v) - (row - 1);
    const float down = v - floorf(v);
    float edge[3];
    for (int k = 0; k < 3; ++k) edge[k] = near[top][k] * (1 - down) + near[top + 1][k] * down;
    const float u = (color ? (float)(x / 2 * 2) + 1 : (float)x + .5f) / kBox - .5f;
    const float strength = u < 0 ? edge[1] + (edge[0] - edge[1]) * -u : edge[1] + (edge[2] - edge[1]) * u;
    const float total = 1.f / (float)((r + 1) * (r + 1)), q = out[at];
    out[at] = (u8)(q + ((float)sum * total - q) * strength + .5f);
}
