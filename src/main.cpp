// yunploprem-cli.exe: mengubah satu klip menjadi 240-960 fps dari baris perintah.
// Kode keluar: 0 berhasil, 1 gagal atau dibatalkan, 2 perintah salah.
#include "nvml.h"
#include "paths.h"
#include "pipeline.h"
#include "serve.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;

namespace {

constexpr char kHelp[] = R"(Pakai: yunploprem-cli klip.mp4 [pilihan]

  --jenis mentah|amv          amv = batas 60 MB (bawaan: mentah)
  --target 480                fps hasil, 24-960
  --simpan asli|slowmo        slowmo = frame yang sama sebagai 60 fps tanpa suara
  --codec h264|hevc|av1
  --mesin high|medium|rife    high = mutu terbaik (bawaan), medium = jauh lebih cepat
  --duplikat ya|tidak         bersihkan frame kembar (bawaan: ya)
  --irama ya|tidak            ratakan gerakan yang tersendat, tanpa frame diam di jeda dan cut (bawaan: ya)
  --redam ya|tidak            haluskan tangan dan bentuk lain yang meloncat (bawaan: ya; mati kalau --irama tidak)
  --diam 4                    1-5, hanya untuk --irama tidak; diam yang lebih lama dari ini dibiarkan diam
  --cut mati|rendah|sedang|tinggi
  --suara ya|tidak            ikutkan suara klip (bawaan: ya; slow-mo selalu tanpa suara)
  --batas-mb N                ukuran berkas paling besar; 0 = tanpa batas
  --out hasil.mp4             bawaan: folder 480fps di samping klip
  --start dtk --seconds dtk   hanya sebagian klip
  --rencana                   hitung frame kembar dan cut saja, tanpa membuat video
)";

std::string utf8(const std::wstring& w) {
    const auto u = fs::path(w).u8string();
    return {u.begin(), u.end()};
}

[[noreturn]] void wrong(const std::string& why) { throw std::invalid_argument(why); }

double number(const std::string& name, const std::string& text, double lo, double hi, bool whole) {
    double v = 0;
    const auto [end, e] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (e != std::errc() || end != text.data() + text.size() || !std::isfinite(v) || v < lo || v > hi || (whole && v != std::floor(v)))
        wrong(std::format("{} harus {} {:.10g} sampai {:.10g}, bukan \"{}\".", name, whole ? "bilangan bulat" : "angka", lo, hi, text));
    return v;
}

template <class T>
T choice(const std::string& name, const std::string& text, std::initializer_list<std::pair<const char*, T>> all) {
    std::string list;
    for (const auto& [word, value] : all) {
        if (text == word) return value;
        list += (list.empty() ? "" : ", ") + std::string(word);
    }
    wrong(std::format("{} harus salah satu dari: {}. Bukan \"{}\".", name, list, text));
}

