// Uji penyimpan video. Jalankan dari folder proyek setelah tools/buat_klip_uji.py. Acuannya ffprobe dan ffmpeg.
// test_simpan.exe [codec|besar|suara|batas|berkas]; tanpa argumen menjalankan semuanya. Bagian-bagiannya boleh bersamaan.
#include "ffmpeg_uji.h"
#include "../src/video_out.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <map>
#include <sstream>

namespace fs = std::filesystem;
static fs::path dir;  // milik bagian uji yang sedang berjalan

static std::string text(const Bytes& b) { return {b.begin(), b.end()}; }
static std::string q(const fs::path& f) { return "\"" + f.string() + "\""; }

// Isi satu jalur menurut ffprobe.
static std::map<std::string, std::string> probe(const fs::path& f, const std::string& stream = "v:0") {
    std::istringstream in(text(output("ffprobe.exe", "-select_streams " + stream + " -show_entries stream -of default=nw=1 " + q(f))));
    std::map<std::string, std::string> m;
    for (std::string l; std::getline(in, l);) {
        while (!l.empty() && l.back() == '\r') l.pop_back();
        if (const auto e = l.find('='); e != l.npos) m.try_emplace(l.substr(0, e), l.substr(e + 1));
    }
    return m;
}
static std::vector<std::string> lines(const std::string& s) {
    std::vector<std::string> v;
    std::istringstream in(s);
    for (std::string l; std::getline(in, l);) { while (!l.empty() && l.back() == '\r') l.pop_back(); if (!l.empty()) v.push_back(l); }
    return v;
}

struct Clip {
    VideoInfo info;
    std::vector<std::shared_ptr<GpuFrame>> frames;
    fs::path file;
};
static Clip load(const fs::path& f, double start = 0, double seconds = 0, size_t most = 1000) {
    const auto in = VideoIn::open(f, start, seconds);
    Clip c{in->info(), {}, f};
    while (c.frames.size() < most) { auto p = in->next(); if (!p) break; c.frames.push_back(std::move(p)); }
    return c;
}
// Tiap frame diulang supaya jumlahnya sesuai fps hasil.
static fs::path save(const Clip& c, const fs::path& to, OutOptions o, int64_t frames, double start = 0, double seconds = 0, std::vector<std::string>* notices = nullptr) {
    const auto out = VideoOut::create(to, c.file, c.info, o, start, seconds);
    for (int64_t i = 0; i < frames; ++i) out->write(c.frames[size_t(i * int64_t(c.frames.size()) / frames)]->nv12);
    const fs::path at = out->finish();
    if (notices) *notices = out->notices();
    return at;
}

