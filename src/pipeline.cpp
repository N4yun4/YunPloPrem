#include "pipeline.h"
#include "nvml.h"
#include "soften.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <thread>

namespace {

constexpr size_t kQueue = 8;

// Antrean terbatas antara dua thread.
template <class T>
class Queue {
public:
    bool push(T v) {  // false: dihentikan
        std::unique_lock lock(m_);
        room_.wait(lock, [&] { return stopped_ || q_.size() < kQueue; });
        if (stopped_) return false;
        q_.push_back(std::move(v));
        some_.notify_one();
        return true;
    }
    std::optional<T> pop() {  // kosong: habis atau dihentikan
        std::unique_lock lock(m_);
        some_.wait(lock, [&] { return stopped_ || closed_ || !q_.empty(); });
        if (stopped_ || q_.empty()) return {};
        T v = std::move(q_.front());
        q_.pop_front();
        room_.notify_one();
        return v;
    }
    void close() { set(closed_); }     // tidak ada isi baru
    void stop() { set(stopped_); }     // isi yang tersisa diabaikan
    bool stopped() { const std::lock_guard lock(m_); return stopped_; }

private:
    void set(bool& flag) {
        const std::lock_guard lock(m_);
        flag = true;
        room_.notify_all();
        some_.notify_all();
    }
    std::mutex m_;
    std::condition_variable room_, some_;
    std::deque<T> q_;
    bool closed_ = false, stopped_ = false;
};

using Picture = std::shared_ptr<const GpuBuf>;  // NV12 8 bit yang siap disimpan

// Memakai ulang memori GPU: mengambil dan melepasnya tiap frame menghentikan antrean GPU.
class Pool : public std::enable_shared_from_this<Pool> {
public:
    explicit Pool(size_t bytes) : bytes_(bytes) {}
    std::shared_ptr<GpuBuf> take() {
        std::unique_ptr<GpuBuf> b;
        {
            const std::lock_guard lock(m_);
            if (!free_.empty()) { b = std::move(free_.back()); free_.pop_back(); }
        }
        if (!b) b = std::make_unique<GpuBuf>(bytes_);
        return {b.release(), [pool = shared_from_this()](GpuBuf* p) {
                    const std::lock_guard lock(pool->m_);
                    pool->free_.emplace_back(p);
                }};
    }

private:
    size_t bytes_;
    std::mutex m_;
    std::vector<std::unique_ptr<GpuBuf>> free_;
};

// Mengubah langkah garis waktu menjadi gambar. Dipakai dari thread mesin saja.
class Maker {
public:
    Maker(FrameEngine& e, bool copyOriginals) : engine_(e), copy_(copyOriginals), pool_(std::make_shared<Pool>(e.nv12Bytes())) {}

    void add(std::shared_ptr<GpuFrame> f) { frames_.emplace(f->index, std::move(f)); }

    Picture make(const Step& s) {
        ready_.erase(ready_.begin(), ready_.lower_bound(s.a));
        if (s.a == s.b) return original(s.a);
        const auto a = features(s.a), b = features(s.b);
        auto out = pool_->take();
        engine_.interpolate(*a, *b, s.t, *out);
        ++made;
        return out;
    }
    // Mengisi peredam dengan satu celah, dari gambar asli a (kalau ikut) sampai sebelum b. false: dihentikan.
    bool fill(Softener& soft, std::span<const Step> gap, const std::function<bool()>& stopped) {
        for (const Step& s : gap) {
            if (stopped()) return false;  // satu celah 4K bisa lama
            soft.add(*make(s));
        }
        return true;
    }
    const std::shared_ptr<Pool>& pool() const { return pool_; }
    void keep(const std::vector<int64_t>& needed) {  // berurutan
        std::erase_if(frames_, [&](const auto& f) { return !std::binary_search(needed.begin(), needed.end(), f.first); });
    }

    int64_t made = 0;

private:
    Picture original(int64_t i) {
        const auto& f = frames_.at(i);
        if (!copy_) return Picture(f, &f->nv12);
        if (i != shown_) {  // frame yang ditahan cukup diubah sekali
            auto out = pool_->take();
            engine_.original(*f, *out);
            still_ = std::move(out);
            shown_ = i;
        }
        return still_;
    }
    std::shared_ptr<Features> features(int64_t i) {
        auto& f = ready_[i];
        if (!f) f = engine_.encode(*frames_.at(i));
        return f;
    }

