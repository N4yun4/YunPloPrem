// Antrean dengan pekerja palsu. Jalankan: build\test_queue.exe [folder kerja]
#include "../src/queue.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif
#include <chrono>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
namespace fs = std::filesystem;

int fails = 0;
void check(bool ok, const std::string& what) { std::cout << (ok ? "lolos  " : "GAGAL  ") << what << "\n"; fails += !ok; }

fs::path here, cli;
fs::path fresh(const std::string& name) {
    const fs::path d = here / name;
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}
fs::path clip(const fs::path& d, const std::wstring& name) { std::ofstream(d / (name + L".mp4")) << "klip"; return d / (name + L".mp4"); }
std::string text(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream s; s << f.rdbuf(); return s.str(); }
bool until(JobQueue& q, const std::function<bool()>& ok, int ms = 15000) {
    for (const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms); std::chrono::steady_clock::now() < end; Sleep(5)) { q.poll(); if (ok()) return true; }
    return false;
}
std::string states(const JobQueue& q) {
    std::string s;
    for (const auto& j : q.jobs()) s += "WRPDFC"[int(j.state)];
    return s;
}

// Potongan, salinan, urutan, dan ruang disk.
void tools() {
    const auto d = fresh("alat");
    {
        JobQueue q(d / "set", cli);
        const int a = q.add(clip(d, L"klip 10")), b = q.add(clip(d, L"klip 2")), c = q.add(clip(d, L"klip 1"));
        check(!q.trim(a, 1, 2), "klip yang belum terbaca tidak bisa dipotong");
        for (const int id : {a, b, c}) q.describe(id, 1920, 1080, 60, 10);
        q.trim(a, 2, 5);
        check(q.find(a)->from == 2 && q.find(a)->to == 5 && q.find(a)->length() == 3 && q.bytesOf(*q.find(a)) * 3 < q.bytesOf(*q.find(b)) + 100 * 3 * 10 && q.secondsOf(*q.find(a)) < q.secondsOf(*q.find(b)) * .31, "potongan memperkecil perkiraan ukuran dan waktu");
        q.trim(b, -3, 10);
        q.trim(c, 9.99, 9.99);
        check(!q.find(b)->from && !q.find(b)->to && q.find(c)->length() > .03 && q.find(c)->length() < .04, "titik di luar klip dirapikan, paling pendek dua frame");
        q.trim(c, 0, 0);
        JobSettings s = q.find(a)->set;
        s.audio = false;
        q.change(a, s);
        const int e = q.copy(a);
        check(q.jobs().size() == 4 && q.jobs()[1].id == e && q.find(e)->from == 2 && !q.find(e)->set.audio, "salinan tepat di bawah aslinya, dengan potongan dan pengaturannya");
        q.sort();
        check(q.jobs()[0].id == c && q.jobs()[1].id == b && q.jobs()[2].id == a, "urut nama: klip 1, 2, 10");
    }
    JobQueue q(d / "set", cli);
    const int e = q.jobs()[3].id;
    check(q.find(e)->from == 2 && q.find(e)->to == 5 && !q.find(e)->set.audio, "potongan dan suara tersimpan");
    q.hurry(e);
    std::string log;
    q.ended = [&](const Job& j, double t) { log += "WRPDFC"[int(j.state)]; if (t < .05 || t > 5) log += '?'; };
    q.start();
    check(until(q, [&] { return q.find(e)->state == JobState::Done; }), "yang didahulukan dirender pertama");
    check(q.find(e)->seconds == 10, "panjang klip asli tidak berubah setelah potongannya dirender");
    const double half = q.progress();
    check(until(q, [&] { return !q.running(); }) && half > .01 && half < .2, std::format("kemajuan seluruh antrean setelah potongan pendek: {:.2f}", half));
    check(log == "DDDD", "kabar tiap klip yang berakhir: " + log);
    std::istringstream lines(text(d / "urutan.log"));
    std::string first;
    std::getline(lines, first);
    check(first.find("--suara|tidak") != std::string::npos && first.find("--start|2.000000|--seconds|3.000000|") != std::string::npos, "potongan sampai ke mesin");
    q.clearDone();
    check(q.jobs().empty(), "hapus yang selesai");

    q.add(clip(d, L"lama ruang"));
    q.keepFree(int64_t(1) << 60);
    q.start();
    check(until(q, [&] { return q.paused(); }) && q.notice().starts_with("Dijeda: ruang di"), "ruang disk kurang: " + q.notice());
    q.resume();
    const bool again = until(q, [&] { return q.paused(); }, 1500);
    check(!again && q.notice().empty(), "setelah dilanjutkan pengguna, tidak dijeda lagi");
    q.cancel();
    until(q, [&] { return !q.running(); });
}