static void codecs() {
    const Clip c = load("data/klip/video_v12.mp4", 3, .5);
    for (const auto& [codec, name, target] : {std::tuple{Codec::H264, "h264", 240}, {Codec::H264, "h264", 480}, {Codec::H264, "h264", 960}, {Codec::Hevc, "hevc", 480}, {Codec::Av1, "av1", 480}}) {
        const int64_t n = target / 2;
        const fs::path f = save(c, dir / std::format("{}_{}.mp4", name, target), {.codec = codec, .fps = {target, 1}}, n);
        auto p = probe(f);
        const std::string who = std::format("{} {} fps", name, target);
        check(p["codec_name"] == name && p["r_frame_rate"] == std::format("{}/1", target) && p["avg_frame_rate"] == p["r_frame_rate"] && p["nb_frames"] == std::to_string(n),
              who + ": fps " + p["r_frame_rate"] + ", " + p["nb_frames"] + " frame");
        check(p["color_space"] == "bt709" && p["color_range"] == "tv" && p["color_primaries"] == "bt709" && p["color_transfer"] == "bt709", who + ": tanda warna benar");
        int bframes = 0, keys = 0, wrong = 0, i = 0;
        for (const auto& l : lines(text(output("ffprobe.exe", "-select_streams v:0 -show_entries packet=flags -of csv=p=0 " + q(f))))) {
            const bool key = l[0] == 'K';
            keys += key;
            wrong += key != (i++ % 60 == 0);
        }
        for (const auto& l : lines(text(output("ffprobe.exe", "-select_streams v:0 -read_intervals %+0.2 -show_entries frame=pict_type -of csv=p=0 " + q(f))))) bframes += l[0] == 'B';
        check(!bframes && !wrong && keys == (n + 59) / 60, std::format("{}: {} keyframe tiap 60 frame, {} B-frame", who, keys, bframes));
        const Clip back = load(f);
        double low = 999;
        for (size_t k = 0; k < back.frames.size(); k += 13)
            low = std::min(low, psnrNv12(download(back.frames[k]->nv12), download(c.frames[k * c.frames.size() / size_t(n)]->nv12)).luma);
        check(back.frames.size() == size_t(n) && low >= 45, std::format("{}: terbaca lagi oleh GPU, mutu terendah {:.1f} dB, {:.1f} Mbps", who, low, fs::file_size(f) * 8. * target / n / 1e6));
    }
    const Clip ntsc = load("data/buatan/h264_5994.mp4");
    auto p = probe(save(ntsc, dir / "5994.mp4", {.fps = {480000, 1001}}, 480));
    check(p["r_frame_rate"] == "480000/1001" && p["nb_frames"] == "480", "59,94 menjadi " + p["r_frame_rate"]);
    p = probe(save(load("data/buatan/bt601.mp4"), dir / "601.mp4", {.fps = {480, 1}}, 240));
    check(p["color_space"] == "smpte170m" && p["color_range"] == "tv", "BT.601 tetap " + p["color_space"]);
    p = probe(save(load("data/buatan/bt709_full.mp4"), dir / "full.mp4", {.fps = {480, 1}}, 240));
    check(p["color_space"] == "bt709" && p["color_range"] == "pc", "full range tetap " + p["color_range"]);
    const fs::path turned = save(load("data/buatan/putar90.mp4"), dir / "putar.mp4", {.fps = {480, 1}}, 240);
    check(probe(turned)["rotation"] == probe("data/buatan/putar90.mp4")["rotation"] && !probe(turned)["rotation"].empty(), "tanda putar tetap " + probe(turned)["rotation"]);
}

static void large() {
    // 4K dibuat dari frame kosong yang berubah terang; isinya tidak penting, batasnya yang diuji.
    VideoInfo v;
    v.width = 3840; v.height = 2160; v.fps = {60, 1}; v.frames = 4; v.duration = 4 / 60.;
    GpuBuf frame(3840 * 2160 * 3 / 2);
    auto run = [&](Codec c, int target, bool slowmo) {
        const auto out = VideoOut::create(dir / std::format("4k_{}_{}_{}.mp4", int(c), target, slowmo), "data/klip/video_v12.mp4", v, {.codec = c, .slowmo = slowmo, .fps = {target, 1}});
        for (int i = 0; i < 80; ++i) {
            cuda(cudaMemset(frame.p, 60 + i, frame.bytes), "mengisi frame uji");
            out->write(frame);
        }
        return out->finish();
    };
    for (const Codec c : {Codec::H264, Codec::Hevc, Codec::Av1}) {
        for (const int target : {480, 960}) {
            const std::string who = std::format("4K {} fps, codec {}", target, int(c));
            try {
                const Clip back = load(run(c, target, false));
                check(back.frames.size() == 80, who + ": tersimpan dan terbaca lagi");
            } catch (const std::runtime_error& e) {
                const std::string why = e.what();
                check(c == Codec::H264 && target == 960 && why.find("515 fps") != why.npos && why.find("3840x2160") != why.npos, who + " ditolak: " + why);
            }
        }
    }
    check(probe(run(Codec::H264, 960, true))["r_frame_rate"] == "60/1", "4K 960 fps bisa disimpan sebagai slow-mo");
    bool leftover = false;
    for (const auto& f : fs::directory_iterator(dir)) leftover |= f.path().extension() == ".part";
    check(!leftover, "penolakan tidak meninggalkan .part");
}