RenderOptions parse(int argc, wchar_t** argv) {
    RenderOptions o;
    bool amv = false, limited = false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring raw = argv[i];
        const std::string name = utf8(raw);
        if (!name.starts_with("--")) {
            if (!o.source.empty()) wrong("Hanya satu klip per perintah. Beri tanda kutip kalau nama klip berisi spasi.");
            o.source = raw;
            continue;
        }
        if (name == "--rencana") { o.planOnly = true; continue; }
        if (name == "--untuk-aplikasi" || name == "--langkah") continue;  // ditangani wmain
        if (i + 1 >= argc) wrong(name + " tidak dikenal atau kurang isinya.");
        const std::wstring rawValue = argv[++i];
        const std::string value = utf8(rawValue);
        if (name == "--jenis") amv = choice<bool>(name, value, {{"mentah", false}, {"amv", true}});
        else if (name == "--target") o.target = int(number(name, value, 24, 960, true));
        else if (name == "--simpan") o.save.slowmo = choice<bool>(name, value, {{"asli", false}, {"slowmo", true}});
        else if (name == "--codec") o.save.codec = choice<Codec>(name, value, {{"h264", Codec::H264}, {"hevc", Codec::Hevc}, {"av1", Codec::Av1}});
        else if (name == "--mesin") o.engine = choice<EngineKind>(name, value, {{"high", EngineKind::VfgHigh}, {"medium", EngineKind::VfgMedium}, {"rife", EngineKind::Rife}});
        else if (name == "--suara") o.save.audio = choice<bool>(name, value, {{"ya", true}, {"tidak", false}});
        else if (name == "--duplikat") o.time.dedupe = choice<bool>(name, value, {{"ya", true}, {"tidak", false}});
        else if (name == "--irama") o.time.even = choice<bool>(name, value, {{"ya", true}, {"tidak", false}});
        else if (name == "--redam") o.soften = choice<bool>(name, value, {{"ya", true}, {"tidak", false}});
        else if (name == "--diam") o.time.maxGap = int(number(name, value, 1, 5, true));
        else if (name == "--cut") o.time.cut = choice<CutLevel>(name, value, {{"mati", CutLevel::Off}, {"rendah", CutLevel::Low}, {"sedang", CutLevel::Medium}, {"tinggi", CutLevel::High}});
        else if (name == "--batas-mb") { o.save.maxBytes = std::llround(number(name, value, 0, 1'000'000, false) * 1e6); limited = true; }
        else if (name == "--out") o.out = rawValue;
        else if (name == "--start") o.start = number(name, value, 0, 1e6, false);
        else if (name == "--seconds") o.seconds = number(name, value, 0.001, 1e6, false);
        else if (name == "--ekor") o.tail = number(name, value, 0, 10, false);  // dipakai "Uji 1 detik"
        else if (name == "--uji-disk") o.save.fullAfter = int64_t(number(name, value, 1, 1e15, true));   // dua pilihan ini hanya untuk tests/uji_cli.py
        else if (name == "--uji-vram") o.vramMiB = int64_t(number(name, value, 1, 1e6, true));
        else wrong(name + " tidak dikenal.");
    }
    if (o.source.empty()) wrong("Sebutkan klip yang mau diubah.");
    if (!o.out.empty() && _wcsicmp(o.out.extension().c_str(), L".mp4")) wrong("--out harus berakhiran .mp4.");
    if (amv && !limited) o.save.maxBytes = 60'000'000;
    return o;
}

// Folder yang berisi models: folder program sendiri, atau folder di atasnya selama pengembangan.
EnginePaths pathsNearProgram() {
    std::wstring exe(32768, 0);
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size())));
    const fs::path here = fs::path(exe).parent_path(), root = fs::exists(here / "models") ? here : here.parent_path();
    return {here / "vfg", root / "models/onnx-campur-garis", root / "models/cache/cpp"};
}

std::string span(double s) {
    const auto n = std::llround(s);
    return n >= 60 ? std::format("{} mnt {} dtk", n / 60, n % 60) : std::format("{} dtk", n);
}

std::stop_source stopper;
HANDLE finished;

BOOL WINAPI onSignal(DWORD kind) {
    stopper.request_stop();
    // Kalau jendelanya ditutup, Windows mematikan program begitu fungsi ini kembali. Tunggu sampai .part terhapus.
    if (finished && kind != CTRL_C_EVENT && kind != CTRL_BREAK_EVENT) WaitForSingleObject(finished, 4500);
    return TRUE;
}

// --untuk-aplikasi: satu kejadian per baris untuk YunPloPrem.exe, dipisah tab. Perintahnya datang lewat stdin.
std::mutex lineLock;

template <class... T>
void line(const char* kind, const T&... parts) {
    std::string s = kind;
    ((s += "\t" + std::format("{}", parts)), ...);
    for (char& c : s) if (c == '\n' || c == '\r') c = ' ';
    const std::lock_guard lock(lineLock);
    std::cout << s << '\n' << std::flush;
}

struct Gate {  // menahan thread penyimpan selama dijeda; antrean di belakangnya ikut penuh dan berhenti
    std::mutex m;
    std::condition_variable_any cv;
    bool closed = false;
    void set(bool c) { { const std::lock_guard lock(m); closed = c; } cv.notify_all(); }
    void pass(std::stop_token stop) { std::unique_lock lock(m); cv.wait(lock, stop, [&] { return !closed; }); }
} gate;