// Antrean yang disimpan versi sebelumnya: 24 kolom, tanpa potongan dan suara.
void older() {
    const auto d = fresh("lama");
    fs::create_directories(d / "set");
    std::ofstream(d / "set/antrean.txt", std::ios::binary) << "yunploprem-antrean\t1\nlaju\t0\t60\nklip\t4\t0\tD:\\a.mp4\t0\t480\t0\t0\t0\t1\t4\t2\t0\t\t\t\t\t0\t0\t1920\t1080\t60\t10\t0\n";
    JobQueue q(d / "set", cli);
    check(q.jobs().size() == 1 && q.jobs()[0].id == 4 && q.jobs()[0].set.audio && q.jobs()[0].set.even && q.jobs()[0].length() == 10 && q.notice().empty(), "antrean versi lama tetap terbaca");
}

// Aturan kutip Windows diperiksa dengan pembacanya sendiri.
void quoting() {
    const std::vector<std::wstring> a{L"C:\\a b\\klip.mp4", L"", L"tanpa", L"kutip\"di tengah", L"akhir garis miring\\", L"\\\\\"", L"日本 🎬", L"tab\tini"};
    int n = 0;
    wchar_t** got = CommandLineToArgvW((L"prog.exe " + commandLine(a)).c_str(), &n);
    check(n == int(a.size()) + 1 && std::equal(a.begin(), a.end(), got + 1), "tanda kutip: semua argumen kembali utuh");
    LocalFree(got);
    JobSettings s;
    s.setAmv(true);
    check(s.limitMB == 60, "AMV jadi mengisi batas 60 MB");
    s.target = 960;
    s.setAmv(false);
    check(s.limitMB == 0 && s.target == 960, "klip mentah mengosongkan batas, pilihan lain tetap");
    s.engine = EngineKind::VfgMedium; s.slowmo = true; s.codec = Codec::Hevc; s.dedupe = false; s.even = false; s.maxGap = 5; s.cut = CutLevel::High; s.limitMB = 12.5; s.folder = L"D:\\hasil ku";
    std::wstring all;
    for (const auto& x : argumentsOf(L"D:\\k\\a.mp4", s)) all += x + L"|";
    check(all == L"D:\\k\\a.mp4|--target|960|--simpan|slowmo|--codec|hevc|--mesin|medium|--duplikat|tidak|--irama|tidak|--diam|5|--cut|tinggi|--suara|ya|--batas-mb|12.5|--out|D:\\hasil ku\\a_slowmo16x.mp4|--untuk-aplikasi|"
          , "pengaturan menjadi perintah");
}

