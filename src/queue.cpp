#include "queue.h"

#include "paths.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <fstream>
#include <map>
#include <stdexcept>
#include <thread>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlwapi.h>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

constexpr char kHead[] = "yunploprem-antrean\t1";
constexpr double kFullHd = 1920. * 1080;
constexpr double kFrameBytes = 25000;  // 1080p H.264, perkiraan awal

std::string utf8(const fs::path& p) { const auto u = p.u8string(); return {u.begin(), u.end()}; }
fs::path pathOf(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

template <class T>
T number(const std::string& s) {
    T v{};
    const auto [end, e] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (e != std::errc() || end != s.data() + s.size()) throw std::runtime_error("angka salah");
    return v;
}

std::vector<std::string> fields(const std::string& line) {
    std::vector<std::string> f(1);
    for (const char c : line) if (c == '\t') f.emplace_back(); else f.back() += c;
    return f;
}

std::string clean(std::string s) {
    for (char& c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

// Hanya untuk berkas yang dibuat mesin kita. Berkasnya bisa terkunci sebentar setelah prosesnya mati.
void dropPart(fs::path& part) {
    if (part.extension() == L".part") {
        std::error_code e;
        for (int i = 0; i < 20 && !fs::remove(longPath(part), e) && e; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    part.clear();
}

}  // namespace

std::vector<std::wstring> argumentsOf(const fs::path& source, const JobSettings& s, double from, double to) {
    static const wchar_t* const engines[] = {L"high", L"medium", L"rife"};
    static const wchar_t* const codecs[] = {L"h264", L"hevc", L"av1"};
    static const wchar_t* const cuts[] = {L"mati", L"rendah", L"sedang", L"tinggi"};
    std::vector<std::wstring> a{source.wstring(), L"--target", std::to_wstring(s.target), L"--simpan", s.slowmo ? L"slowmo" : L"asli", L"--codec", codecs[int(s.codec)],
                                L"--mesin", engines[int(s.engine)], L"--duplikat", s.dedupe ? L"ya" : L"tidak", L"--irama", s.even ? L"ya" : L"tidak", L"--diam", std::to_wstring(s.maxGap),
                                L"--cut", cuts[int(s.cut)], L"--suara", s.audio ? L"ya" : L"tidak", L"--batas-mb", std::format(L"{}", s.limitMB)};
    if (from > 0) a.insert(a.end(), {L"--start", std::format(L"{:.6f}", from)});
    if (to > 0) a.insert(a.end(), {L"--seconds", std::format(L"{:.6f}", to - from)});
    if (!s.folder.empty()) a.insert(a.end(), {L"--out", (s.folder / (source.stem().wstring() + outputTail(s.target, s.slowmo) + L".mp4")).wstring()});
    a.push_back(L"--untuk-aplikasi");
    return a;
}

// Batas ukuran untuk `part` detik dari `all` detik yang lajunya sama. Encoder menyisihkan penyangga, yang di potongan pendek terasa besar.
static double shareOf(double limitMB, double part, double all) { return part < all ? limitMB * (part + kRateBuffer) / (all + kRateBuffer) : limitMB; }

struct JobQueue::Impl {
    fs::path folder, cli;
    std::vector<Job> jobs;
    std::string notice, said, live;
    Clock::time_point saidAt;
    GpuUse gpu;
    int64_t keep = 0;
    bool roomAsked = false;          // sudah dijeda sekali karena ruang; pengguna boleh tetap melanjutkan
    Clock::time_point begun, roomChecked;
    double worked = 0;               // perkiraan detik klip yang sudah selesai sejak start()
    std::unique_ptr<Worker> worker;
    int current = 0, next = 1;
    std::map<int, Trial> trials;
    std::unique_ptr<Worker> tester;
    int testing = 0, trialFile = 0;
    Clock::time_point trialBegun, trialMoving;
    std::vector<fs::path> trash;     // berkas uji yang belum terhapus karena masih dibuka pratinjau
    bool going = false, paused = false, everPaused = false;
    std::deque<std::pair<Clock::time_point, int64_t>> marks;   // (waktu, frame) 5 detik terakhir
    // Megapiksel hasil per detik menurut mesin: mulai dari tebakan kasar, lalu yang terakhir terjadi di PC ini.
    double speed[3] = {50, 250, 100};

    fs::path temp() const { return fs::absolute(folder) / "uji"; }

    void sweep() { std::erase_if(trash, [](const fs::path& p) { std::error_code e; fs::remove(p, e); return !fs::exists(p, e); }); }

    void dropTrial(int id) {
        const auto i = trials.find(id);
        if (i == trials.end()) return;
        if (id == testing) { tester->kill(); tester.reset(); testing = 0; }
        fs::path part = i->second.out;
        trash.push_back(i->second.out);
        trash.push_back(part += L".part");
        trials.erase(i);
        sweep();
    }

    static double opening(EngineKind k) { return k == EngineKind::VfgHigh ? 2 : 1; }  // detik membuka mesin, perkiraan

    bool pollTrial() {  // true: ada yang berubah
        if (!tester) return false;
        Trial& t = trials.at(testing);
        const auto events = tester->events();
        for (const Event& e : events) {
            try {
                const std::string& kind = e[0];
                if (kind == "klip" && e.size() == 7) {  // juga saat diulang dengan mesin lain
                    t.fps = number<double>(e[6]);
                    t.originals.clear();
                    t.steps.clear();
                    t.done = 0;
                }
                else if (kind == "catatan" && e.size() == 2) t.notes.push_back(e[1]);
                else if (kind == "asli" && e.size() == 3) t.originals.push_back({number<double>(e[1]), number<int>(e[2]) != 0});
                else if (kind == "langkah" && e.size() == 4) t.steps.push_back({number<int64_t>(e[1]), number<int64_t>(e[2]), number<float>(e[3])});
                else if (kind == "maju" && e.size() == 3) {
                    if (!t.done) trialMoving = Clock::now();
                    t.done = number<int64_t>(e[1]);
                    t.total = number<int64_t>(e[2]);
                }
                else if (kind == "hasil" && e.size() == 4) {
                    t.state = JobState::Done;
                    t.out = pathOf(e[1]);
                    t.done = t.total;
                    Job& j = *find(testing);
                    if (t.total) j.bytesPerFrame = number<double>(e[2]) / double(t.total);
                    if (const double took = number<double>(e[3]); took > 1 && t.total >= 480) speed[int(j.set.engine)] = double(t.total) * j.width * j.height / 1e6 / took;
                    save();
                }
                else if (kind == "gagal" && e.size() == 2) { t.state = JobState::Failed; t.message = e[1]; }
            } catch (const std::exception&) {}  // baris yang tidak dikenal diabaikan
        }
        if (!tester->ended()) return !events.empty();
        if (t.state == JobState::Running) {
            t.state = JobState::Failed;
            t.message = std::format("Mesin render berhenti mendadak (kode {:#x}). Coba lagi; kalau terjadi lagi, perbarui driver NVIDIA.", unsigned(tester->exitCode()));
        }
        tester.reset();
        return true;
    }

    fs::path file() const { return folder / "antrean.txt"; }

    Job* find(int id) {
        const auto i = std::find_if(jobs.begin(), jobs.end(), [&](const Job& j) { return j.id == id; });
        return i == jobs.end() ? nullptr : &*i;
    }

    void load() {
        std::ifstream in(file(), std::ios::binary);
        if (!in) return;
        try {
            std::string line;
            if (!std::getline(in, line) || line != kHead) throw std::runtime_error("kepala");
            while (std::getline(in, line)) {
                const auto f = fields(line);
                if (f[0] == "laju" && f.size() == 3) {
                    const int engine = number<int>(f[1]);
                    const double v = number<double>(f[2]);
                    if (engine >= 0 && engine < 3 && v > 0) speed[engine] = v;
                    continue;
                }
                if (f[0] != "klip" || (f.size() != 24 && f.size() != 27 && f.size() != 28)) throw std::runtime_error("isi");
                size_t at = 1;
                auto text = [&] { return f[at++]; };
                auto whole = [&](int lo, int hi) { const int v = number<int>(f[at++]); if (v < lo || v > hi) throw std::runtime_error("nilai"); return v; };
                auto real = [&] { const double v = number<double>(f[at++]); if (!std::isfinite(v) || v < 0) throw std::runtime_error("nilai"); return v; };
                Job j;
                j.id = whole(1, INT_MAX - 1);
                j.state = JobState(whole(0, 5));
                j.source = pathOf(text());
                j.set.amv = whole(0, 1);
                j.set.target = whole(24, 960);
                j.set.engine = EngineKind(whole(0, 2));
                j.set.slowmo = whole(0, 1);
                j.set.codec = Codec(whole(0, 2));
                j.set.dedupe = whole(0, 1);
                j.set.maxGap = whole(1, 5);
                j.set.cut = CutLevel(whole(0, 3));
                j.set.limitMB = real();
                j.set.folder = pathOf(text());
                j.message = text();
                j.out = pathOf(text());
                j.part = pathOf(text());
                j.bytes = number<int64_t>(text());
                j.total = number<int64_t>(text());
                j.width = whole(0, 1 << 16);
                j.height = whole(0, 1 << 16);
                j.fps = real();
                j.seconds = real();
                j.bytesPerFrame = real();
                if (f.size() >= 27) { j.from = real(); j.to = real(); j.set.audio = whole(0, 1); }  // ditambahkan di v0.3.0
                if (f.size() == 28) j.set.even = whole(0, 1);  // v0.4.0
                if (j.to > 0 && j.to <= j.from) throw std::runtime_error("potongan");
                if (j.source.empty() || find(j.id)) throw std::runtime_error("klip");
                next = std::max(next, j.id + 1);
                jobs.push_back(std::move(j));
            }
        } catch (const std::exception&) {
            in.close();
            jobs.clear();
            next = 1;
            fs::path aside;
            for (int i = 1; fs::exists(aside = folder / std::format("antrean-rusak-{}.txt", i)); ++i) {}
            std::error_code e;
            fs::rename(file(), aside, e);
            notice = "Antrean sebelumnya tidak bisa dibaca. Berkasnya disimpan sebagai " + utf8(aside.filename()) + ".";
            return;
        }
        in.close();  // selama terbuka, berkasnya tidak bisa diganti
        for (Job& j : jobs) {
            if (j.state == JobState::Running || j.state == JobState::Paused) { j.state = JobState::Waiting; j.total = 0; }
            if (j.state == JobState::Done) j.done = j.total;
            dropPart(j.part);
        }
        if (!jobs.empty()) save();
    }

    void save() {
        std::error_code e;
        fs::create_directories(folder, e);
        const fs::path fresh = folder / "antrean.baru";
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out << kHead << '\n';
        for (int i = 0; i < 3; ++i) out << std::format("laju\t{}\t{}\n", i, speed[i]);
        for (const Job& j : jobs) {
            const JobSettings& s = j.set;
            out << std::format("klip\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n", j.id, int(j.state), utf8(j.source), int(s.amv), s.target, int(s.engine),
                               int(s.slowmo), int(s.codec), int(s.dedupe), s.maxGap, int(s.cut), s.limitMB, utf8(s.folder), clean(j.message), utf8(j.out), utf8(j.part), j.bytes, j.total,
                               j.width, j.height, j.fps, j.seconds, j.bytesPerFrame, j.from, j.to, int(s.audio), int(s.even));
        }
        out.close();
        if (out) fs::rename(fresh, file(), e);
        if (!out || e) notice = "Antrean tidak bisa disimpan. Periksa ruang disk dan izin folder " + utf8(folder) + ".";
    }

    static void reset(Job& j) {
        j.state = JobState::Waiting;
        j.done = j.total = j.bytes = 0;
        j.message.clear();
        j.notes.clear();
        j.out.clear();
    }

    void launch() {  // klip berikutnya yang menunggu
        worker.reset();
        current = 0;
        marks.clear();
        live.clear();
        gpu = {};
        paused = everPaused = roomAsked = false;
        while (going) {
            const auto i = std::find_if(jobs.begin(), jobs.end(), [](const Job& j) { return j.state == JobState::Waiting; });
            if (i == jobs.end()) { going = false; break; }
            reset(*i);
            try {
                worker = std::make_unique<Worker>(cli, argumentsOf(i->source, i->set, i->from, i->to));
                current = i->id;
                begun = Clock::now();
                i->state = JobState::Running;
                break;
            } catch (const std::exception& e) {
                i->state = JobState::Failed;
                i->message = e.what();
            }
        }
        save();
    }

    void take(Job& j, const Event& e) {
        const std::string& kind = e[0];
        if (kind == "tulis" && e.size() == 2) { j.part = pathOf(e[1]); save(); }
        else if (kind == "klip" && e.size() == 7) {
            j.width = number<int>(e[1]); j.height = number<int>(e[2]); j.fps = number<double>(e[3]);
            if (!j.from && !j.to) j.seconds = number<double>(e[4]);  // untuk potongan, ini panjang potongannya
        }
        else if (kind == "catatan" && e.size() == 2) j.notes.push_back(e[1]);
        else if (kind == "gambar" && e.size() == 2) live = e[1];
        else if (kind == "gpu" && e.size() == 5) gpu = {number<int>(e[1]), number<int>(e[2]), number<int>(e[3]), number<int>(e[4])};
        else if (kind == "maju" && e.size() == 3) {
            j.done = number<int64_t>(e[1]);
            j.total = number<int64_t>(e[2]);
            const auto now = Clock::now();
            if (!marks.empty() && j.done < marks.back().second) marks.clear();  // diulang dengan mesin lain
            if (!paused) marks.emplace_back(now, j.done);
            while (marks.size() > 2 && now - marks.front().first > std::chrono::seconds(5)) marks.pop_front();
        }
        else if (kind == "hasil" && e.size() == 4) {
            dropTrial(j.id);
            j.state = JobState::Done;
            j.out = pathOf(e[1]);
            j.bytes = number<int64_t>(e[2]);
            j.total = j.done = std::max(j.done, j.total);
            j.part.clear();
            const double t = number<double>(e[3]);
            if (!everPaused && t > 1 && j.done >= 480) speed[int(j.set.engine)] = double(j.done) * j.width * j.height / 1e6 / t;
        }
        else if (kind == "gagal" && e.size() == 2) { j.state = JobState::Failed; j.message = e[1]; }
        else if (kind == "batal") { j.state = JobState::Cancelled; j.done = j.total = 0; }
    }

    double rate() const {
        if (marks.size() < 2) return 0;
        const double t = std::chrono::duration<double>(marks.back().first - marks.front().first).count();
        return t > .3 ? double(marks.back().second - marks.front().second) / t : 0;
    }

    static double framesOf(const Job& j) { return j.length() * j.set.target; }
    double work(const Job& j) const { return framesOf(j) * j.width * j.height / 1e6 / speed[int(j.set.engine)]; }

    bool watchRoom(const Job& j) {  // true: baru saja dijeda
        if (!keep || roomAsked || paused || j.part.empty() || Clock::now() - roomChecked < std::chrono::seconds(1)) return false;
        roomChecked = Clock::now();
        std::error_code e;
        const auto room = fs::space(longPath(j.part.parent_path()), e);
        if (e || int64_t(room.available) >= keep) return false;
        roomAsked = true;
        hold();
        notice = std::format("Dijeda: ruang di {} tinggal {:.1f} GB. Kosongkan ruang, lalu lanjutkan.", utf8(j.part.root_path()), double(room.available) / 1e9);
        return true;
    }

    void hold() {
        worker->send("jeda");
        paused = everPaused = true;
        marks.clear();
        if (Job* j = find(current); j && j->state == JobState::Running) j->state = JobState::Paused;
    }
};

JobQueue::JobQueue(fs::path folder, fs::path cli) : impl_(std::make_unique<Impl>()) {
    impl_->folder = std::move(folder);
    impl_->cli = std::move(cli);
    impl_->load();
    std::error_code e;
    for (const auto& f : fs::directory_iterator(impl_->temp(), e)) if (f.is_regular_file(e)) impl_->trash.push_back(f.path());  // sisa sebelum ini
    impl_->sweep();
}

JobQueue::~JobQueue() {
    while (!impl_->trials.empty()) impl_->dropTrial(impl_->trials.begin()->first);
    if (!impl_->worker) return;
    impl_->worker.reset();  // membatalkan dan menunggu
    if (Job* j = impl_->find(impl_->current)) { Impl::reset(*j); dropPart(j->part); }
    impl_->save();
}

int JobQueue::add(const fs::path& p, const JobSettings& s) {
    Job j;
    j.id = impl_->next++;
    j.source = p;
    j.set = s;
    impl_->jobs.push_back(std::move(j));
    impl_->save();
    return impl_->jobs.back().id;
}

bool JobQueue::remove(int id) {
    if (id == impl_->current || !impl_->find(id)) return false;
    impl_->dropTrial(id);
    std::erase_if(impl_->jobs, [&](const Job& j) { return j.id == id; });
    impl_->save();
    return true;
}

bool JobQueue::move(int id, int to) {
    auto& v = impl_->jobs;
    const Job* j = impl_->find(id);
    if (!j || id == impl_->current || to < 0 || to >= int(v.size())) return false;
    if (const Job* busy = impl_->find(impl_->current); busy && to <= busy - v.data()) return false;
    const auto from = v.begin() + (j - v.data()), target = v.begin() + to;
    if (from < target) std::rotate(from, from + 1, target + 1); else std::rotate(target, from, from + 1);
    impl_->save();
    return true;
}

bool JobQueue::change(int id, const JobSettings& s) {
    Job* j = impl_->find(id);
    if (!j || id == impl_->current) return false;
    if (j->set == s) return true;
    impl_->dropTrial(id);
    j->set = s;
    j->bytesPerFrame = 0;
    Impl::reset(*j);
    impl_->save();
    return true;
}

void JobQueue::describe(int id, int width, int height, double fps, double seconds) {
    if (Job* j = impl_->find(id)) { j->width = width; j->height = height; j->fps = fps; j->seconds = seconds; impl_->save(); }
}
void JobQueue::measured(int id, double b) { if (Job* j = impl_->find(id)) { j->bytesPerFrame = b; impl_->save(); } }
void JobQueue::retry(int id) { if (Job* j = impl_->find(id); j && id != impl_->current) { Impl::reset(*j); impl_->save(); } }

void JobQueue::start() { if (!impl_->worker) { stopTrial(); impl_->going = true; impl_->worked = 0; impl_->notice.clear(); impl_->launch(); } }

void JobQueue::pause() {
    if (impl_->worker && !impl_->paused) impl_->hold();
}
void JobQueue::resume() {
    if (!impl_->worker || !impl_->paused) return;
    impl_->worker->send("lanjut");
    if (impl_->roomAsked) impl_->notice.clear();
    impl_->paused = false;
    if (Job* j = impl_->find(impl_->current); j && j->state == JobState::Paused) j->state = JobState::Running;
}
void JobQueue::cancel() {
    impl_->going = false;
    if (impl_->worker) impl_->worker->send("batal");
}

bool JobQueue::poll() {
    if (!impl_->said.empty() && Clock::now() - impl_->saidAt > std::chrono::seconds(8)) {
        if (impl_->notice == impl_->said) impl_->notice.clear();
        impl_->said.clear();
    }
    if (!impl_->trash.empty()) impl_->sweep();
    bool changed = impl_->pollTrial();
    if (impl_->testing && !impl_->tester) { const int id = std::exchange(impl_->testing, 0); if (tried) tried(id); }
    if (!impl_->worker) return changed;
    Job* j = impl_->find(impl_->current);
    const auto events = impl_->worker->events();
    for (const Event& e : events) {
        try { impl_->take(*j, e); } catch (const std::exception&) {}  // baris yang tidak dikenal diabaikan
    }
    if (!impl_->worker->ended()) { const bool held = impl_->watchRoom(*j); return held || changed || !events.empty(); }
    if (j->state == JobState::Running || j->state == JobState::Paused) {
        j->state = JobState::Failed;
        j->message = std::format("Mesin render berhenti mendadak (kode {:#x}). Coba ulangi klip ini; kalau terjadi lagi, perbarui driver NVIDIA.", unsigned(impl_->worker->exitCode()));
    }
    dropPart(j->part);
    impl_->worked += impl_->work(*j);
    if (ended) ended(*j, std::chrono::duration<double>(Clock::now() - impl_->begun).count());
    impl_->launch();
    return true;
}

bool JobQueue::running() const { return impl_->worker != nullptr; }
bool JobQueue::paused() const { return impl_->paused; }
const std::vector<Job>& JobQueue::jobs() const { return impl_->jobs; }
const Job* JobQueue::find(int id) const { return impl_->find(id); }
double JobQueue::framesPerSecond() const { return impl_->rate(); }

double JobQueue::secondsOf(const Job& j) const {
    if (j.state != JobState::Waiting && j.state != JobState::Running && j.state != JobState::Paused) return 0;
    if (!j.width || j.length() <= 0) return -1;
    const double total = j.total ? double(j.total) : Impl::framesOf(j), left = std::max(0., total - double(j.done));
    if (const double now = impl_->rate(); j.id == impl_->current && now > 0) return left / now;
    return left * j.width * j.height / 1e6 / impl_->speed[int(j.set.engine)];
}

double JobQueue::secondsLeft() const {
    double sum = 0;
    bool known = false;
    for (const Job& j : impl_->jobs) if (const double s = secondsOf(j); s > 0) { sum += s; known = true; }
    return known ? sum : -1;
}

int64_t JobQueue::bytesOf(const Job& j) const {
    if (j.state == JobState::Done) return j.bytes;
    if (j.set.limitMB > 0) return std::llround(j.set.limitMB * 1e6);
    if (!j.width || j.length() <= 0) return -1;
    return std::llround(Impl::framesOf(j) * (j.bytesPerFrame > 0 ? j.bytesPerFrame : kFrameBytes * j.width * j.height / kFullHd));
}

std::string JobQueue::roomProblem() const {
    std::map<fs::path, int64_t> need;
    for (const Job& j : impl_->jobs)
        if (j.state == JobState::Waiting) need[fs::absolute(j.set.folder.empty() ? j.source : j.set.folder).root_path()] += std::max<int64_t>(0, bytesOf(j));
    for (const auto& [drive, bytes] : need) {
        std::error_code e;
        const auto room = fs::space(drive, e);
        if (!e && double(room.available) < double(bytes))
            return std::format("Ruang di {} mungkin kurang: perlu sekitar {:.1f} GB, tersisa {:.1f} GB.", utf8(drive), double(bytes) / 1e9, double(room.available) / 1e9);
    }
    return {};
}
double JobQueue::progress() const {
    double done = impl_->worked, all = done;
    for (const Job& j : impl_->jobs) {
        if (j.state == JobState::Waiting) all += impl_->work(j);
        if (j.id != impl_->current) continue;
        all += impl_->work(j);
        if (j.total) done += impl_->work(j) * double(j.done) / double(j.total);
    }
    return all > 0 ? done / all : 0;
}
const std::string& JobQueue::live() const { return impl_->live; }
GpuUse JobQueue::gpu() const { return impl_->gpu; }
void JobQueue::keepFree(int64_t bytes) { impl_->keep = bytes; }

bool JobQueue::trim(int id, double from, double to) {
    Job* j = impl_->find(id);
    if (!j || id == impl_->current || j->seconds <= 0 || j->fps <= 0) return false;
    const double least = 2 / j->fps, end = j->seconds;  // paling pendek dua frame
    from = std::clamp(from, 0., std::max(0., end - least));
    to = to <= 0 || to >= end - .25 / j->fps ? 0 : std::max(to, from + least);
    if (from == j->from && to == j->to) return true;
    impl_->dropTrial(id);
    j->from = from;
    j->to = to;
    Impl::reset(*j);
    impl_->save();
    return true;
}

int JobQueue::copy(int id) {
    const Job* from = impl_->find(id);
    if (!from) return 0;
    Job j = *from;
    j.id = impl_->next++;
    j.part.clear();  // milik klip yang asli
    Impl::reset(j);
    const int fresh = j.id;
    impl_->jobs.insert(impl_->jobs.begin() + (from - impl_->jobs.data()) + 1, std::move(j));
    impl_->save();
    return fresh;
}

bool JobQueue::hurry(int id) {
    const Job* busy = impl_->find(impl_->current);
    return move(id, busy ? int(busy - impl_->jobs.data()) + 1 : 0);
}

void JobQueue::sort() {
    auto& v = impl_->jobs;
    const Job* busy = impl_->find(impl_->current);
    std::stable_sort(v.begin() + (busy ? busy - v.data() + 1 : 0), v.end(), [](const Job& a, const Job& b) { return StrCmpLogicalW(a.source.filename().c_str(), b.source.filename().c_str()) < 0; });
    impl_->save();
}

void JobQueue::clearDone() {
    std::erase_if(impl_->jobs, [](const Job& j) { return j.state == JobState::Done; });
    impl_->save();
}

bool JobQueue::tryOut(int id, double at) {
    const Job* j = impl_->find(id);
    if (!j || impl_->worker || j->state == JobState::Done || !j->width || j->length() <= 0) return false;
    stopTrial();
    impl_->dropTrial(id);
    const double end = j->to > 0 ? j->to : j->seconds;
    Trial t;
    t.from = std::clamp(at, j->from, std::max(j->from, end - 1));
    t.to = std::min(end, t.from + 1);
    std::error_code e;
    do t.out = impl_->temp() / std::format("{}.mp4", ++impl_->trialFile); while (fs::exists(t.out, e));
    JobSettings s = j->set;
    s.folder.clear();
    const double stretch = s.slowmo ? s.target / 60. : 1;
    s.limitMB = shareOf(s.limitMB, (t.to - t.from) * stretch, j->length() * stretch);
    auto arguments = argumentsOf(j->source, s, t.from, t.to);
    arguments.insert(arguments.end(), {L"--out", t.out.wstring(), L"--langkah"});
    // Sepuluh frame sesudahnya cukup untuk tujuan gerak (paling jauh 5) dan untuk mengenali cut (4).
    // Meratakan irama melihat empat gambar unik ke depan, masing-masing paling jauh 0,17 detik.
    if (const double tail = std::min(end - t.to, s.dedupe && s.even ? 1. : 10 / std::max(1., j->fps)); tail > 1e-3) arguments.insert(arguments.end(), {L"--ekor", std::format(L"{:.6f}", tail)});
    try {
        impl_->tester = std::make_unique<Worker>(impl_->cli, arguments);
        impl_->testing = id;
        impl_->trialBegun = Clock::now();
    } catch (const std::exception& x) {
        t.state = JobState::Failed;
        t.message = x.what();
    }
    impl_->trials[id] = std::move(t);
    return true;
}
void JobQueue::stopTrial() { if (impl_->testing) impl_->dropTrial(impl_->testing); }
int JobQueue::testing() const { return impl_->testing; }
const Trial* JobQueue::trial(int id) const { const auto i = impl_->trials.find(id); return i == impl_->trials.end() ? nullptr : &i->second; }

double JobQueue::secondsToTry(const Job& j) const {
    if (!j.width || j.length() <= 0) return -1;
    const double frames = std::min(1., j.length()) * j.set.target, each = j.width * j.height / 1e6 / impl_->speed[int(j.set.engine)];
    const double open = Impl::opening(j.set.engine);
    if (j.id != impl_->testing) return open + frames * each;
    const Trial& t = impl_->trials.at(j.id);
    const auto since = [](Clock::time_point p) { return std::chrono::duration<double>(Clock::now() - p).count(); };
    if (!t.done) return std::max(0., open - since(impl_->trialBegun)) + frames * each;
    const double took = since(impl_->trialMoving), left = double(t.total - t.done);
    return t.done >= 30 && took > .5 ? left * took / double(t.done) : left * each;
}

void JobQueue::say(const std::string& s) { impl_->notice = impl_->said = s; impl_->saidAt = Clock::now(); }
const std::string& JobQueue::notice() const { return impl_->notice; }