void listen() {  // stdin tertutup berarti jendelanya sudah tidak ada
    std::string word;
    char c;
    for (DWORD n; ReadFile(GetStdHandle(STD_INPUT_HANDLE), &c, 1, &n, nullptr) && n;) {
        if (c == '\r') continue;
        if (c != '\n') { word += c; continue; }
        if (word == "jeda") gate.set(true);
        else if (word == "lanjut") gate.set(false);
        else if (word == "batal") break;
        word.clear();
    }
    stopper.request_stop();
}

struct Listener {
    std::thread t{listen};
    ~Listener() {  // thread-nya biasanya masih menunggu perintah berikutnya
        while (WaitForSingleObject(t.native_handle(), 5) == WAIT_TIMEOUT) CancelSynchronousIo(t.native_handle());
        t.join();
    }
};

// Satu frame klip sebagai BMP 32 bit, sisi panjang paling besar 960, sudah diputar seperti saat ditampilkan.
bool savePicture(const GpuFrame& f, const VideoInfo& v, const fs::path& to) {
    const int bytes = v.bits == 8 ? 1 : 2, pitch = v.width * bytes;
    std::vector<uint8_t> nv12(size_t(pitch) * size_t(v.height) * 3 / 2);
    cuda(cudaMemcpy(nv12.data(), f.nv12.p, nv12.size(), cudaMemcpyDeviceToHost), "menyalin gambar");
    const double wide = double(v.width) * double(v.pixel.num) / double(v.pixel.den), shrink = std::max(1., std::max(wide, double(v.height)) / 960);
    const int w = std::max(1, int(wide / shrink + 1e-6)), h = std::max(1, int(v.height / shrink)), quarter = ((v.rotation + 45) / 90) % 4;
    const int outW = (quarter % 2) ? h : w, outH = (quarter % 2) ? w : h;
    // Rata-rata satu kotak: at(x, y) membaca satu nilai 8 bit.
    auto mean = [](double x0, double x1, double y0, double y1, auto at) {
        double sum = 0;
        int n = 0;
        for (int y = int(y0); y < std::max(int(y0) + 1, int(y1)); ++y) for (int x = int(x0); x < std::max(int(x0) + 1, int(x1)); ++x) { sum += at(x, y); ++n; }
        return sum / n;
    };
    const auto [kr, kg, kb] = weightsOf(v.color);
    std::vector<uint8_t> out(size_t(outW) * size_t(outH) * 4, 255);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const double x0 = x * double(v.width) / w, x1 = (x + 1) * double(v.width) / w, y0 = y * double(v.height) / h, y1 = (y + 1) * double(v.height) / h;
        double l = mean(x0, x1, y0, y1, [&](int a, int b) { return nv12[size_t(b) * size_t(pitch) + size_t(a * bytes + bytes - 1)]; });
        double c[2];
        for (int i = 0; i < 2; ++i)
            c[i] = mean(x0 / 2, x1 / 2, y0 / 2, y1 / 2, [&](int a, int b) { return nv12[size_t(v.height + b) * size_t(pitch) + size_t((2 * a + i) * bytes + bytes - 1)]; }) - 128;
        if (!v.color.fullRange) { l = (l - 16) * 255 / 219; c[0] *= 255. / 224; c[1] *= 255. / 224; }
        const double r = l + 2 * (1 - kr) * c[1], b = l + 2 * (1 - kb) * c[0], g = (l - kr * r - kb * b) / kg;
        const int px = quarter == 0 ? x : quarter == 1 ? h - 1 - y : quarter == 2 ? w - 1 - x : y, py = quarter == 0 ? y : quarter == 1 ? x : quarter == 2 ? h - 1 - y : w - 1 - x;
        uint8_t* p = &out[(size_t(py) * size_t(outW) + size_t(px)) * 4];
        const double bgr[] = {b, g, r};
        for (int i = 0; i < 3; ++i) p[i] = uint8_t(std::clamp(std::lround(bgr[i]), 0l, 255l));
    }
    BITMAPFILEHEADER file{0x4d42, DWORD(sizeof file + sizeof(BITMAPINFOHEADER) + out.size()), 0, 0, sizeof file + sizeof(BITMAPINFOHEADER)};
    BITMAPINFOHEADER info{sizeof info, outW, -outH, 1, 32, BI_RGB, DWORD(out.size()), 0, 0, 0, 0};
    std::ofstream s(longPath(to), std::ios::binary);
    s.write(reinterpret_cast<const char*>(&file), sizeof file).write(reinterpret_cast<const char*>(&info), sizeof info).write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
    return bool(s.flush());
}