void order() {
    const auto d = fresh("urutan");
    JobQueue q(d / "set", cli);
    const int a = q.add(clip(d, L"satu")), b = q.add(clip(d, L"gagal dua")), c = q.add(clip(d, L"tiga")), e = q.add(clip(d, L"mati empat")), f = q.add(clip(d, L"音楽 lima"));
    fs::remove(d / "tiga.mp4");
    check(q.move(f, 1) && q.jobs()[1].id == f, "klip dipindah ke urutan 2");
    q.start();
    check(until(q, [&] { return !q.running(); }), "antrean selesai sendiri");
    check(states(q) == "DDFFF", "klip gagal tidak menghentikan yang lain: " + states(q));
    check(q.find(b)->message == "Klip rusak di detik 0,5." && q.find(c)->message == "Berkas tidak ditemukan.", "alasan gagal: " + q.find(b)->message + " | " + q.find(c)->message);
    check(q.find(e)->message.find("berhenti mendadak") != std::string::npos, "mesin mati mendadak: " + q.find(e)->message);
    check(!fs::exists(q.find(e)->part) && !fs::exists(d / "mati empat.mp4.hasil.mp4.part"), "sisa .part mesin yang mati dibersihkan");
    const Job& j = *q.find(a);
    check(j.done == 480 && j.total == 480 && j.bytes == 12000000 && fs::exists(j.out) && j.width == 1920 && j.notes.size() == 1, "data klip yang selesai lengkap");
    std::istringstream log(text(d / "urutan.log"));
    std::string l1, l2;
    std::getline(log, l1); std::getline(log, l2);
    check(l1.starts_with("satu|") && l2.starts_with("音楽 lima|"), "urutan render mengikuti antrean");
    q.retry(b);
    check(q.find(b)->state == JobState::Waiting && q.find(b)->message.empty(), "ulangi: kembali menunggu");
}

void control() {
    const auto d = fresh("kendali");
    JobQueue q(d / "set", cli);
    const int a = q.add(clip(d, L"lama satu")), b = q.add(clip(d, L"dua"));
    check(!q.running(), "belum jalan sebelum dimulai");
    q.start();
    check(until(q, [&] { return q.find(a)->done > 50; }) && q.running(), "berjalan");
    JobSettings s; s.target = 240;
    check(!q.remove(a) && !q.change(a, s) && !q.move(a, 1), "klip yang dirender tidak bisa diubah, dipindah, atau dihapus");
    check(!q.move(b, 0), "klip lain tidak bisa dipindah ke depan klip yang dirender");
    check(q.change(b, s) && q.find(b)->set.target == 240, "klip yang menunggu bisa diubah");
    q.pause();
    Sleep(100); q.poll(); Sleep(100); q.poll();
    const auto held = q.find(a)->done;
    Sleep(200); q.poll();
    check(q.find(a)->done == held && q.paused() && q.find(a)->state == JobState::Paused, "jeda");
    q.resume();
    check(until(q, [&] { return q.find(a)->done > held + 20; }) && !q.paused(), "lanjut");
    check(q.secondsOf(*q.find(a)) > 0 && q.secondsLeft() > q.secondsOf(*q.find(a)) - .01, "sisa waktu diketahui");
    q.cancel();
    check(until(q, [&] { return !q.running(); }) && states(q) == "CW", "batal: klip berikutnya tetap menunggu, " + states(q));
    check(!fs::exists(d / "lama satu.mp4.hasil.mp4.part"), "batal: tidak ada sisa");
    q.start();
    check(until(q, [&] { return !q.running(); }) && states(q) == "CD", "mulai lagi: yang dibatalkan tidak ikut, " + states(q));
    q.change(b, {});
    check(q.find(b)->state == JobState::Waiting && q.find(b)->done == 0, "mengubah klip yang selesai membuatnya menunggu lagi");
    q.retry(a);
    q.start();
    until(q, [&] { return q.find(a)->done > 20; });
    q.pause(); Sleep(50); q.cancel();
    check(until(q, [&] { return !q.running(); }, 5000), "batal saat dijeda");
}

