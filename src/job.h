// Pengaturan satu klip di antrean, dan perubahannya menjadi perintah untuk yunploprem-cli.exe.
#pragma once
#include "engine.h"
#include "timeline.h"
#include "video_out.h"

struct JobSettings {
    bool amv = false;
    int target = 480;
    EngineKind engine = EngineKind::VfgHigh;
    bool slowmo = false;
    Codec codec = Codec::H264;
    bool dedupe = true;
    bool even = true;               // ratakan irama; hanya bersama dedupe
    int maxGap = 4;
    CutLevel cut = CutLevel::Medium;
    bool audio = true;
    double limitMB = 0;             // 0 = tanpa batas
    std::filesystem::path folder;   // kosong: 480fps di samping klip

    // Mengganti jenis klip mengisi atau mengosongkan batas ukuran; pilihan lain tetap.
    void setAmv(bool on) { if (on != amv) { amv = on; limitMB = on ? 60 : 0; } }
    bool operator==(const JobSettings&) const = default;
};

// Argumen setelah nama program, tanpa tanda kutip. Dengan folder, hasil diberi nama seperti biasa di folder itu.
// from dan to dalam detik klip asli; to 0 = sampai habis.
std::vector<std::wstring> argumentsOf(const std::filesystem::path& source, const JobSettings&, double from = 0, double to = 0);
