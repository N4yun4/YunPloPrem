// Uji cut di tiga klip asli. test_cut.exe [amv|hsin|jing] [angka]; "angka" juga mencetak nomor cut yang ditemukan.
// Butuh GPU. Bagian-bagiannya boleh berjalan bersamaan.
#include "../src/rife_engine.h"
#include "../src/timeline.h"
#include "uji.h"

#include <algorithm>
#include <format>
#include <sstream>

static std::vector<int64_t> marked(const char* file) {
    std::ifstream f(file);
    if (!f) throw std::runtime_error(std::string("tidak ada: ") + file);
    std::vector<int64_t> v;
    for (std::string line; std::getline(f, line);) {
        if (line.starts_with('#')) continue;
        std::istringstream s(line);
        for (int64_t n; s >> n;) v.push_back(n);
    }
    return v;
}

static void clip(const char* name, const char* file, const std::vector<int64_t>& want, bool print) {
    const auto in = VideoIn::open(std::filesystem::path("data/klip") / file);
    const auto& i = in->info();
    const auto engine = RifeEngine::create("models/onnx-campur-garis", "models/cache/cpp", {i.width, i.height, i.bits, i.color});
    Timeline line({outputFps(i.fps, 480)});
    int64_t frames = 0, made = 0, total = 0, held = 0;
    std::vector<Step> all;
    auto take = [&] {
        for (const auto& s : line.drain()) { ++total; made += s.a != s.b; all.push_back(s); }
        held = std::max(held, int64_t(line.needed().size()));
    };
    while (const auto f = in->next()) { line.push(f->index, f->time, f->duration, engine->small(*f)); ++frames; take(); }
    line.finish();
    take();
    const auto& got = line.cuts();
    const auto found = std::count_if(want.begin(), want.end(), [&](int64_t c) { return std::binary_search(got.begin(), got.end(), c); });
    const auto mixed = std::count_if(all.begin(), all.end(), [&](const Step& s) {
        return std::any_of(want.begin(), want.end(), [&](int64_t c) { return s.a < c && s.b >= c; });
    });
    std::cout << std::format("       {}: {} frame -> {} ({} dari AI), {} titik cut atau flash\n", name, frames, total, made, got.size());
    if (print) { for (const auto c : got) std::cout << ' ' << c; std::cout << std::endl; }
    check(total == std::llround(i.duration * double(outputFps(i.fps, 480).num) / double(outputFps(i.fps, 480).den)), std::string(name) + ": jumlah frame tepat");
    check(held <= Timeline::kKept, std::format("{}: paling banyak {} gambar disimpan ({})", name, Timeline::kKept, held));
    if (!want.empty()) check(found == int64_t(want.size()) && !mixed, std::format("{}: {} dari {} cut tertangkap, {} frame campuran", name, found, want.size(), mixed));
}

int main(int argc, char** argv) try {
    const std::string part = argc > 1 ? argv[1] : "";
    const bool print = argc > 2;
    pickGpu();
    if (part.empty() || part == "amv") clip("amv", "video_v12.mp4", marked("data/cut_v12.txt"), print);
    if (part.empty() || part == "hsin") clip("hsin", "h4_131_D_24m50_8s.mp4", {}, print);
    if (part.empty() || part == "jing") clip("jing", "mines jing.mp4", {}, print);
    return verdict();
} catch (const std::exception& e) {
    std::cout << "GAGAL  " << e.what() << std::endl;
    return 1;
}
