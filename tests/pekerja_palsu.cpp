// Pengganti yunploprem-cli.exe untuk tests/test_queue.cpp. Tingkahnya ditentukan nama klip.
#include <windows.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
namespace fs = std::filesystem;
std::string utf8(const fs::path& p) { const auto u = p.u8string(); return {u.begin(), u.end()}; }
int wmain(int argc, wchar_t** argv) {
    std::cin.tie(nullptr);  // kalau tidak, membaca stdin mengosongkan cout dari thread lain dan barisnya bisa hilang
    static std::atomic<bool> stop = false, hold = false;
    std::thread([] { for (std::string s; std::getline(std::cin, s);) { if (s == "jeda") hold = true; if (s == "lanjut") hold = false; if (s == "batal") break; } stop = true; }).detach();
    const fs::path src = argv[1];
    const std::wstring name = src.stem().wstring();
    if (!fs::exists(src)) { std::cout << "gagal\tBerkas tidak ditemukan.\n" << std::flush; return 1; }
    fs::path part = src; part += L".hasil.mp4.part";
    bool steps480 = false;
    for (int i = 2; i < argc; ++i) { if (!wcscmp(argv[i], L"--langkah")) steps480 = true; if (!wcscmp(argv[i], L"--out")) { part = argv[i + 1]; part += L".part"; fs::create_directories(part.parent_path()); } }
    std::ofstream(part) << "x";
    std::cout << "tulis\t" << utf8(part) << "\nklip\t1920\t1080\t60\t1\tPalsu\t480\ncatatan\tsatu catatan\n" << std::flush;
    if (steps480) std::cout << "asli\t0\t0\nasli\t0.5\t1\nlangkah\t0\t0\t0\nlangkah\t0\t2\t0.5\nlangkah\t1\t1\t0\n" << std::flush;
    std::ofstream log(src.parent_path() / "urutan.log", std::ios::app);
    log << utf8(src.stem()); for (int i = 2; i < argc; ++i) log << '|' << utf8(argv[i]); log << '\n'; log.close();
    const int steps = name.starts_with(L"lama") ? 400 : 8;
    for (int i = 1; i <= steps; ++i) {
        while (hold && !stop) Sleep(2);
        if (stop) { fs::remove(part); std::cout << "batal\n" << std::flush; return 1; }
        Sleep(10);
        std::cout << "maju\t" << i * 480 / steps << "\t480\n" << std::flush;
        if (i == 4 && name.starts_with(L"gagal")) { fs::remove(part); std::cout << "gagal\tKlip rusak di detik 0,5.\n" << std::flush; return 1; }
        if (i == 4 && name.starts_with(L"mati")) TerminateProcess(GetCurrentProcess(), 0xC0000005);
    }
    fs::path out = part; out.replace_extension();
    fs::rename(part, out);
    std::cout << "hasil\t" << utf8(out) << "\t12000000\t1\n" << std::flush;
}
