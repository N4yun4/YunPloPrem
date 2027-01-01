// Warna, ukuran, dan tulisan yang dipakai semua bagian jendela.
#pragma once
#include "bahasa.h"
#include "ui.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace fs = std::filesystem;

constexpr ImU32 kText = IM_COL32(255, 255, 255, 255), kDim = IM_COL32(255, 255, 255, 172), kFaint = IM_COL32(255, 255, 255, 80);
constexpr ImU32 kAccent = IM_COL32(255, 210, 87, 255), kInk = IM_COL32(36, 28, 5, 255), kBad = IM_COL32(255, 158, 138, 255);
constexpr ImU32 kGlass = IM_COL32(22, 24, 28, 122), kWell = IM_COL32(0, 0, 0, 70), kFill = IM_COL32(255, 255, 255, 36), kOn = IM_COL32(255, 255, 255, 56);
constexpr float kEdge = 16, kGap = 12, kTitle = 40, kSide = 316, kRow = 63;

inline std::string utf8(const fs::path& p) { const auto u = p.u8string(); return {u.begin(), u.end()}; }

// Angka dengan tanda desimal menurut bahasanya.
inline std::string comma(std::string s) { if (language().comma) std::replace(s.begin(), s.end(), '.', ','); return s; }

inline std::string clock(double seconds) {
    const int64_t s = std::max<int64_t>(1, std::llround(seconds));
    if (s < 60) return trf("{} dtk", s);
    if (s < 600 && s % 60) return trf("{} mnt {} dtk", s / 60, s % 60);
    if (s < 3600) return trf("{} mnt", (s + 30) / 60);
    return ((s + 30) / 60 % 60) ? trf("{} jam {} mnt", (s + 30) / 3600, (s + 30) / 60 % 60) : trf("{} jam", (s + 30) / 3600);
}

inline std::string size(double bytes) {
    if (bytes < 1e6) return std::format("{:.0f} KB", bytes / 1e3);
    if (bytes < 1e9) return std::format("{:.0f} MB", bytes / 1e6);
    return comma(std::format("{:.1f} GB", bytes / 1e9));
}

inline std::string rate(double fps) { return comma(std::format("{:.4g} fps", fps)); }

inline ImU32 fade(ImU32 c, float a) { return (c & 0x00ffffff) | (ImU32(float(c >> 24) * a) << 24); }
