// Uji pembaca video. Jalankan dari folder proyek setelah tools/buat_klip_uji.py.
// test_video.exe [buatan|hsin|amv|jing]; tanpa argumen menjalankan semuanya. Acuannya ffprobe dan ffmpeg.
// Bagian-bagiannya boleh berjalan bersamaan, tetapi angka kecepatannya baru benar kalau berjalan sendiri.
#include "ffmpeg_uji.h"
#include "../src/video_in.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <future>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;
// Waktu tiap frame yang dibaca ffprobe, dihitung dari frame pertama.
static std::vector<double> probeTimes(const fs::path& f) {
    const auto text = output("ffprobe.exe", "-select_streams v:0 -show_entries frame=best_effort_timestamp_time -of csv=p=0 \"" + f.string() + "\"");
    std::istringstream in(std::string(text.begin(), text.end()));
    std::vector<double> t;
    for (std::string line; std::getline(in, line);)
        if (!line.empty() && (isdigit(uint8_t(line[0])) || line[0] == '-')) t.push_back(std::stod(line));
    for (size_t i = t.size(); i-- > 0;) t[i] -= t[0];
    return t;
}

// Isi beberapa frame menurut ffmpeg, berurutan. `hw` kosong = dibaca CPU.
static Bytes reference(const fs::path& f, const std::vector<size_t>& frames, int bits, bool hw = true) {
    std::string pick;
    for (size_t n : frames) pick += (pick.empty() ? "eq(n," : "+eq(n,") + std::to_string(n) + ")";
    const std::string fmt = bits == 8 ? "nv12" : "p010le";
    return output("ffmpeg.exe", (hw ? "-hwaccel cuda -hwaccel_output_format cuda " : "") + ("-i \"" + f.string()) + "\" -map 0:v:0 -vf \"select='" + pick + "'," +
                  (hw ? "hwdownload," : "") + "format=" + fmt + "\" -fps_mode passthrough -f rawvideo -");
}

static Bytes download(const GpuFrame& f) { return download(f.nv12); }

static double psnr(const uint8_t* a, const uint8_t* b, size_t bytes, int bits) {
    double sum = 0;
    const size_t n = bits == 8 ? bytes : bytes / 2;
    for (size_t i = 0; i < n; ++i) {
        const double d = bits == 8 ? double(a[i]) - b[i]
                                   : double(reinterpret_cast<const uint16_t*>(a)[i] >> 6) - (reinterpret_cast<const uint16_t*>(b)[i] >> 6);
        sum += d * d;
    }
    const double peak = bits == 8 ? 255 : 1023;
    return sum ? 10 * std::log10(peak * peak * double(n) / sum) : 999;
}

static double worst(const std::vector<Bytes>& got, const Bytes& ref, int w, int h, int bits) {
    const size_t luma = size_t(w) * h * (bits == 8 ? 1 : 2), size = luma * 3 / 2;
    if (ref.size() != size * got.size()) return -1;
    double low = 999;
    for (size_t i = 0; i < got.size(); ++i) {
        if (got[i].size() != size) return -1;
        const uint8_t* r = ref.data() + i * size;
        low = std::min({low, psnr(got[i].data(), r, luma, bits), psnr(got[i].data() + luma, r + luma, luma / 2, bits)});
    }
    return low;
}

struct Want { int w, h, bits = 8; Rational fps{60, 1}; bool vfr = false, bt601 = false, full = false; int rotation = 0; size_t notices = 0; bool hw = true, bt2020 = false; Rational pixel{1, 1}; };