// Suara mono 48 kHz dengan letak waktu yang benar terhadap gambar.
static std::vector<float> pcm(const fs::path& f, const std::string& before = "") {
    const Bytes b = output("ffmpeg.exe", before + " -i " + q(f) + " -map 0:a:0 -af aresample=48000:async=1:first_pts=0 -ac 1 -f f32le -");
    std::vector<float> v(b.size() / 4);
    std::memcpy(v.data(), b.data(), v.size() * 4);
    return v;
}
static double onset(const std::vector<float>& v) {
    for (size_t i = 0; i < v.size(); ++i) if (std::abs(v[i]) > .02) return double(i) / 48000;
    return -1;
}
static std::vector<std::string> packets(const fs::path& f) {
    return lines(text(output("ffmpeg.exe", "-i " + q(f) + " -map 0:a:0 -c copy -f framemd5 -")));
}
static std::vector<std::string> hashes(const fs::path& f) {
    std::vector<std::string> v;
    for (const auto& l : packets(f)) if (l[0] != '#') v.push_back(l.substr(l.rfind(',') + 1));
    return v;
}

static void audio() {
    for (const char* name : {"h4_131_D_24m50_8s.mp4", "mines jing.mp4"}) {
        const fs::path source = fs::path("data/klip") / name;
        // Gambarnya cukup beberapa frame per detik: yang diuji suaranya.
        Clip c = load(source, 0, 0, 4);
        const fs::path f = save(c, dir / (std::string("salin_") + name), {.fps = {60, 1}}, c.info.frames);
        const auto a = hashes(source), b = hashes(f);
        check(!a.empty() && a == b, std::format("{}: {} paket suara tersalin utuh ({})", name, a.size(), b.size()));
        check(probe(f, "a:0")["start_time"] == probe(source, "a:0")["start_time"], std::string(name) + ": suara mulai di " + probe(f, "a:0")["start_time"]);
    }
    for (const char* name : {"suara_telat.mp4", "suara_aac.mp4", "suara_pcm.mov", "suara_opus.mkv", "suara_pcm96.mov"}) {
        const fs::path source = fs::path("data/buatan") / name;
        const Clip c = load(source);
        const bool copied = std::string(name) == "suara_telat.mp4" || std::string(name) == "suara_aac.mp4";
        for (const double start : {0., .4}) {
            const Clip part = load(source, start, start ? 1. : 0.);
            std::vector<std::string> notes;
            const fs::path f = save(part, dir / std::format("{}_{}.mp4", name, start), {.fps = {480, 1}}, part.info.frames * 8, start, start ? 1. : 0., &notes);
            const double want = onset(pcm(source)) - (start ? part.info.origin : 0), got = onset(pcm(f));
            const auto p = probe(f, "a:0");
            check(want > 0 && std::abs(got - want) < 1 / 60., std::format("{} dari {} dtk: bunyi di {:.4f}, seharusnya {:.4f}", name, start, got, want));
            check(p.at("codec_name") == "aac" && notes.empty() == copied, std::format("{} dari {} dtk: {}", name, start, notes.empty() ? "disalin" : notes[0]));
            const double length = std::stod(probe(f, "a:0")["duration"]), picture = std::stod(probe(f)["duration"]);
            check(length < picture + .05, std::format("{} dari {} dtk: suara {:.3f} dtk, gambar {:.3f} dtk", name, start, length, picture));
        }
    }
    const auto rate = probe(dir / "suara_pcm.mov_0.mp4", "a:0")["bit_rate"];
    check(probe(dir / "suara_pcm96.mov_0.mp4", "a:0")["sample_rate"] == "96000" || probe(dir / "suara_pcm96.mov_0.mp4", "a:0")["sample_rate"] == "48000", "96 kHz diterima");
    std::cout << "       bitrate AAC hasil ubahan: " << rate << std::endl;
    const Clip slow = load("data/buatan/suara_aac.mp4");
    const fs::path f = save(slow, dir / "slow.mp4", {.slowmo = true, .fps = {480, 1}}, 960);
    auto p = probe(f);
    check(p["r_frame_rate"] == "60/1" && p["nb_frames"] == "960" && probe(f, "a").empty(), "slow-mo: " + p["r_frame_rate"] + ", " + p["nb_frames"] + " frame, tanpa suara");
    const Clip silent = load("data/buatan/h264_5994.mp4");
    std::vector<std::string> notes;
    check(probe(save(silent, dir / "bisu.mp4", {.fps = {480, 1}}, 100, 0, 0, &notes), "a").empty() && notes.empty(), "klip tanpa suara tersimpan tanpa pemberitahuan");
}

