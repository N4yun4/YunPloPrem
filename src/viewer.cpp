#include "viewer.h"

#include "picture.h"
#include "player.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {
constexpr double kSettle = .3;   // detik klip selesai dipilih sebelum pembacanya dibuka
constexpr double kIdle = 45;     // detik tanpa dipakai sebelum pembacanya ditutup
double since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }
}  // namespace

struct Viewer::Impl {
    ID3D11Device* device;
    ID3D11DeviceContext* context;
    fs::path cli;
    Watched now;

    struct Side {
        std::unique_ptr<Player> player;
        Picture11 picture;
        int64_t shown = -1;
        bool bad = false;  // tidak bisa dibuka; jangan dicoba terus
        Side(ID3D11Device* d, ID3D11DeviceContext* c) : picture(d, c) {}
        void close() { player.reset(); }
        void clear() { close(); picture.clear(); shown = -1; bad = false; }
        double fps() const { return double(player->frames()) / std::max(1e-6, player->time(player->frames())); }
        int64_t pick(double t, int64_t stride) const { const int64_t f = player->at(t); return f - f % stride; }
        bool ready() { return player && player->ready(); }
    } a, b;
    ShareView feed;
    Picture11 feedPicture;
    std::string feedName, trouble;
    int64_t feedShown = -1;

    double t = 0, length = 0, base = 0;  // base: waktu frame pertama potongan
    std::optional<double> next, queued;  // yang sedang ditunggu gambarnya, dan permintaan sesudahnya
    bool playing = false, wanted = false;
    int64_t count = 0;                   // jumlah frame hasil atau asli
    Clock::time_point chosen = Clock::now(), used = chosen, ticked = chosen, fed = chosen;  // fed: render klip ini mulai

    Impl(ID3D11Device* d, ID3D11DeviceContext* c, fs::path p) : device(d), context(c), cli(std::move(p)), a(d, c), b(d, c), feedPicture(d, c) {}

    double position() const { return queued ? *queued : next ? *next : t; }
    bool inside(double at) const { return at >= base - 1e-6 && (now.to <= 0 || at < now.to - 1e-6); }
    double end() const { return now.to > 0 && t < now.to ? now.to : length; }

    void touch() { used = Clock::now(); wanted = true; }

    void open() {
        std::error_code e;
        if (!a.player) { a.player = std::make_unique<Player>(cli, now.clip); trouble.clear(); if (!next) next = t; }
        if (!b.player && !b.bad && !now.result.empty()) b.bad = !fs::exists(now.result, e);
        if (!b.player && !b.bad && !now.result.empty()) { b.player = std::make_unique<Player>(cli, now.result); if (!next) next = t; }
    }
};

Viewer::Viewer(ID3D11Device* d, ID3D11DeviceContext* c, fs::path cli) : impl_(std::make_unique<Impl>(d, c, std::move(cli))) {}
Viewer::~Viewer() = default;

void Viewer::show(const Watched& w) {
    Impl& m = *impl_;
    if (w == m.now) return;
    const Watched old = std::exchange(m.now, w);
    m.base = w.from;
    if (w.live != old.live) { m.feed.close(); m.feedName.clear(); m.feedShown = -1; m.feedPicture.clear(); m.fed = Clock::now(); }
    if (w.id != old.id || w.clip != old.clip) {
        m.a.clear();
        m.b.clear();
        m.trouble.clear();
        m.t = w.from;
        m.length = 0;
        m.count = 0;
        m.next.reset();
        m.queued.reset();
        m.playing = m.wanted = false;
        m.chosen = m.used = Clock::now();
    } else {
        if (w.result != old.result) { m.b.clear(); m.count = 0; m.chosen = Clock::now(); m.used = m.chosen; }
        if (!m.next && m.a.player) m.next = m.t;
    }
}