    FrameEngine& engine_;
    bool copy_;
    std::shared_ptr<Pool> pool_;
    std::map<int64_t, std::shared_ptr<GpuFrame>> frames_;
    std::map<int64_t, std::shared_ptr<Features>> ready_;
    Picture still_;
    int64_t shown_ = -1;
};

// VRAM yang belum dipakai program mana pun, dalam MiB; -1 kalau tidak diketahui.
// Di Windows, cudaMemGetInfo tidak menghitung pemakaian program lain, jadi angkanya dari NVML, pustaka bawaan driver.
int64_t freeVram() {
    const auto g = gpuState();
    return g ? g->freeMiB : -1;
}

// Perkiraan kebutuhan VRAM satu mesin beserta antrean frame, dalam MiB.
int64_t needMiB(EngineKind kind, bool half, const VideoInfo& v) {
    const double mp = double(v.width) * v.height / 1e6;
    const double engine = kind == EngineKind::VfgHigh ? 1150 + 113 * mp : kind == EngineKind::VfgMedium ? 110 + 278 * mp : half ? 55 + 252 * mp : 65 + 302 * mp;
    return std::llround(engine + 90 * mp);
}

Report attempt(const RenderOptions& o, EngineKind kind, bool half, bool first, std::stop_token stop, const Watcher& watch) {
    Report r;
    const bool tail = o.tail > 0 && o.seconds > 0;
    const auto in = VideoIn::open(o.source, o.start, tail ? o.seconds + o.tail : o.seconds);
    VideoInfo v = in->info();
    if (tail) {  // akhir potongannya sendiri, seperti yang dihitung VideoIn tanpa ekor
        const auto at = in->times();
        const auto end = std::lower_bound(at.begin() + 1, at.end() - 1, at[0] + o.seconds - 1e-4);
        v.frames = end - at.begin();
        v.duration = *end;
    }
    TimelineOptions time = o.time;
    time.target = outputFps(v.fps, o.target);
    Timeline line(time);
    if (first) for (const auto& n : v.notices) watch.note(n);

    std::unique_ptr<VideoOut> out;
    if (!o.planOnly) {
        OutOptions save = o.save;
        save.fps = time.target;
        out = VideoOut::create(o.out.empty() ? outputPath(o.source, o.target, save.slowmo) : o.out, o.source, v, save, o.start, o.seconds);
        watch.writing(out->partial());
        if (first) for (const auto& n : out->notices()) watch.note(n);
    }
    if (stop.stop_requested()) throw Cancelled();

    const int64_t need = needMiB(kind, half, v);
    const int64_t available = freeVram();
    // Windows memindahkan kelebihannya ke RAM: render tetap benar, tetapi bisa beberapa kali lebih lambat.
    if (first && available >= 0 && available < need)
        watch.note(std::format("Memori kartu grafis yang bebas hanya {} MB, sebaiknya {} MB. Render bisa jauh lebih lambat; tutup game atau program edit dulu.", available, need));

    const EngineChoice choice = createEngine(o.paths, {.width = v.width, .height = v.height, .bits = v.bits, .color = v.color, .halfFlow = half}, kind);
    if (!choice.whyNotVfg.empty()) watch.note("Memakai " + choice.name + " karena VFG tidak bisa dipakai. " + choice.whyNotVfg);
    r.engine = choice.name;
    watch.begin(v, r.engine, time.target);
    if (stop.stop_requested()) throw Cancelled();

    Queue<std::shared_ptr<GpuFrame>> sources;
    struct Made { Picture picture; Softener* gap = nullptr; size_t most = 0; };  // satu gambar, atau satu celah yang belum diredam dan paling banyak diambil `most` frame
    Queue<Made> mades;
    Queue<Softener*> idle;
    Queue<Picture> pictures;
    std::mutex errorLock;
    std::exception_ptr error;
    auto halt = [&] { sources.stop(); mades.stop(); idle.stop(); pictures.stop(); };
    auto guarded = [&](auto work) {  // galat di satu thread menghentikan yang lain
        try { work(); } catch (...) {
            { const std::lock_guard lock(errorLock); if (!error) error = std::current_exception(); }
            halt();
        }
    };
    const std::stop_callback onStop(stop, halt);
    const auto begin = std::chrono::steady_clock::now();
    const int64_t total = std::llround(v.duration * double(time.target.num) / double(time.target.den));
    Maker maker(*choice.engine, v.bits != 8);
    std::vector<double> times;
    // Dua peredam bergantian: satu celah diredam dan disimpan selama celah berikutnya dibuat. Kalau memorinya sempit, satu saja.
    // Frame-nya menunggu di memori kartu grafis hanya kalau mesin dan antreannya tetap leluasa.
    constexpr int64_t kSpare = 300;  // MiB
    std::vector<std::unique_ptr<Softener>> softeners;
    if (o.soften && time.even && !o.planOnly) {
        const size_t room = size_t(std::max<int64_t>(0, available - need - kSpare)) << 20, count = room >= Softener::kMostBytes / 2 ? 2 : 1;
        for (size_t i = 0; i < count; ++i) idle.push(softeners.emplace_back(std::make_unique<Softener>(v.width, v.height, v.color.fullRange, room / count)).get());
    }
    // Banyaknya langkah mulai dari k yang diredam bersama; 0: langkah ini dibuat sendiri. Garis waktu selalu mengeluarkan satu celah sekaligus.
    auto softGap = [&](const std::vector<Step>& all, size_t k) -> size_t {
        if (softeners.empty()) return 0;
        size_t to = k + (all[k].a == all[k].b);
        if (to == all.size() || all[to].a != all[k].a || all[to].a == all[to].b) return 0;
        for (const int64_t a = all[to].a, b = all[to].b; to < all.size() && all[to].a == a && all[to].b == b; ++to) {}
        const double seconds = double(to - k) * double(time.target.den) / double(time.target.num);
        return seconds > .03 && softeners[0]->fits(to - k) ? to - k : 0;  // jarak 60 fps sudah rapat
    };
    {
        const std::jthread reader([&] { guarded([&] {
            while (auto f = in->next()) if (!sources.push(std::move(f))) return;
            sources.close();
        }); });
        const std::jthread softening([&] { guarded([&] {
            pickGpu();
            while (auto m = mades.pop()) {
                bool open = true;
                if (m->gap) {
                    m->gap->finish([&](const auto& fill) {
                        if (!m->most) return false;
                        --m->most;
                        auto p = maker.pool()->take();
                        fill(*p);
                        return open = pictures.push(std::move(p));
                    });
                    idle.push(m->gap);
                } else open = pictures.push(std::move(m->picture));
                if (!open) return;
            }
            if (!mades.stopped()) pictures.close();
        }); });
        const std::jthread writer([&] { guarded([&] {
            for (int64_t done = 0; auto p = pictures.pop();) {
                out->write(**p);
                watch.picture(**p, v);
                watch.progress(++done, total);
            }
        }); });
        guarded([&] {
            Step shown{-1, -1, 0};
            auto emit = [&] {
                const auto all = line.drain();
                size_t ready = 0;  // akhir celah yang sudah dibuat
                for (size_t k = 0; k < all.size(); ++k) {
                    const Step& s = all[k];
                    if (tail && r.frames == total) return;
                    r.repeated += r.frames && s.a == s.b && shown.a == s.a && shown.b == s.a;
                    shown = s;
                    ++r.frames;
                    watch.step(s);
                    if (o.vramMiB && need > o.vramMiB && r.frames == 40) GpuBuf(size_t(1) << 45);  // khusus uji: memori habis di tengah jalan
                    if (o.planOnly) r.made += s.a != s.b;
                    else if (k < ready) {}
                    else if (const size_t n = softGap(all, k)) {
                        // Celah yang melewati akhir potongan tetap dibuat utuh, supaya isinya sama dengan render penuh.
                        const auto soft = idle.pop();
                        if (!soft || !maker.fill(**soft, {all.data() + k, n}, [&] { return pictures.stopped(); })) return;
                        if (!mades.push({nullptr, *soft, tail ? size_t(total - r.frames + 1) : n})) return;
                        ready = k + n;
                    } else if (!mades.push({maker.make(s)})) return;
                }
                maker.keep(line.needed());
            };
            while (auto f = tail && r.frames == total ? std::nullopt : sources.pop()) {
                times.push_back((*f)->time);
                const int64_t same = line.duplicates();
                line.push((*f)->index, (*f)->time, (*f)->duration, choice.engine->small(**f));
                if ((*f)->time < v.duration - 1e-6) watch.source((*f)->time, line.duplicates() != same);
                if (!o.planOnly) maker.add(std::move(*f));
                emit();
            }
            if (sources.stopped()) return;
            line.finish();
            emit();
            mades.close();
            sources.stop();  // ekor yang belum terbaca tidak diperlukan
        });
    }
    if (error) std::rethrow_exception(error);
    if (stop.stop_requested()) throw Cancelled();
    if (out) {
        const size_t before = out->notices().size();
        r.out = out->finish();
        for (size_t i = before; i < out->notices().size(); ++i) watch.note(out->notices()[i]);
        r.made = maker.made;
    }
    r.sourceFrames = int64_t(times.size());
    r.duplicates = line.duplicates();
    for (const int64_t c : line.cuts()) r.cuts.push_back(times[size_t(c)]);
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    return r;
}

}  // namespace

Report render(const RenderOptions& o, std::stop_token stop, const Watcher& watch) {
    pickGpu();
    struct Try { EngineKind kind; bool half; const char* name; };
    std::vector<Try> tries{{o.engine, false, ""}};
    if (o.engine == EngineKind::VfgHigh) tries.push_back({EngineKind::VfgMedium, false, "NVIDIA VFG Medium"});
    tries.push_back({EngineKind::Rife, true, "RIFE dengan gerakan setengah ukuran"});
    for (size_t i = 0;; ++i) {
        try {
            return attempt(o, tries[i].kind, tries[i].half, i == 0, stop, watch);
        } catch (const OutOfVram& e) {
            if (i + 1 == tries.size()) throw std::runtime_error(std::string(e.what()) + " Tutup game atau program edit yang sedang terbuka, lalu ulangi.");
            watch.note(std::format("{} Diulang dengan {}.", e.what(), tries[i + 1].name));
        }
    }
}
