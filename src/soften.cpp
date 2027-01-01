#include "soften.h"

#include "soften_ptx.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {

constexpr int kBox = 30;          // piksel; sama dengan soften.cu
constexpr float kFloor = .35f;    // perubahan per frame yang dianggap biasa walau kotaknya hampir diam
constexpr float kOver = 2.2f;     // mulai diredam pada sekian kali perubahan biasa, penuh 2 tingkat di atasnya
constexpr float kLeast = .8f;     // perubahan per frame yang lebih kecil tidak terlihat
constexpr float kReach = .15f;    // bagian celah yang dirata-ratakan di tiap sisi

int reachOf(size_t n) { return std::max(2, int(std::nearbyint(float(n) * kReach))); }

class Kernels {
public:
    cudaKernel_t change{}, blend{};
    Kernels() {
        cuda(cudaLibraryLoadData(&library_, kSoftenPtx, nullptr, nullptr, 0, nullptr, nullptr, 0), "menyiapkan peredam");
        cuda(cudaLibraryGetKernel(&change, library_, "change"), "menyiapkan peredam");
        cuda(cudaLibraryGetKernel(&blend, library_, "blend"), "menyiapkan peredam");
    }
    ~Kernels() { cudaLibraryUnload(library_); }
    Kernels(const Kernels&) = delete;
    Kernels& operator=(const Kernels&) = delete;

private:
    cudaLibrary_t library_{};
};

template <class... T>
void launch(cudaKernel_t k, dim3 blocks, dim3 threads, cudaStream_t s, T... values) {
    void* args[] = {&values...};
    cuda(cudaLaunchKernel(static_cast<const void*>(k), blocks, threads, args, 0, s), "meredam loncatan");
}

}  // namespace

struct Softener::Impl {
    struct Frame {
        std::optional<GpuBuf> gpu;    // salah satu terisi
        std::unique_ptr<HostBuf> ram;
        HostBuf sums;                 // perubahan tiap kotak dari frame sebelumnya, ditulis GPU
        explicit Frame(size_t boxes) : sums(boxes * sizeof(uint32_t)) {}
    };

    int w, h, columns, rows;
    float scale;                      // kecerahan video ke 0-255
    size_t boxes, bytes, room;        // room: jatah memori kartu grafis yang tersisa
    Stream stream;
    Kernels kernels;
    size_t count = 0;
    std::vector<std::unique_ptr<Frame>> frames;  // dipakai ulang di celah berikutnya
    GpuBuf previous;                  // salinan frame terakhir, untuk membandingkan
    std::optional<GpuBuf> masks, table;
    std::vector<std::pair<size_t, std::unique_ptr<GpuBuf>>> window;  // frame dari RAM yang sedang dipakai merata-ratakan, menurut nomor % banyaknya

    Impl(int width, int height, bool fullRange, size_t gpuBytes)
        : w(width), h(height), columns((width + kBox - 1) / kBox), rows((height + kBox - 1) / kBox), scale(fullRange ? 1.f : 255.f / 219),
          boxes(size_t(columns) * size_t(rows)), bytes(size_t(w) * size_t(h) * 3 / 2), room(gpuBytes), previous(bytes) {}

    void wait() { cuda(cudaStreamSynchronize(stream.s), "menunggu peredam"); }
    void copy(void* to, const void* from, size_t n) { cuda(cudaMemcpyAsync(to, from, n, cudaMemcpyDefault, stream.s), "menyalin frame"); }

    Frame& next() {
        if (count == frames.size()) {
            auto f = std::make_unique<Frame>(boxes);
            if (room >= bytes) try { f->gpu.emplace(bytes); room -= bytes; } catch (const OutOfVram&) { room = 0; }
            if (!f->gpu) f->ram = std::make_unique<HostBuf>(bytes);
            frames.push_back(std::move(f));
        }
        return *frames[count++];
    }

    void add(const GpuBuf& nv12) {
        if (nv12.bytes != bytes) throw std::invalid_argument("Ukuran frame tidak cocok dengan peredam.");
        Frame& f = next();
        copy(f.gpu ? f.gpu->p : f.ram->p, nv12.p, bytes);
        if (count > 1) launch(kernels.change, dim3(unsigned(columns), unsigned(rows)), dim3(kBox / 2, kBox / 2), stream.s, previous.p, nv12.p, w, h, columns, f.sums.p);
        copy(previous.p, nv12.p, bytes);
        wait();
    }

