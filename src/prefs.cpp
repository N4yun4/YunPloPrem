#include "prefs.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>

namespace fs = std::filesystem;

namespace {

template <class T>
T number(const std::string& s, double lo, double hi) {
    T v{};
    const auto [end, e] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (e != std::errc() || end != s.data() + s.size() || !(double(v) >= lo && double(v) <= hi)) throw std::runtime_error("nilai");
    return v;
}

std::string write(const JobSettings& s) {
    const auto folder = s.folder.u8string();
    return std::format("{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}", int(s.amv), s.target, int(s.engine), int(s.slowmo), int(s.codec), int(s.dedupe), s.maxGap, int(s.cut), int(s.audio), s.limitMB,
                       std::string(folder.begin(), folder.end()), int(s.even));
}

JobSettings read(const std::vector<std::string>& f, size_t at) {
    if (f.size() != at + 11 && f.size() != at + 12) throw std::runtime_error("kolom");
    auto whole = [&](int lo, int hi) { return number<int>(f[at++], lo, hi); };
    JobSettings s;
    s.amv = whole(0, 1);
    s.target = whole(24, 960);
    s.engine = EngineKind(whole(0, 2));
    s.slowmo = whole(0, 1);
    s.codec = Codec(whole(0, 2));
    s.dedupe = whole(0, 1);
    s.maxGap = whole(1, 5);
    s.cut = CutLevel(whole(0, 3));
    s.audio = whole(0, 1);
    s.limitMB = number<double>(f[at++], 0, 1e6);
    s.folder = fs::path(std::u8string(f[at].begin(), f[at].end()));
    if (++at < f.size()) s.even = whole(0, 1);  // v0.4.0
    return s;
}

}  // namespace

Prefs::Prefs(fs::path file) : file_(std::move(file)) {
    if (file_.empty()) return;
    std::ifstream in(file_, std::ios::binary);
    found = in.is_open();
    for (std::string line; std::getline(in, line);) try {
        std::vector<std::string> f(1);
        for (const char c : line) if (c == '\t') f.emplace_back(); else if (c != '\r') f.back() += c;
        if (f.size() < 2) continue;
        const std::string &key = f[0], &v = f[1];
        auto flag = [&] { return number<int>(v, 0, 1) == 1; };
        if (key == "klip_baru") fresh = read(f, 1);
        else if (key == "preset" && !v.empty()) presets.push_back({v, read(f, 2)});
        else if (key == "mulai_otomatis") autoStart = flag();
        else if (key == "hapus_selesai") clearDone = flag();
        else if (key == "sisa_disk_gb") keepGB = number<int>(v, 0, 1000);
        else if (key == "pemberitahuan") notify = flag();
        else if (key == "bunyi") chime = flag();
        else if (key == "ukuran_tampilan") size = number<int>(v, 80, 200);
        else if (key == "bahasa") language = v;
        else if (key == "latar_gambar") backdrop = flag();
        else if (key == "animasi") motion = flag();
        else if (key == "putar_berulang") loop = flag();
        else if (key == "laju_putar") rate = number<double>(v, 1. / 64, 4);
        else if (key == "jendela" && f.size() == 6) {
            const int a = number<int>(f[1], -1e5, 1e5), b = number<int>(f[2], -1e5, 1e5), c = number<int>(f[3], 200, 1e5), d = number<int>(f[4], 200, 1e5), e = number<int>(f[5], 0, 1);
            x = a; y = b; w = c; h = d; maximized = e == 1;
        }
    } catch (const std::exception&) {}
}

bool Prefs::save() const {
    std::error_code e;
    fs::create_directories(file_.parent_path(), e);
    fs::path other = file_;
    other += L".baru";
    std::ofstream out(other, std::ios::binary | std::ios::trunc);
    out << "klip_baru\t" << write(fresh) << '\n';
    for (const Preset& p : presets) out << "preset\t" << p.name << '\t' << write(p.set) << '\n';
    out << std::format("mulai_otomatis\t{}\nhapus_selesai\t{}\nsisa_disk_gb\t{}\npemberitahuan\t{}\nbunyi\t{}\nukuran_tampilan\t{}\nlatar_gambar\t{}\nanimasi\t{}\nputar_berulang\t{}\nlaju_putar\t{}\n",
                       int(autoStart), int(clearDone), keepGB, int(notify), int(chime), size, int(backdrop), int(motion), int(loop), rate);
    if (!language.empty()) out << "bahasa\t" << language << '\n';
    if (w) out << std::format("jendela\t{}\t{}\t{}\t{}\t{}\n", x, y, w, h, int(maximized));
    out.close();
    if (!out) return false;
    fs::rename(other, file_, e);
    return !e;
}

void Prefs::reset() {
    Prefs clean;
    clean.file_ = file_;
    clean.presets = std::move(presets);
    clean.language = language;
    clean.x = x; clean.y = y; clean.w = w; clean.h = h; clean.maximized = maximized;
    *this = std::move(clean);
}