static void readsLikeFfmpeg(const fs::path& f, const Want& want) {
    const std::string name = f.filename().string();
    try {
        const auto expected = probeTimes(f);
        const std::vector<size_t> picks{0, expected.size() / 2, expected.size() - 1};
        const Bytes ref = reference(f, picks, want.bits, want.hw);  // selesai dulu, supaya tidak mengganggu ukuran kecepatan

        const auto t0 = std::chrono::steady_clock::now();
        const auto in = VideoIn::open(f);
        const auto& v = in->info();
        const double openMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        check(v.width == want.w && v.height == want.h && v.bits == want.bits && v.variableFps == want.vfr &&
                  (want.vfr || (v.fps.num == want.fps.num && v.fps.den == want.fps.den)) && v.color.bt601 == want.bt601 && v.color.bt2020 == want.bt2020 && v.pixel.num == want.pixel.num && v.pixel.den == want.pixel.den &&
                  v.color.fullRange == want.full && v.rotation == want.rotation && v.notices.size() == want.notices,
              name + ": keterangan klip benar");

        const double tolerance = f.extension() == ".mkv" ? 0.00101 : 0.00001;
        std::vector<Bytes> got;
        std::deque<std::shared_ptr<GpuFrame>> held;
        size_t n = 0;
        double worstTime = 0, end = 0;
        bool chained = true;
        while (auto frame = in->next()) {
            if (n < expected.size()) worstTime = std::max(worstTime, std::abs(frame->time - expected[n]));
            chained &= frame->index == int64_t(n) && std::abs(frame->time - end) < 1e-6 && frame->duration > 0;
            end = frame->time + frame->duration;
            if (std::find(picks.begin(), picks.end(), n) != picks.end()) got.push_back(download(*frame));
            held.push_back(std::move(frame));
            if (held.size() > 12) held.pop_front();  // antrean pipeline boleh menahan frame
            ++n;
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        check(n == expected.size() && v.frames == int64_t(n), name + ": " + std::to_string(n) + " frame, sama dengan ffprobe");
        check(worstTime <= tolerance && chained && std::abs(end - v.duration) < 1e-6,
              name + ": waktu frame, meleset paling banyak " + std::to_string(worstTime * 1000) + " ms");
        const double db = worst(got, ref, want.w, want.h, want.bits);
        check(db >= 60, name + ": isi frame awal, tengah, akhir, PSNR " + std::to_string(db));
        if (n > 500) printf("       %s: %.0f frame/dtk, buka %.0f ms\n", name.c_str(), double(n) / s, openMs);
    } catch (const std::exception& e) {
        check(false, name + ": " + e.what());
    }
}

static std::string whyFails(const fs::path& f, double start = 0) {
    try {
        const auto in = VideoIn::open(f, start);
        while (in->next()) {}
        return {};
    } catch (const std::runtime_error& e) { return e.what(); }
}

static void rejects(const fs::path& f, const std::string& word, double start = 0) {
    const auto why = whyFails(f, start);
    check(why.find(word) != std::string::npos, "ditolak, " + f.filename().string() + ": " + (why.empty() ? "(malah diterima)" : why));
}

static void range(const fs::path& f, double start, double seconds, size_t first, size_t count) {
    const std::string name = f.filename().string() + " dari " + std::to_string(start) + " dtk";
    try {
        const auto in = VideoIn::open(f, start, seconds);
        const VideoInfo v = in->info();
        std::vector<Bytes> got;
        size_t n = 0;
        double t0 = -1;
        while (auto frame = in->next()) {
            if (!n) { t0 = frame->time; got.push_back(download(*frame)); }
            ++n;
        }
        check(n == count && v.frames == int64_t(count) && t0 == 0 && std::abs(v.origin - double(first) / 60) < 1e-6 &&
                  std::abs(v.duration - double(count) / 60) < 1e-6,
              name + ": " + std::to_string(n) + " frame, mulai tepat");
        const double db = worst(got, reference(f, {first}, 8), v.width, v.height, 8);
        check(db >= 60, name + ": frame pertama benar, PSNR " + std::to_string(db));
    } catch (const std::exception& e) { check(false, name + ": " + e.what()); }
}

static void synthetic() {
    const fs::path d = "data/buatan";
    readsLikeFfmpeg(d / "h264_5994.mp4", {.w = 1280, .h = 720, .fps = {60000, 1001}});
    readsLikeFfmpeg(d / "h264_60.mkv", {.w = 1280, .h = 720});
    readsLikeFfmpeg(d / "hevc.mp4", {.w = 1280, .h = 720});
    readsLikeFfmpeg(d / "hevc10.mp4", {.w = 1280, .h = 720, .bits = 10, .notices = 1});
    readsLikeFfmpeg(d / "av1.mp4", {.w = 1920, .h = 1080});
    readsLikeFfmpeg(d / "bt601.mp4", {.w = 640, .h = 480, .bt601 = true});
    readsLikeFfmpeg(d / "bt2020.mp4", {.w = 1280, .h = 720, .bt2020 = true});
    readsLikeFfmpeg(d / "anamorf.mp4", {.w = 1440, .h = 1080, .pixel = {4, 3}});
    readsLikeFfmpeg(d / "tanpa_tanda_sd.mp4", {.w = 640, .h = 480, .bt601 = true});
    readsLikeFfmpeg(d / "bt709_full.mp4", {.w = 1280, .h = 720, .full = true});
    readsLikeFfmpeg(d / "ukuran_1000x562.mp4", {.w = 1000, .h = 562});
    readsLikeFfmpeg(d / "vfr.mp4", {.w = 1280, .h = 720, .vfr = true});
    readsLikeFfmpeg(d / "putar90.mp4", {.w = 1280, .h = 720, .fps = {60000, 1001}, .rotation = 270});
    // ffmpeg mengabaikan potongan kiri dan atas di jalur GPU, jadi acuannya dibaca CPU.
    readsLikeFfmpeg(d / "potong_kiri_atas.mp4", {.w = 1272, .h = 714, .fps = {60000, 1001}, .hw = false});
    readsLikeFfmpeg(d / "suara_telat.mp4", {.w = 1280, .h = 720});

    readsLikeFfmpeg(d / "tanpa_waktu.avi", {.w = 640, .h = 480, .bt601 = true});

    range(d / "hevc.mp4", 0.75, 0.5, 45, 30);
    range(d / "h264_60.mkv", 0.5, 0, 30, 30);
    rejects(d / "hevc.mp4", "2.0", 5);

    rejects(d / "hdr.mp4", "HDR");
    rejects(d / "yuv444.mp4", "4:4:4");
    rejects(d / "interlaced.mp4", "interlaced");
    rejects(d / "terpotong.mp4", "terpotong");
    rejects(d / "terpotong.mkv", "terpotong");
    rejects(d / "rusak_tengah.mp4", "rusak");
    rejects(d / "tidak_ada.mp4", "tidak ditemukan");
    rejects("tools/buat_klip_uji.py", "bukan video");

    const fs::path odd = fs::path("out") / L"klip 100% & \u65e5\u672c 'a'.mp4";
    fs::copy_file(d / "hevc.mp4", odd, fs::copy_options::overwrite_existing);
    try {
        const auto in = VideoIn::open(odd);
        check(in->info().frames == 120, "nama berkas berisi huruf Jepang, % dan & diterima");
    } catch (const std::exception& e) { check(false, std::string("nama berkas aneh: ") + e.what()); }
    fs::remove(odd);

    // Frame milik sendiri: menahan semuanya tidak macet dan isinya tidak tertimpa.
    try {
        const auto in = VideoIn::open(d / "hevc.mp4");
        std::vector<std::shared_ptr<GpuFrame>> all;
        Bytes first;
        std::async(std::launch::async, [&] {  // dibaca dari thread lain, seperti di pipeline
            while (auto f = in->next()) {
                if (all.empty()) first = download(*f);
                all.push_back(std::move(f));
            }
        }).get();
        check(all.size() == 120 && download(*all[0]) == first, "120 frame ditahan bersamaan, isinya tetap");
        check(in->next() == nullptr, "next() setelah habis tetap nullptr");
    } catch (const std::exception& e) { check(false, std::string("menahan frame: ") + e.what()); }

    // Buka, baca, tolak berulang kali: memori GPU harus kembali.
    auto cycle = [&](int times) {
        for (int i = 0; i < times; ++i) {
            const auto in = VideoIn::open(d / "hevc.mp4", 0.5, 0.2);
            in->next();
            whyFails(d / "rusak_tengah.mp4");
        }
        size_t free = 0, total = 0;
        cuda(cudaMemGetInfo(&free, &total), "memori");
        return double(free) / 1e6;
    };
    try {
        const double before = cycle(3), after = cycle(20);
        check(before - after < 20, "buka dan tutup 40 kali, memori GPU berubah " + std::to_string(before - after) + " MB");
    } catch (const std::exception& e) { check(false, std::string("buka berulang: ") + e.what()); }
}

static void original(const char* file, double start, size_t first) {
    const fs::path f = fs::path("data/klip") / file;
    readsLikeFfmpeg(f, {.w = 1920, .h = 1080});
    range(f, start, 0.5, first, 30);
}

int main(int argc, char** argv) {
    const std::string part = argc > 1 ? argv[1] : "";
    try {
        cuda(cudaSetDevice(0), "memilih GPU");
        const auto run = [&](const char* name) { return part.empty() || part == name; };
        if (run("buatan")) synthetic();
        if (run("hsin")) original("h4_131_D_24m50_8s.mp4", 7.3, 438);
        if (run("amv")) original("video_v12.mp4", 19.2, 1152);
        if (run("jing")) original("mines jing.mp4", 15.4, 924);
    } catch (const std::exception& e) { check(false, e.what()); }
    return verdict();
}
