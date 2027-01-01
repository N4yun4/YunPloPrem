#include "serve.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <format>
#include <iostream>
#include <mutex>
#include <thread>

namespace {

struct Wish { int64_t frame = -1, stride = 1; bool operator==(const Wish&) const = default; };

struct Desk {  // permintaan terakhir dari jendela
    std::mutex m;
    std::condition_variable cv;
    Wish wish;
    bool stop = false;

    void listen() {
        std::string word;
        char c;
        for (DWORD n; ReadFile(GetStdHandle(STD_INPUT_HANDLE), &c, 1, &n, nullptr) && n;) {
            if (c != '\n') { word += c; continue; }
            long long f = 0, s = 1;
            if (word == "batal") break;
            if (sscanf_s(word.c_str(), "tuju %lld %lld", &f, &s) == 2) { { const std::lock_guard lock(m); wish = {f, std::max(1ll, s)}; } cv.notify_all(); }
            word.clear();
        }
        { const std::lock_guard lock(m); stop = true; }
        cv.notify_all();
    }
};

struct Listener {
    Desk& desk;
    std::thread t{[this] { desk.listen(); }};
    explicit Listener(Desk& d) : desk(d) {}
    ~Listener() {
        while (WaitForSingleObject(t.native_handle(), 5) == WAIT_TIMEOUT) CancelSynchronousIo(t.native_handle());
        t.join();
    }
};

void line(const char* kind, std::string s) {
    for (char& c : s) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    std::cout << kind << '\t' << s << '\n' << std::flush;
}

}  // namespace

ShareOut::ShareOut(const VideoInfo& v, const std::vector<double>& times, int slots) {
    static int count = 0;
    const int64_t bytes = int64_t(v.width) * v.height * 3 / 2 * (v.bits == 8 ? 1 : 2);
    const int64_t table = (int64_t(sizeof(ShareHead)) + int64_t(times.size()) * 8 + 63) & ~63ll, data = (table + int64_t(sizeof(ShareSlot)) * slots + 4095) & ~4095ll;
    const uint64_t all = uint64_t(data + bytes * slots);
    name_ = std::format("Local\\YunPloPrem-{}-{}", GetCurrentProcessId(), ++count);
    map_ = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, DWORD(all >> 32), DWORD(all), name_.c_str());
    head_ = map_ ? static_cast<ShareHead*>(MapViewOfFile(map_, FILE_MAP_ALL_ACCESS, 0, 0, 0)) : nullptr;
    if (!head_) { if (map_) CloseHandle(map_); throw std::runtime_error("Memori untuk pratinjau tidak cukup."); }
    *head_ = {ShareHead::kMagic, v.width, v.height, v.bits, v.rotation, v.color.fullRange, slots, weightsOf(v.color).r, weightsOf(v.color).b, double(v.pixel.num) / double(v.pixel.den), int64_t(times.size()) - 1, table, data, bytes};
    std::copy(times.begin(), times.end(), reinterpret_cast<double*>(head_ + 1));
    slot_ = reinterpret_cast<ShareSlot*>(reinterpret_cast<uint8_t*>(head_) + table);
    for (ShareSlot& s : *this) s.index = -1;
    // Memori yang didaftarkan disalin GPU langsung. Kalau ditolak, penyalinannya hanya lebih lambat.
    pinned_ = cudaHostRegister(reinterpret_cast<uint8_t*>(head_) + data, size_t(bytes * slots), cudaHostRegisterDefault) == cudaSuccess;
    if (!pinned_) cudaGetLastError();
}

ShareOut::~ShareOut() {
    if (pinned_ && cudaHostUnregister(reinterpret_cast<uint8_t*>(head_) + head_->data) != cudaSuccess) cudaGetLastError();
    UnmapViewOfFile(head_);
    CloseHandle(map_);
}