void keep() {
    const auto d = fresh("simpan");
    const auto src = clip(d, L"lama 日本 satu"), other = d / "punya orang.mp4.part";
    std::ofstream(other) << "x";
    int b = 0;
    JobSettings s;
    s.setAmv(true); s.target = 960; s.engine = EngineKind::Rife; s.slowmo = true; s.codec = Codec::Av1; s.dedupe = false; s.even = false; s.maxGap = 2; s.cut = CutLevel::Off; s.limitMB = 33.5; s.folder = d / L"hasil 日本";
    {
        JobQueue q(d / "set", cli);
        b = q.add(clip(d, L"dua"), s);
        q.add(clip(d, L"tiga"));
        q.describe(b, 1280, 720, 23.976, 12.25);
        q.measured(b, 31000);
    }
    {
        JobQueue q(d / "set", cli);
        const Job* j = q.find(b);
        check(j && q.jobs().size() == 2 && j->set == s && j->width == 1280 && j->seconds == 12.25 && j->bytesPerFrame == 31000, "pengaturan kembali setelah dibuka lagi");
        check(q.add(src) > b + 1, "id baru tidak bentrok");
    }
    // Aplikasi mati paksa di tengah render: proses kedua menjalankan antrean lalu mematikan dirinya.
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(self) + L"\" --mati \"" + (d / "set").wstring() + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    WaitForSingleObject(pi.hProcess, 20000);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    const fs::path part = fs::path(src) += L".hasil.mp4.part";
    const bool left = fs::exists(part);
    Sleep(300);
    JobQueue q(d / "set", cli);
    check(states(q) == "DDW", "mati paksa: klip yang berjalan kembali menunggu, " + states(q));
    check(!fs::exists(part) && fs::exists(other), std::string("mati paksa: .part miliknya dibersihkan, milik lain dibiarkan") + (left ? "" : " (mesin sempat membersihkan sendiri)"));
    const auto size = text(part).size();
    Sleep(300);
    check(size == text(part).size() && !fs::exists(part), "mesinnya ikut berhenti");
}

void broken() {
    const auto d = fresh("rusak");
    fs::create_directories(d / "set");
    for (const std::string& bad : {std::string("bukan antrean\n\x01\x02"), std::string("yunploprem-antrean\t1\nklip\t"), std::string("yunploprem-antrean\t1\nklip\t1\t0\tx\ty"), std::string("yunploprem-antrean\t99\n")}) {
        std::ofstream(d / "set/antrean.txt", std::ios::binary) << bad;
        JobQueue q(d / "set", cli);
        bool kept = false;
        for (const auto& e : fs::directory_iterator(d / "set")) kept |= e.path().filename() != "antrean.txt" && text(e.path()) == bad;
        check(q.jobs().empty() && !q.notice().empty() && kept, "antrean rusak disisihkan: " + q.notice());
        q.add(clip(d, L"a"));
    }
    check(JobQueue(d / "set", cli).jobs().size() == 1, "antrean baru tetap tersimpan");
    JobQueue q(d / "lain", d / "tidak ada.exe");
    q.add(clip(d, L"b"));
    q.start();
    until(q, [&] { return !q.running(); });
    check(states(q) == "F" && !q.jobs()[0].message.empty(), "mesin hilang: " + q.jobs()[0].message);
}

void estimates() {
    const auto d = fresh("kira");
    JobQueue q(d / "set", cli);
    JobSettings s;
    const int a = q.add(clip(d, L"a"), s);
    check(q.secondsOf(*q.find(a)) < 0 && q.bytesOf(*q.find(a)) < 0, "belum diketahui sebelum klip dibaca");
    q.describe(a, 1920, 1080, 60, 10);
    check(std::abs(q.secondsOf(*q.find(a)) - 4800 * 2.0736 / 50) < 1, "Kualitas 1080p 10 detik: dari tebakan awal");
    check(q.bytesOf(*q.find(a)) == 4800 * 25000, "ukuran: 25 KB per frame");
    q.measured(a, 40000);
    check(q.bytesOf(*q.find(a)) == 4800 * 40000, "ukuran memakai hasil Uji 1 detik");
    s.engine = EngineKind::VfgMedium; s.setAmv(true);
    q.change(a, s);
    check(std::abs(q.secondsOf(*q.find(a)) - 4800 * 2.0736 / 250) < 1 && q.bytesOf(*q.find(a)) == 60000000, "Cepat dan batas 60 MB");
    q.describe(a, 3840, 2160, 60, 1e7);
    s.setAmv(false);
    q.change(a, s);
    check(q.roomProblem().find("Ruang") != std::string::npos, "ruang kurang: " + q.roomProblem());
}

