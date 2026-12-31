// Menjalankan ffmpeg dan ffprobe sebagai acuan uji.
#pragma once
#include "uji.h"

inline Bytes output(const std::string& exe, const std::string& args) {
    static const auto tools = std::filesystem::absolute(std::filesystem::directory_iterator("third_party/ffmpeg")->path() / "bin");
    const std::string cmd = "\"\"" + (tools / exe).string() + "\" -v error " + args + "\"";
    FILE* p = _popen(cmd.c_str(), "rb");
    if (!p) throw std::runtime_error("tidak bisa menjalankan " + exe);
    Bytes all, part(1 << 20);
    while (const size_t n = fread(part.data(), 1, part.size(), p)) all.insert(all.end(), part.begin(), part.begin() + n);
    if (_pclose(p)) throw std::runtime_error("gagal: " + cmd);
    return all;
}