bool Viewer::poll() {
    Impl& m = *impl_;
    const double dt = std::min(.1, since(m.ticked));
    m.ticked = Clock::now();
    if (!m.now.id) return false;
    bool changed = false;

    if (!m.now.live.empty()) {
        if (m.feedName != m.now.live) { m.feedName = m.now.live; m.feed.open(m.feedName); }
        if (m.feed) if (const int64_t f = m.feed.newest(); f > m.feedShown && m.feedPicture.set(m.feed.head(), shown, [&](uint8_t* to) { return m.feed.copy(f, to); })) { m.feedShown = f; changed = true; }
    }

    if (m.playing) m.used = Clock::now();
    if ((m.a.player || m.b.player) && !m.playing && !m.next && since(m.used) > kIdle) { release(); return changed; }
    if (!m.a.player && !m.trouble.empty()) return changed;
    if (m.wanted || (!m.now.result.empty() && m.now.live.empty() && !(m.a.player && (m.b.player || m.b.bad)) && since(m.chosen) > kSettle && since(m.used) < kIdle)) {
        m.wanted = false;
        try { m.open(); } catch (const std::exception& e) { m.trouble = e.what(); return true; }
    }
    if (!m.a.player) return changed;
    if (!m.a.ready()) {
        if (m.a.player->problem().empty()) return changed;
        m.trouble = m.a.player->problem();
        m.a.close();
        m.b.close();
        m.playing = false;
        return true;
    }
    if (m.b.player && !m.b.ready()) {
        if (m.b.player->problem().empty()) return changed;
        m.b.close();  // hasilnya dihapus atau rusak: tinggal aslinya
        m.b.bad = true;
    }
    const bool both = m.b.player != nullptr;
    if (const double all = m.a.player->time(m.a.player->frames()); all != m.length) { m.length = all; changed = true; }
    {
        int64_t f = m.a.player->at(m.now.from);
        if (m.a.player->time(f) < m.now.from - 1e-4) ++f;  // seperti VideoIn::open
        m.base = m.a.player->time(f);
    }
    m.count = both ? m.b.player->frames() : m.a.player->frames();

    if (!m.next && m.queued) m.next = std::exchange(m.queued, std::nullopt);
    if (!m.next) {
        if (!m.playing) return changed;
        double to = m.t + dt * rate;
        if (to >= m.end()) {
            if (loop) to = m.base;
            else { m.playing = false; return true; }
        }
        m.next = to;
    }

    // Kedua gambar diganti bersamaan. Kalau salah satunya belum siap, jam putarnya menunggu.
    const double to = std::clamp(*m.next > m.now.from - 1e-6 && *m.next < m.base ? m.base : *m.next, 0., std::max(0., m.length - 1e-4));
    auto stride = [&](const Impl::Side& s, double stretch) { return m.playing ? std::max<int64_t>(1, int64_t(rate * stretch * s.fps() / refresh + .01)) : 1; };
    const int64_t sa = stride(m.a, 1), fa = m.a.pick(to, sa);
    m.a.player->want(fa, sa);
    bool ok = fa == m.a.shown || m.a.player->has(fa);
    int64_t fb = -1;
    if (both && m.inside(to)) {
        const int64_t sb = stride(m.b, m.now.stretch);
        fb = m.b.pick((to - m.base) * m.now.stretch, sb);
        m.b.player->want(fb, sb);
        ok &= fb == m.b.shown || m.b.player->has(fb);
    }
    if (!ok) return changed;
    auto put = [&](Impl::Side& s, int64_t f) {
        if (f == s.shown) return true;
        if (!s.picture.set(s.player->head(), shown, [&](uint8_t* p) { return s.player->copy(f, p); })) return false;
        s.shown = f;
        changed = true;
        return true;
    };
    if (!put(m.a, fa) || (fb >= 0 && !put(m.b, fb))) return changed;
    if (both && fb < 0 && m.b.shown >= 0) { m.b.picture.clear(); m.b.shown = -1; changed = true; }  // di luar potongan
    changed |= m.t != to;
    m.t = to;
    m.next.reset();
    return changed;
}

int Viewer::wait() const {
    const Impl& m = *impl_;
    if (!m.now.id) return -1;
    if (m.playing) return 2;
    if (m.wanted || m.next || m.queued) return m.a.player || m.wanted ? 4 : -1;
    if (!m.now.live.empty()) return 100;
    if (m.a.player && (m.b.player || m.b.bad || m.now.result.empty())) return 1000;
    return !m.now.result.empty() && m.trouble.empty() && since(m.used) < kIdle ? 50 : -1;
}

void Viewer::release() {
    impl_->a.close();
    impl_->b.close();
    impl_->next.reset();
    impl_->queued.reset();
    impl_->playing = false;
}

void Viewer::play(bool on) {
    Impl& m = *impl_;
    if (!m.now.id || (on && !m.trouble.empty())) return;
    m.touch();
    if (on && m.length && m.t >= m.end() - 1e-3) m.next = m.now.from;
    m.playing = on;
    if (!on && !m.next) m.next = m.t;  // saat diam frame-nya tepat, bukan kelipatan langkah
}
bool Viewer::playing() const { return impl_->playing; }

void Viewer::go(double t) {
    Impl& m = *impl_;
    if (!m.now.id || !m.trouble.empty()) return;
    m.touch();
    t = std::max(0., m.length ? std::min(t, m.length - 1e-4) : t);
    // Selama menggeser, satu permintaan diselesaikan dulu; kalau tidak, tidak ada gambar yang sempat jadi.
    if (m.next) m.queued = t; else m.next = t;
}

void Viewer::replay() { go(impl_->now.from); play(true); }

void Viewer::step(int n) {
    Impl& m = *impl_;
    if (!m.now.id) return;
    play(false);
    const Impl::Side& s = m.b.player ? m.b : m.a;
    if (!s.player || !m.length) return;
    const bool result = m.b.player != nullptr;
    const double from = result ? m.base : 0, stretch = result ? m.now.stretch : 1, at = m.position();
    const int64_t f = s.player->at(std::max(0., at - from) * stretch) + n;
    go(from + s.player->time(std::clamp<int64_t>(f, 0, s.player->frames() - 1)) / stretch);
}

uint64_t Viewer::before() const { return uint64_t(impl_->a.picture.view()); }
uint64_t Viewer::after() const { return uint64_t(impl_->b.picture.view()); }
uint64_t Viewer::live() const { return impl_->now.live.empty() ? 0 : uint64_t(impl_->feedPicture.view()); }
float Viewer::aspect() const { return before() ? impl_->a.picture.aspect() : impl_->feedPicture.aspect(); }
double Viewer::time() const { return impl_->position(); }
double Viewer::start() const { return impl_->base; }
double Viewer::still() const {
    const Impl& m = *impl_;
    return m.a.player && m.length ? m.a.player->time(m.a.player->at(m.position())) : m.position();
}
double Viewer::duration() const { return impl_->length; }
int64_t Viewer::frame() const { return impl_->b.shown >= 0 ? impl_->b.shown : impl_->a.shown; }
int64_t Viewer::frames() const { return impl_->count; }
bool Viewer::watching() const { return impl_->playing || (impl_->a.player && impl_->used > impl_->fed && since(impl_->used) < 5); }
bool Viewer::settled() const { return impl_->a.shown >= 0 && !impl_->wanted && !impl_->next && !impl_->queued; }
bool Viewer::opening() const { return impl_->a.player && impl_->a.shown < 0 && impl_->trouble.empty(); }
const std::string& Viewer::problem() const { return impl_->trouble; }