// "Uji 1 detik": satu detik klip ke berkas sementara, tanpa mengubah antreannya.
void trial() {
    const auto d = fresh("uji");
    const fs::path temp = d / "set/uji";
    const auto count = [&] { int n = 0; std::error_code e; for (const auto& f : fs::directory_iterator(temp, e)) n += f.is_regular_file(); return n; };
    const auto args = [&] { std::istringstream s(text(d / "urutan.log")); std::string l, last; while (std::getline(s, l)) last = l; return last; };
    JobQueue q(d / "set", cli);
    const int a = q.add(clip(d, L"a")), b = q.add(clip(d, L"lama b")), c = q.add(clip(d, L"gagal c"));
    check(!q.tryOut(a, 0), "klip yang belum terbaca tidak bisa diuji");
    for (const int id : {a, b, c}) q.describe(id, 1920, 1080, 60, 10);
    int told = 0;
    q.tried = [&](int id) { told = id; };
    check(q.secondsToTry(*q.find(a)) > 15 && q.secondsToTry(*q.find(a)) < 25, std::format("perkiraan lama uji Kualitas: {:.0f} detik", q.secondsToTry(*q.find(a))));
    check(q.tryOut(a, 4) && q.testing() == a && !q.running() && q.trial(a)->state == JobState::Running, "uji berjalan, antrean tidak");
    check(until(q, [&] { return !q.testing(); }) && told == a, "uji selesai dan dikabarkan");
    const Trial* t = q.trial(a);
    check(t && t->state == JobState::Done && t->from == 4 && t->to == 5 && fs::exists(t->out) && t->out.parent_path() == fs::absolute(temp) && t->done == 480, "hasil uji ada di folder sementara");
    check(t->fps == 480 && t->originals.size() == 2 && t->originals[1].same && t->originals[1].time == .5 && t->steps.size() == 3 && t->steps[1].b == 2 && t->steps[1].t == .5f, "isi tiap frame tercatat");
    check(states(q) == "WWW" && q.find(a)->bytesPerFrame == 25000 && q.find(a)->out.empty(), "klipnya tetap menunggu, ukuran per frame tercatat");
    check(args().find("--start|4.000000|--seconds|1.000000|") != std::string::npos && args().find("|--langkah|--ekor|1.000000") != std::string::npos && args().find("--batas-mb|0|") != std::string::npos, "perintah: " + args());

    const auto span = [&](double at) { q.tryOut(a, at); const Trial x = *q.trial(a); return std::pair(x.from, x.to); };
    check(span(9.7) == std::pair(9., 10.), "dekat akhir klip: satu detik terakhir");
    check(until(q, [&] { return !q.testing(); }) && args().find("--ekor") == std::string::npos, "tidak membaca melewati akhir yang akan dirender");
    q.trim(a, 2, 2.5);
    check(!q.trial(a) && !q.testing(), "memotong klip membuang hasil uji");
    check(span(8) == std::pair(2., 2.5), "di luar potongan: hanya bagian yang akan dirender");
    q.trim(a, 0, 0);
    JobSettings s;
    s.setAmv(true);
    q.change(a, s);
    check(!q.trial(a), "mengubah pengaturan membuang hasil uji");
    q.tryOut(a, 1);
    until(q, [&] { return !q.testing(); });
    const std::string l = args();
    const double limit = std::stod(l.substr(l.find("--batas-mb|") + 11));
    check(std::abs(limit - 60 * 1.25 / 10.25) < .01, std::format("batas 60 MB untuk 10 detik: {:.2f} MB untuk satu detik", limit));
    check(q.bytesOf(*q.find(a)) == 60000000, "perkiraan ukuran tetap memakai batasnya");
    check(count() == 1, std::format("hanya hasil uji terakhir yang disimpan: {} berkas", count()));

    q.tryOut(b, 0);
    until(q, [&] { return q.trial(b) && q.trial(b)->done > 20; });
    check(q.trial(a) && q.secondsToTry(*q.find(b)) < 25, "hasil uji klip lain tetap ada selama menguji");
    q.stopTrial();
    check(!q.testing() && !q.trial(b) && count() == 1, std::format("uji dibatalkan tanpa sisa: {} berkas", count()));
    q.tryOut(c, 0);
    until(q, [&] { return !q.testing(); });
    check(q.trial(c) && q.trial(c)->state == JobState::Failed && q.trial(c)->message == "Klip rusak di detik 0,5." && states(q) == "WWW", "uji gagal: alasannya ada, klipnya tetap menunggu");
    q.tryOut(b, 0);
    q.start();
    check(!q.testing() && !q.trial(b) && q.running() && !q.tryOut(b, 0), "render membatalkan uji, dan uji ditolak selama merender");
    until(q, [&] { return q.find(a)->state == JobState::Done; });
    check(!q.trial(a), "setelah klipnya dirender, hasil ujinya dibuang");
    check(!q.tryOut(a, 0), "klip yang sudah selesai tidak perlu diuji");
    q.cancel();
    until(q, [&] { return !q.running(); });
    q.tryOut(c, 0);
    check(q.remove(c) && !q.testing() && !q.trial(c), "menghapus klip menghentikan ujinya");
    q.tryOut(b, 0);
    std::ofstream(temp / "77.mp4") << "sisa";
    {
        JobQueue again(d / "lain", cli);  // antrean lain tidak menyentuh folder ini
        check(fs::exists(temp / "77.mp4"), "folder uji milik antrean lain dibiarkan");
    }
    q.stopTrial();
    JobQueue opened(d / "set", cli);
    check(!count() && !opened.trial(b), "sisa uji dibuang saat aplikasi dibuka");
}