    // Kekuatan peredaman, n x baris x kolom, 0..1.
    std::vector<float> mask(size_t n) const {
        std::vector<float> change(n * boxes), m(n * boxes);
        for (size_t k = 1; k < n; ++k) {
            const auto* sums = static_cast<const uint32_t*>(frames[k]->sums.p);
            for (int row = 0; row < rows; ++row) for (int col = 0; col < columns; ++col) {
                const size_t b = size_t(row * columns + col);
                change[k * boxes + b] = float(sums[b]) * scale / float((std::min(w, (col + 1) * kBox) - col * kBox) * (std::min(h, (row + 1) * kBox) - row * kBox));
            }
        }
        std::copy_n(change.begin() + ptrdiff_t(boxes), boxes, change.begin());

        const int last = int(n) - 1, reach = reachOf(n), soft = reach / 2;
        std::vector<float> line(n), wide(n * boxes);
        for (size_t b = 0; b < boxes; ++b) {
            for (size_t k = 0; k < n; ++k) line[k] = change[k * boxes + b];
            const auto middle = line.begin() + ptrdiff_t((n - 1) / 2);
            std::nth_element(line.begin(), middle, line.end());
            const float usual = *middle + kFloor;
            for (int k = 0; k <= last; ++k) {
                const float d = change[size_t(k) * boxes + b], jump = d > kLeast ? std::clamp(d / usual - kOver, 0.f, 2.f) / 2 : 0;
                if (jump > 0) for (int i = std::max(0, k - reach); i <= std::min(last, k + reach); ++i) wide[size_t(i) * boxes + b] = std::max(wide[size_t(i) * boxes + b], jump);
            }
        }
        // Kotak di sekelilingnya ikut, lalu tepinya dihaluskan menurut waktu.
        std::vector<float> near(n * boxes);
        for (size_t k = 0; k < n; ++k) for (int y = 0; y < rows; ++y) for (int x = 0; x < columns; ++x) {
            const float here = wide[k * boxes + size_t(y * columns + x)];
            if (here <= 0) continue;
            for (int v = std::max(0, y - 1); v <= std::min(rows - 1, y + 1); ++v) for (int u = std::max(0, x - 1); u <= std::min(columns - 1, x + 1); ++u) {
                float& most = near[k * boxes + size_t(v * columns + u)];
                most = std::max(most, here);
            }
        }
        for (int k = 0; k <= last; ++k) {
            float* to = &m[size_t(k) * boxes];
            for (int i = k - soft; i <= k + soft; ++i) { const float* from = &near[size_t(std::clamp(i, 0, last)) * boxes]; for (size_t b = 0; b < boxes; ++b) to[b] += from[b]; }
            for (size_t b = 0; b < boxes; ++b) to[b] /= float(2 * soft + 1);
        }
        return m;
    }

    const void* onGpu(size_t i) {
        const Frame& f = *frames[i];
        if (f.gpu) return f.gpu->p;
        auto& [held, buffer] = window[i % window.size()];
        // Kalau memori kartu grafis habis, GPU membaca RAM yang dikunci langsung: hasilnya sama, hanya lebih lambat.
        if (!buffer) try { buffer = std::make_unique<GpuBuf>(bytes); } catch (const OutOfVram&) { return f.ram->p; }
        if (held != i) { copy(buffer->p, f.ram->p, bytes); held = i; }
        return buffer->p;
    }

    void finish(const std::function<bool(const std::function<void(GpuBuf&)>&)>& give) {
        const size_t n = std::exchange(count, 0);
        const int reach = reachOf(n);
        std::vector<float> m;
        if (n >= kFewest) {
            m = mask(n);
            if (!masks || masks->bytes < m.size() * sizeof(float)) { masks.reset(); masks.emplace(m.size() * sizeof(float)); }
            copy(masks->p, m.data(), m.size() * sizeof(float));
            const size_t wide = size_t(2 * reach + 1);
            if (!table || table->bytes < wide * sizeof(void*)) { table.reset(); table.emplace(wide * sizeof(void*)); }
            if (window.size() < wide) window.resize(wide);
            for (auto& [held, buffer] : window) held = SIZE_MAX;
            wait();
        }
        for (size_t i = 0; i < n; ++i) {
            const int r = std::min({reach, int(i), int(n - 1 - i)});
            const bool calm = m.empty() || r < 1 || *std::max_element(&m[i * boxes], &m[i * boxes] + boxes) < .02f;
            const bool more = give([&](GpuBuf& out) {
                if (out.bytes != bytes) throw std::invalid_argument("Ukuran frame tidak cocok dengan peredam.");
                copy(out.p, frames[i]->gpu ? frames[i]->gpu->p : frames[i]->ram->p, bytes);
                std::vector<const void*> around;
                if (!calm) {
                    for (size_t j = i - size_t(r); j <= i + size_t(r); ++j) around.push_back(onGpu(j));
                    copy(table->p, around.data(), around.size() * sizeof(void*));
                    launch(kernels.blend, dim3(unsigned(columns) * 3, unsigned(rows)), dim3(kBox, kBox / 2), stream.s, table->p, r, static_cast<const float*>(masks->p) + i * boxes, w, h, columns, rows, out.p);
                }
                wait();
            });
            if (!more) return;
        }
    }
};

Softener::Softener(int width, int height, bool fullRange, size_t gpuBytes) {
    if (width < 2 || height < 2 || width % 2 || height % 2) throw std::invalid_argument("Ukuran gambar harus genap.");
    impl_ = std::make_unique<Impl>(width, height, fullRange, gpuBytes);
}
Softener::~Softener() = default;
size_t Softener::frameBytes() const { return impl_->bytes; }
void Softener::add(const GpuBuf& nv12) { impl_->add(nv12); }
void Softener::finish(const std::function<bool(const std::function<void(GpuBuf&)>&)>& give) { impl_->finish(give); }
