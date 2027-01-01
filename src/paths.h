// Jalur berkas yang melewati batas 260 huruf Windows.
#pragma once
#include <filesystem>
#include <string>

// Bentuk yang selalu diterima Windows, untuk membuka, membuat, atau menghapus. Jangan ditampilkan ke pengguna.
inline std::filesystem::path longPath(const std::filesystem::path& p) {
    std::wstring s = std::filesystem::absolute(p).wstring();
    if (s.size() < 240 || s.starts_with(LR"(\\?\)") || s.starts_with(LR"(\\.\)")) return s;
    return s.starts_with(LR"(\\)") ? LR"(\\?\UNC)" + s.substr(1) : LR"(\\?\)" + s;
}
