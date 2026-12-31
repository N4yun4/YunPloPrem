// fl_bench: uji Tahap 0. Membaca klip 1080p, membuat 8x frame dengan RIFE, menyimpan H.264.
// ffmpeg lewat pipa hanya untuk Tahap 0; Tahap 1 memakai jalur penuh di GPU.
#include "rife_engine.h"

#include <windows.h>
#include <cuda_runtime.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr int kFactor = 8;

static double since(Clock::time_point s) { return std::chrono::duration<double>(Clock::now() - s).count(); }

// Hanya untuk teks ASCII buatan sendiri (nama program, angka).
static std::string narrow(const std::wstring& w) {
    std::string s;
    for (const wchar_t c : w) s += char(c);
    return s;
}

// Satu argumen baris perintah Windows, dikutip sesuai aturan CommandLineToArgvW.
static std::wstring quote(const std::wstring& a) {
    std::wstring r = L"\"";
    size_t slashes = 0;
    for (const wchar_t c : a) {
        if (c == L'\\') { ++slashes; continue; }
        r.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        r += c;
    }
    return r.append(slashes * 2, L'\\') + L"\"";
}

// Proses anak dengan satu pipa: read=true membaca stdout-nya, read=false menulis ke stdin-nya.
class Child {
public:
    Child(const std::vector<std::wstring>& args, bool read) : name_(narrow(args[0])) {
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE r{}, w{};
        if (!CreatePipe(&r, &w, &sa, 16 << 20)) throw std::runtime_error("Pipa tidak bisa dibuat.");
        HANDLE theirs = read ? w : r;
        pipe_ = read ? r : w;
        // Ujung kita tidak boleh diwarisi, kalau tidak anak tidak pernah melihat akhir data.
        SetHandleInformation(pipe_, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = read ? nullptr : theirs;
        si.hStdOutput = read ? theirs : GetStdHandle(STD_ERROR_HANDLE);
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        std::wstring cmd;
        for (const auto& a : args) cmd += (cmd.empty() ? L"" : L" ") + quote(a);
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
        CloseHandle(theirs);
        if (!ok) { CloseHandle(pipe_); throw std::runtime_error(name_ + " tidak bisa dijalankan. Apakah sudah terpasang?"); }
        CloseHandle(pi.hThread);
        process_ = pi.hProcess;
    }
    ~Child() {
        closePipe();
        if (process_) { TerminateProcess(process_, 1); CloseHandle(process_); }
    }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;

    // Mengembalikan jumlah byte yang terbaca; kurang dari n berarti data habis.
    size_t read(void* p, size_t n) {
        size_t got = 0;
        for (DWORD k = 0; got < n; got += k)
            if (!ReadFile(pipe_, static_cast<char*>(p) + got, DWORD(n - got), &k, nullptr) || !k) break;
        return got;
    }
    void write(const void* p, size_t n) {
        for (DWORD k = 0; n; n -= k, p = static_cast<const char*>(p) + k)
            if (!WriteFile(pipe_, p, DWORD(n), &k, nullptr)) throw std::runtime_error(name_ + " berhenti saat menyimpan.");
    }
    void finish() {
        closePipe();
        WaitForSingleObject(process_, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(process_, &code);
        CloseHandle(std::exchange(process_, nullptr));
        if (code) throw std::runtime_error(name_ + " gagal (kode " + std::to_string(code) + ").");
    }

private:
    void closePipe() { if (pipe_) CloseHandle(std::exchange(pipe_, nullptr)); }
    std::string name_;
    HANDLE pipe_{}, process_{};
};

struct Args {
    std::wstring model = L"4.25", in, out, start, seconds;
    fs::path root = L".";
};

static Args parse(int argc, wchar_t** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        const std::wstring k = argv[i];
        std::wstring* to = k == L"--model" ? &a.model : k == L"--in" ? &a.in : k == L"--out" ? &a.out
                         : k == L"--start" ? &a.start : k == L"--seconds" ? &a.seconds : nullptr;
        if (!to || i + 1 >= argc) throw std::invalid_argument("Pakai: fl_bench --model 4.22.lite|4.25|4.26 --in klip.mp4 --out hasil.mp4 [--start dtk] [--seconds dtk]");
        *to = argv[++i];
    }
    if (a.in.empty() || a.out.empty()) throw std::invalid_argument("--in dan --out wajib diisi.");
    if (a.model != L"4.22.lite" && a.model != L"4.25" && a.model != L"4.26") throw std::invalid_argument("Model harus 4.22.lite, 4.25, atau 4.26.");
    if (!fs::exists(a.in)) throw std::invalid_argument("Klip tidak ditemukan.");
    if (fs::exists(a.out)) throw std::invalid_argument("Berkas hasil sudah ada; tidak ditimpa.");
    return a;
}

struct Fps { int num, den; };

static Fps probe(const std::wstring& in) {
    Child p({L"ffprobe", L"-v", L"error", L"-select_streams", L"v:0", L"-show_entries", L"stream=width,height,r_frame_rate", L"-of", L"csv=p=0", in}, true);
    std::string s(256, '\0');
    s.resize(p.read(s.data(), s.size()));
    p.finish();
    int w = 0, h = 0;
    Fps f{};
    if (sscanf_s(s.c_str(), "%d,%d,%d/%d", &w, &h, &f.num, &f.den) != 4 || f.num <= 0 || f.den <= 0) throw std::runtime_error("Tidak ada video yang bisa dibaca di klip ini.");
    if (w != RifeEngine::kWidth || h != RifeEngine::kHeight)
        throw std::invalid_argument("Klip ini " + std::to_string(w) + "x" + std::to_string(h) + ". Tahap 0 hanya menerima 1920x1080.");
    return f;
}

static size_t gpuUsedMb() {
    size_t free = 0, total = 0;
    return cudaMemGetInfo(&free, &total) == cudaSuccess ? (total - free) >> 20 : 0;
}

int wmain(int argc, wchar_t** argv) try {
    SetConsoleOutputCP(CP_UTF8);
    const Args a = parse(argc, argv);
    SYSTEM_POWER_STATUS power{};
    if (!GetSystemPowerStatus(&power)) power.ACLineStatus = 255;
    if (power.ACLineStatus == 0) throw std::runtime_error("Laptop memakai baterai, jadi angkanya tidak bisa dipercaya. Sambungkan listrik lalu ulangi.");
    const Fps fps = probe(a.in);

    auto s = Clock::now();
    const fs::path onnx = a.root / L"models/onnx-campur";
    const auto engine = RifeEngine::create(onnx / (a.model + L"_encode.onnx"), onnx / (a.model + L"_flow.onnx"), a.root / L"models/cache/cpp");
    std::cout << "GPU: " << engine->gpuName() << " | daya: " << (power.ACLineStatus == 1 ? "listrik" : "tidak diketahui")
              << " | buka model " << since(s) << " dtk" << std::endl;

    std::vector<std::wstring> dec{L"ffmpeg", L"-v", L"error", L"-nostdin", L"-hwaccel", L"cuda"};
    if (!a.start.empty()) dec.insert(dec.end(), {L"-ss", a.start});
    if (!a.seconds.empty()) dec.insert(dec.end(), {L"-t", a.seconds});
    dec.insert(dec.end(), {L"-i", a.in, L"-map", L"0:v:0", L"-fps_mode", L"passthrough", L"-vf", L"scale=in_color_matrix=bt709",
                           L"-f", L"rawvideo", L"-pix_fmt", L"rgb24", L"-"});
    const std::wstring rate = std::to_wstring(int64_t(fps.num) * kFactor) + L"/" + std::to_wstring(fps.den);
    const std::vector<std::wstring> enc{
        L"ffmpeg", L"-v", L"error", L"-n", L"-f", L"rawvideo", L"-pix_fmt", L"rgb24", L"-s", L"1920x1080", L"-r", rate, L"-i", L"-",
        L"-vf", L"scale=out_color_matrix=bt709:out_range=tv,format=nv12", L"-c:v", L"h264_nvenc", L"-preset", L"p4", L"-rc", L"vbr", L"-cq", L"18", L"-b:v", L"0",
        L"-bf", L"0", L"-g", L"60", L"-colorspace", L"bt709", L"-color_primaries", L"bt709", L"-color_trc", L"bt709", L"-color_range", L"tv", a.out};

    std::vector<uint8_t> cur(RifeEngine::kFrameBytes), next(cur.size()), made(cur.size());
    double tRead = 0, tAi = 0, tWrite = 0;
    auto timed = [](double& sum, auto f) { const auto s0 = Clock::now(); auto r = f(); sum += since(s0); return r; };

    s = Clock::now();
    Child reader(dec, true);
    auto readFrame = [&](std::vector<uint8_t>& f) {
        const size_t n = timed(tRead, [&] { return reader.read(f.data(), f.size()); });
        if (n && n != f.size()) throw std::runtime_error("Frame terpotong; pembacaan klip gagal.");
        return n != 0;
    };
    if (!readFrame(cur)) throw std::runtime_error("Tidak ada frame yang terbaca. Periksa --start dan --seconds.");
    Child writer(enc, false);
    auto put = [&](const std::vector<uint8_t>& f) { timed(tWrite, [&] { writer.write(f.data(), f.size()); return 0; }); };
    auto encode = [&](const std::vector<uint8_t>& f) { return timed(tAi, [&] { return engine->encode(f); }); };

    int sources = 1;
    size_t vram = gpuUsedMb();
    auto a0 = encode(cur);
    while (readFrame(next)) {
        ++sources;
        const auto a1 = encode(next);
        put(cur);
        for (int k = 1; k < kFactor; ++k) {
            timed(tAi, [&] { engine->interpolate(*a0, *a1, float(k) / kFactor, made); return 0; });
            put(made);
        }
        vram = std::max(vram, gpuUsedMb());
        a0 = a1;
        cur.swap(next);
    }
    reader.finish();
    // Frame terakhir tidak punya pasangan: ditahan, supaya jumlah hasil tetap N x 8.
    for (int k = 0; k < kFactor; ++k) put(cur);
    timed(tWrite, [&] { writer.finish(); return 0; });
    const double total = since(s);

    const auto t = engine->timing();
    const int frames = sources * kFactor;
    std::printf("Frame: %d -> %d pada %s fps\n", sources, frames, narrow(rate).c_str());
    if (t.flows) {
        const double e = t.encodeMs / t.encodes, f = t.flowMs / t.flows;
        std::printf("AI murni: %.1f frame buatan/dtk (encode %.2f ms, flow %.2f ms)\n", 1000 * (kFactor - 1) / (e + (kFactor - 1) * f), e, f);
        std::printf("AI + salin dan ubah format: %.1f frame buatan/dtk\n", t.flows / tAi);
    }
    std::printf("Total: %.1f frame hasil/dtk (%.1f dtk: baca %.1f, AI %.1f, simpan %.1f)\n", frames / total, total, tRead, tAi, tWrite);
    std::printf("VRAM terpakai tertinggi, seluruh GPU: %zu MB\n", vram);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "GAGAL: " << e.what() << std::endl;
    return 1;
}