static void limit() {
    // Ramai: potongan AMV penuh cut. 10 detik gambar dari 100 frame, supaya memorinya kecil.
    const Clip busy = load("data/klip/video_v12.mp4", 3, 0, 100), voice = load("data/klip/h4_131_D_24m50_8s.mp4", 0, 10, 100);
    for (const auto& [c, name, bytes, target] : {std::tuple{&busy, "amv", 5'000'000, 480}, {&voice, "suara", 5'000'000, 480}, {&busy, "amv240", 20'000'000, 240}}) {
        Clip k = *c;
        k.info.duration = 10; k.info.frames = 600;
        std::vector<std::string> notes;
        const auto begin = std::chrono::steady_clock::now();
        const fs::path f = save(k, dir / std::format("batas_{}.mp4", name), {.maxBytes = bytes, .fps = {target, 1}}, target * 10, 0, 10, &notes);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        const auto size = int64_t(fs::file_size(f));
        const Clip back = load(f, 0, 0, 400);
        double low = 999;
        for (size_t i = 0; i < 400; i += 37) low = std::min(low, psnrNv12(download(back.frames[i]->nv12), download(k.frames[i * k.frames.size() / size_t(target * 10)]->nv12)).luma);
        check(size <= bytes, std::format("{}: {} dari {} byte ({:.0f}%), mutu terendah {:.1f} dB, {:.0f} frame/dtk", name, size, bytes, 100. * size / bytes, low, target * 10 / s));
        const bool tight = double(bytes) * 8 / 10 < .01 * 1920 * 1080 * target;
        check(notes.empty() != tight, name + std::string(tight ? ": ada peringatan mutu: " + (notes.empty() ? "" : notes[0]) : ": tanpa peringatan"));
        int wrong = 0, i = 0;
        for (const auto& l : lines(text(output("ffprobe.exe", "-select_streams v:0 -show_entries packet=flags -of csv=p=0 " + q(f))))) wrong += (l[0] == 'K') != (i++ % 60 == 0);
        check(!wrong, std::string(name) + ": keyframe tetap tiap 60 frame");
    }
    // Klip sungguhan dari awal sampai akhir: batasnya harus dipakai hampir penuh, karena sisa berarti mutu terbuang.
    for (const int64_t bytes : {15'000'000, 40'000'000}) {
        const auto in = VideoIn::open(busy.file);
        const auto out = VideoOut::create(dir / std::format("utuh_{}.mp4", bytes), busy.file, in->info(), {.maxBytes = bytes, .fps = {60, 1}});
        while (const auto f = in->next()) out->write(f->nv12);
        const auto size = int64_t(fs::file_size(out->finish()));
        check(size <= bytes && size >= bytes * 9 / 10, std::format("AMV utuh: {} dari {} byte ({:.0f}%)", size, bytes, 100. * size / bytes));
    }
    Clip still = load("data/buatan/bt709_full.mp4", 0, 0, 1);
    const fs::path a = save(still, dir / "bebas.mp4", {.fps = {480, 1}}, 480), b = save(still, dir / "longgar.mp4", {.maxBytes = 60'000'000, .fps = {480, 1}}, 480);
    check(fs::file_size(b) <= fs::file_size(a) * 11 / 10, std::format("batas longgar tidak menggemukkan berkas: {} dan {}", fs::file_size(a), fs::file_size(b)));
    check(throws<std::runtime_error>([&] { save(voice, dir / "mustahil.mp4", {.maxBytes = 100'000, .fps = {480, 1}}, 4800, 0, 10); }), "batas yang lebih kecil daripada suaranya ditolak");
}

static void files() {
    const Clip c = load("data/buatan/h264_5994.mp4", 0, 0, 10);
    const fs::path source = dir / L"klip 100% & 日本 'a'.mp4";
    fs::copy_file(c.file, source);
    const fs::path first = outputPath(source, 480, false);
    check(first == dir / "480fps" / L"klip 100% & 日本 'a'_480fps.mp4", "nama hasil 480 fps benar");
    check(outputPath(source, 480, true).filename() == L"klip 100% & 日本 'a'_slowmo8x.mp4" && outputPath(source, 240, true).filename() == L"klip 100% & 日本 'a'_slowmo4x.mp4", "nama slow-mo benar");
    Clip k = c;
    k.file = source;
    check(save(k, first, {.fps = {480, 1}}, 20) == first && fs::exists(first), "nama dengan spasi, %, &, dan huruf Jepang tersimpan");
    const fs::path second = outputPath(source, 480, false);
    check(second.filename() == L"klip 100% & 日本 'a'_480fps_2.mp4", "nama yang sudah ada diberi nomor 2");
    save(k, second, {.fps = {480, 1}}, 20);
    check(outputPath(source, 480, false).filename() == L"klip 100% & 日本 'a'_480fps_3.mp4", "lalu nomor 3");

    const Bytes before = readFile(first);
    const fs::path other = save(k, first, {.fps = {480, 1}}, 20);
    check(other != first && fs::exists(other) && readFile(first) == before, "berkas yang muncul lebih dulu tidak ditimpa: " + std::to_string(fs::exists(other)));

    const fs::path dropped = dir / "dibuang.mp4", part = dir / "dibuang.mp4.part";
    {
        const auto out = VideoOut::create(dropped, c.file, c.info, {.fps = {480, 1}});
        for (int i = 0; i < 5; ++i) out->write(c.frames[0]->nv12);
        check(fs::exists(part) && !fs::exists(dropped), "selama menyimpan hanya ada .part");
        check(throws<std::runtime_error>([&] { VideoOut::create(dropped, c.file, c.info, {.fps = {480, 1}}); }) && fs::exists(part), "render kedua ke nama yang sama ditolak");
        GpuBuf wrong(100);
        check(throws<std::invalid_argument>([&] { out->write(wrong); }), "ukuran frame salah ditolak");
    }
    check(!fs::exists(part) && !fs::exists(dropped), "dibuang tanpa finish: tidak ada sisa");
    std::ofstream(part) << "sisa render yang terputus";
    check(fs::file_size(save(c, dropped, {.fps = {480, 1}}, 20)) > 1000 && !fs::exists(part), "sisa .part lama diganti");
    check(throws<std::runtime_error>([&] { const auto out = VideoOut::create(dir / "kosong.mp4", c.file, c.info, {.fps = {480, 1}}); out->finish(); }) && !fs::exists(dir / "kosong.mp4") && !fs::exists(dir / "kosong.mp4.part"), "tanpa frame: ditolak tanpa sisa");
    VideoInfo endless = c.info;
    endless.duration = 1e6;
    try { VideoOut::create(dir / "besar.mp4", c.file, endless, {.fps = {480, 1}}); check(false, "ruang disk kurang ditolak sebelum mulai"); }
    catch (const std::runtime_error& e) { check(std::string(e.what()).find("Ruang disk") == 0 && !fs::exists(dir / "besar.mp4.part"), std::string("ruang disk kurang ditolak sebelum mulai: ") + e.what()); }
    std::ofstream(dir / "berkas") << "x";
    try { save(c, dir / "berkas" / "a.mp4", {.fps = {480, 1}}, 2); check(false, "folder yang tidak bisa dibuat ditolak"); }
    catch (const std::runtime_error& e) { check(std::string(e.what()).find("Folder") != std::string::npos, std::string("folder yang tidak bisa dibuat ditolak: ") + e.what()); }

    // Video kecil dan genap ganjilnya encoder: ditolak dengan alasan, bukan macet.
    const Clip odd = load("data/buatan/ukuran_1000x562.mp4", 0, 0, 5);
    auto p = probe(save(odd, dir / "1000.mp4", {.fps = {480, 1}}, 40));
    check(p["width"] == "1000" && p["height"] == "562", "ukuran 1000x562 tetap " + p["width"] + "x" + p["height"]);
}

int main(int argc, char** argv) {
    const std::string part = argc > 1 ? argv[1] : "";
    pickGpu();
    for (const auto& [name, test] : {std::pair{"codec", codecs}, {"besar", large}, {"suara", audio}, {"batas", limit}, {"berkas", files}}) {
        if (!part.empty() && part != name) continue;
        dir = fs::absolute(fs::path("out/uji-simpan") / name);
        fs::remove_all(dir);
        fs::create_directories(dir);
        try { test(); } catch (const std::exception& e) { check(false, std::string(name) + ": " + e.what()); }
        if (!failures) fs::remove_all(dir);
    }
    return verdict();
}