void ShareOut::store(ShareSlot* to, int64_t frame, const GpuBuf& nv12) {
    ++to->version;
    cuda(cudaMemcpy(reinterpret_cast<uint8_t*>(head_) + head_->data + head_->bytes * (to - slot_), nv12.p, size_t(head_->bytes), cudaMemcpyDeviceToHost), "menyalin gambar pratinjau");
    to->index = frame;
    ++to->version;
}

int serve(const std::filesystem::path& clip) try {
    Desk desk;
    const Listener listener(desk);
    const auto in = VideoIn::open(clip);
    const VideoInfo& v = in->info();
    const std::vector<double> times = in->times();
    int64_t frames = int64_t(times.size()) - 1;
    const int64_t bytes = int64_t(v.width) * v.height * 3 / 2 * (v.bits == 8 ? 1 : 2);
    const int slots = int(std::clamp<int64_t>(200'000'000 / bytes, 8, 24)), back = slots / 4, ahead = slots - 1 - back;

    ShareOut share(v, times, slots);
    line("buka", share.name());

    auto held = [&](int64_t f) { return std::any_of(share.begin(), share.end(), [&](const ShareSlot& s) { return s.index == f; }); };
    auto wanted = [&](const Wish& w, int64_t f) { const int64_t d = f - w.frame; return d % w.stride == 0 && d >= -back * w.stride && d <= ahead * w.stride; };
    auto store = [&](const Wish& w, int64_t f, const GpuFrame& from) {
        ShareSlot* to = nullptr;  // yang kosong, atau yang paling jauh dari permintaan
        int64_t most = -1;
        for (ShareSlot* s = share.begin(); s < share.end(); ++s) {
            const int64_t d = s->index < 0 ? INT64_MAX : wanted(w, s->index) ? -1 : std::abs(s->index - w.frame);
            if (d > most) { most = d; to = s; }
        }
        if (to) share.store(to, f, from.nv12);
    };

    Wish done, now;
    // Di laju 1x layar hanya memakai sebagian frame; yang lain dibaca tanpa disalin.
    in->wanted = [&](int64_t from, int64_t to) {
        for (int64_t i = from; i <= to; ++i) if ((i - now.frame) % now.stride == 0) return true;
        return false;
    };
    for (int64_t next = 0;;) {  // next: frame yang akan diberikan in->next()
        Wish w, asked;
        {
            std::unique_lock lock(desk.m);
            desk.cv.wait(lock, [&] { return desk.stop || desk.wish != done; });
            if (desk.stop) return 0;
            w = asked = desk.wish;
            done = {};  // mulai sekarang simpanan lama bisa tergusur
        }
        w.frame = std::clamp<int64_t>(w.frame, 0, frames - 1);
        now = w;
        int64_t need = -1;  // yang diminta dulu, lalu ke depan, lalu ke belakang
        for (int i = 0; i <= ahead && need < 0; ++i) if (const int64_t f = w.frame + i * w.stride; f < frames && !held(f)) need = f;
        for (int i = back; i > 0 && need < 0; --i) if (const int64_t f = w.frame - i * w.stride; f >= 0 && !held(f)) need = f;
        if (need < 0) { done = asked; continue; }
        const int64_t key = in->keyBefore(need);
        if (need < next || key > next) {
            // Frame di antara keyframe dan yang diminta tetap harus dibuka, jadi yang sebelumnya sekalian disimpan.
            next = std::max(key, need == w.frame ? std::max<int64_t>(0, need - back * w.stride) : need);
            in->seek(next);
        }
        const auto f = in->next();
        if (!f) {  // isinya lebih pendek daripada catatannya
            if (next == 0) throw std::runtime_error("Klip tidak berisi gambar.");
            share.head().frames = frames = std::min(frames, next);
            continue;
        }
        const int64_t at = std::lower_bound(times.begin(), times.end() - 1, f->time - 1e-9) - times.begin();
        for (int64_t i = std::min(next, at); i <= at; ++i) if (f->nv12.p && wanted(w, i) && !held(i)) store(w, i, *f);  // frame yang hilang diisi yang sesudahnya
        next = at + 1;
    }
} catch (const std::exception& e) {
    line("gagal", e.what());
    return 1;
}