// yunploprem-cli.exe --intip klip.mp4 gambar.bmp: data klip dan satu gambarnya, tanpa merender.
int peek(const fs::path& clip, const fs::path& picture) try {
    const VideoInfo v = VideoIn::open(clip)->info();
    std::shared_ptr<GpuFrame> frame;
    for (const double at : {v.duration / 3, 0.}) if (!frame) frame = VideoIn::open(clip, at, 1)->next();
    if (!frame) throw std::runtime_error("Klip tidak berisi gambar.");
    const bool saved = savePicture(*frame, v, picture);
    line("klip", v.width, v.height, double(v.fps.num) / double(v.fps.den), v.duration, "", 0);
    if (!saved) line("catatan", "Gambar kecil tidak bisa disimpan.");  // klipnya sendiri tetap bisa dipakai
    for (const auto& n : v.notices) line("catatan", n);
    return 0;
} catch (const std::exception& e) {
    line("gagal", e.what());
    return 1;
}

int runForApp(int argc, wchar_t** argv, bool steps) try {
    const Listener listener;
    RenderOptions o = parse(argc, argv);
    o.paths = pathsNearProgram();
    std::chrono::steady_clock::time_point shown;
    Watcher w;
    w.note = [](const std::string& s) { line("catatan", s); };
    w.writing = [](const fs::path& p) { line("tulis", utf8(p.wstring())); };
    w.begin = [](const VideoInfo& v, const std::string& engine, Rational fps) {
        line("klip", v.width, v.height, double(v.fps.num) / double(v.fps.den), v.duration, engine, double(fps.num) / double(fps.den));
    };
    w.progress = [&](int64_t done, int64_t total) {
        const auto now = std::chrono::steady_clock::now();
        if (now - shown >= std::chrono::milliseconds(100) || done == total) { shown = now; line("maju", done, total); }
        gate.pass(stopper.get_token());
    };
    if (steps) {
        w.source = [](double t, bool same) { line("asli", t, int(same)); };
        w.step = [](const Step& s) { line("langkah", s.a, s.b, s.t); };
    }
    // Dua kali per detik: frame yang baru jadi untuk ditampilkan, dan keadaan GPU.
    std::unique_ptr<ShareOut> live;
    std::chrono::steady_clock::time_point pictured, asked;
    int64_t made = 0;
    w.picture = [&](const GpuBuf& nv12, const VideoInfo& v) {
        const auto now = std::chrono::steady_clock::now();
        ++made;
        if (now - pictured >= std::chrono::milliseconds(500)) {
            pictured = now;
            if (!live) {
                VideoInfo as = v;
                as.bits = 8;  // hasil selalu 8 bit
                live = std::make_unique<ShareOut>(as, std::vector<double>{0, 0}, 2);
                line("gambar", live->name());
            }
            live->store(live->begin() + made % 2, made, nv12);
        }
        if (now - asked >= std::chrono::seconds(1)) {
            asked = now;
            if (const auto g = gpuState()) line("gpu", g->load, g->usedMiB, g->totalMiB, g->celsius);
        }
    };
    const Report r = render(o, stopper.get_token(), w);
    line("hasil", utf8(r.out.wstring()), o.planOnly ? 0 : int64_t(fs::file_size(longPath(r.out))), r.seconds);
    return 0;
} catch (const Cancelled&) {
    line("batal");
    return 1;
} catch (const std::invalid_argument& e) {
    line("gagal", e.what());
    return 2;
} catch (const std::exception& e) {
    line("gagal", e.what());
    return 1;
}