void real(const fs::path& engine, const fs::path& root) {  // tiga potongan dengan mesin sungguhan, yang kedua rusak
    const auto d = fresh("sungguhan");
    fs::copy(root / "data/buatan/h264_60.mkv", d / "a.mkv");
    fs::copy(root / "data/buatan/rusak_tengah.mp4", d / "b.mp4");
    fs::copy(root / "data/buatan/hevc10.mp4", d / "c.mp4");
    JobQueue q(d / "set", engine);
    JobSettings s; s.engine = EngineKind::VfgMedium;
    for (const char* n : {"a.mkv", "b.mp4", "c.mp4"}) q.add(d / n, s);
    q.start();
    until(q, [&] { return !q.running(); }, 60000);
    check(states(q) == "DFD" && q.jobs()[1].message.find("rusak") != std::string::npos && fs::exists(d / "480fps/a_480fps.mp4") && fs::exists(d / "480fps/c_480fps.mp4"),
          "mesin sungguhan: " + states(q) + ", " + q.jobs()[1].message);
    check(q.jobs()[2].bytes == int64_t(fs::file_size(q.jobs()[2].out)), "ukuran hasil benar");
}

int wmain(int argc, wchar_t** argv) {
#ifdef _DEBUG
    for (const int kind : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) { _CrtSetReportMode(kind, _CRTDBG_MODE_FILE); _CrtSetReportFile(kind, _CRTDBG_FILE_STDOUT); }
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
#endif
    SetConsoleOutputCP(CP_UTF8);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const fs::path build = fs::path(self).parent_path();
    cli = build / "pekerja_palsu.exe";
    if (argc == 3 && !wcscmp(argv[1], L"--mati")) {
        JobQueue q(argv[2], cli);
        q.start();
        until(q, [&] { return q.jobs().back().done > 50; });
        TerminateProcess(GetCurrentProcess(), 9);
    }
    here = build.parent_path() / "out/uji-antrean" / fs::path(self).stem();
    quoting(); order(); tools(); older(); control(); keep(); broken(); estimates(); trial(); real(build / "yunploprem-cli.exe", build.parent_path());
    std::cout << (fails ? "ADA YANG GAGAL: " + std::to_string(fails) : "SEMUA LOLOS") << "\n";
    if (!fails) fs::remove_all(here);
    return fails != 0;
}
