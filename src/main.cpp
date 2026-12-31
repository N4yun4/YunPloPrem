// yunploprem.exe: mengubah satu klip menjadi 240-960 fps dari baris perintah.
// Kode keluar: 0 berhasil, 1 gagal atau dibatalkan, 2 perintah salah.
#include "pipeline.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <iostream>
#include <map>

namespace fs = std::filesystem;

namespace {

constexpr char kHelp[] = R"(Pakai: yunploprem klip.mp4 [pilihan]

  --jenis mentah|amv          amv = batas 60 MB (bawaan: mentah)
  --target 480                fps hasil, 24-960
  --simpan asli|slowmo        slowmo = frame yang sama sebagai 60 fps tanpa suara
  --codec h264|hevc|av1
  --mesin high|medium|rife    high = mutu terbaik (bawaan), medium = jauh lebih cepat
  --duplikat ya|tidak         bersihkan frame kembar (bawaan: ya)
  --diam 4                    1-5; diam yang lebih lama dari ini dibiarkan diam
  --cut mati|rendah|sedang|tinggi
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
        if (i + 1 >= argc) wrong(name + " tidak dikenal atau kurang isinya.");
        const std::wstring rawValue = argv[++i];
        const std::string value = utf8(rawValue);
        if (name == "--jenis") amv = choice<bool>(name, value, {{"mentah", false}, {"amv", true}});
        else if (name == "--target") o.target = int(number(name, value, 24, 960, true));
        else if (name == "--simpan") o.save.slowmo = choice<bool>(name, value, {{"asli", false}, {"slowmo", true}});
        else if (name == "--codec") o.save.codec = choice<Codec>(name, value, {{"h264", Codec::H264}, {"hevc", Codec::Hevc}, {"av1", Codec::Av1}});
        else if (name == "--mesin") o.engine = choice<EngineKind>(name, value, {{"high", EngineKind::VfgHigh}, {"medium", EngineKind::VfgMedium}, {"rife", EngineKind::Rife}});
        else if (name == "--duplikat") o.time.dedupe = choice<bool>(name, value, {{"ya", true}, {"tidak", false}});
        else if (name == "--diam") o.time.maxGap = int(number(name, value, 1, 5, true));
        else if (name == "--cut") o.time.cut = choice<CutLevel>(name, value, {{"mati", CutLevel::Off}, {"rendah", CutLevel::Low}, {"sedang", CutLevel::Medium}, {"tinggi", CutLevel::High}});
        else if (name == "--batas-mb") { o.save.maxBytes = std::llround(number(name, value, 0, 1'000'000, false) * 1e6); limited = true; }
        else if (name == "--out") o.out = rawValue;
        else if (name == "--start") o.start = number(name, value, 0, 1e6, false);
        else if (name == "--seconds") o.seconds = number(name, value, 0.001, 1e6, false);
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
    if (kind != CTRL_C_EVENT && kind != CTRL_BREAK_EVENT) WaitForSingleObject(finished, 4500);
    return TRUE;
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
    std::cout << std::format("Frame klip: {}, {} di antaranya kembar\nCut: {}{}\nFrame hasil: {}, {} di antaranya buatan AI\n", r.sourceFrames, r.duplicates, r.cuts.size(),
                             cuts.empty() ? "" : " (detik " + cuts + ")", r.frames, r.made);
    if (!o.planOnly)
        std::cout << std::format("Selesai: {}\n{:.1f} MB, {}, {:.1f} frame/dtk\n", utf8(r.out.wstring()), double(fs::file_size(r.out)) / 1e6, span(r.seconds), double(r.frames) / r.seconds);
    std::cout << std::flush;
    return 0;
} catch (const std::invalid_argument& e) {
    std::cerr << "Perintah salah: " << e.what() << "\nLihat daftar pilihan: yunploprem --help" << std::endl;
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
    const int code = run(argc, argv);
    SetConsoleOutputCP(before);
    SetEvent(finished);
    return code;
}