int run(int argc, wchar_t** argv) try {
    if (argc == 2 && (!wcscmp(argv[1], L"--help") || !wcscmp(argv[1], L"-h"))) { std::cout << kHelp; return 0; }
    RenderOptions o = parse(argc, argv);
    o.paths = pathsNearProgram();

    DWORD mode;
    const bool live = GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
    std::chrono::steady_clock::time_point begin, shown;
    Watcher w;
    w.note = [](const std::string& s) { std::cout << "Catatan: " << s << std::endl; };
    w.begin = [&](const VideoInfo& v, const std::string& engine, Rational fps) {
        std::cout << std::format("Klip: {}x{}, {:.5g} fps{}, {:.1f} dtk\nHasil: {:.5g} fps dengan {}\n", v.width, v.height, double(v.fps.num) / double(v.fps.den),
                                 v.variableFps ? " rata-rata (tidak tetap)" : "", v.duration, double(fps.num) / double(fps.den), engine) << std::flush;
        begin = shown = std::chrono::steady_clock::now();
    };
    w.progress = [&](int64_t done, int64_t total) {
        const auto now = std::chrono::steady_clock::now();
        if (!live || (now - shown < std::chrono::milliseconds(500) && done != total)) return;
        shown = now;
        const double rate = double(done) / std::max(1e-3, std::chrono::duration<double>(now - begin).count());
        std::cout << std::format("\r{:3}%  {}/{} frame  {:.0f} frame/dtk  sisa {}      ", done * 100 / total, done, total, rate, span(double(total - done) / rate)) << std::flush;
    };

    const Report r = render(o, stopper.get_token(), w);
    if (live && !o.planOnly) std::cout << "\n";
    std::string cuts;
    for (const double c : r.cuts) cuts += std::format("{}{:.2f}", cuts.empty() ? "" : ", ", c);
    std::cout << std::format("Frame klip: {}, {} di antaranya kembar\nCut: {}{}\nFrame hasil: {}, {} di antaranya buatan AI, {} mengulang gambar sebelumnya\n", r.sourceFrames, r.duplicates, r.cuts.size(),
                             cuts.empty() ? "" : " (detik " + cuts + ")", r.frames, r.made, r.repeated);
    if (!o.planOnly)
        std::cout << std::format("Selesai: {}\n{:.1f} MB, {}, {:.1f} frame/dtk\n", utf8(r.out.wstring()), double(fs::file_size(longPath(r.out))) / 1e6, span(r.seconds), double(r.frames) / r.seconds);
    std::cout << std::flush;
    return 0;
} catch (const std::invalid_argument& e) {
    std::cerr << "Perintah salah: " << e.what() << "\nLihat daftar pilihan: yunploprem-cli --help" << std::endl;
    return 2;
} catch (const std::exception& e) {
    std::cerr << "\nGagal: " << e.what() << std::endl;
    return 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
#ifdef _DEBUG
    _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);
    for (const int kind : {_CRT_ERROR, _CRT_ASSERT}) { _CrtSetReportMode(kind, _CRTDBG_MODE_FILE); _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR); }
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
#endif
    const UINT before = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);
    finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(onSignal, TRUE);
    auto has = [&](const wchar_t* name) { return std::any_of(argv + 1, argv + argc, [&](const wchar_t* a) { return !wcscmp(a, name); }); };
    const int code = argc == 4 && !wcscmp(argv[1], L"--intip") ? peek(argv[2], argv[3]) : argc == 3 && !wcscmp(argv[1], L"--putar") ? serve(argv[2]) : argc > 1 && has(L"--untuk-aplikasi") ? runForApp(argc, argv, has(L"--langkah")) : run(argc, argv);
    SetConsoleOutputCP(before);
    if (finished) SetEvent(finished);
    return code;
}
