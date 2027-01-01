// Uji pembaca pratinjau dan warnanya. Jalankan dari folder proyek: test_player.exe [frame|warna|laju|yunploprem-cli_periksa.exe]
#include "ffmpeg_uji.h"
#include "../src/picture.h"
#include "../src/player.h"
#include "../src/video_in.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
static fs::path cli = "build/yunploprem-cli.exe";

static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }

static uint64_t mark(const Bytes& b) {  // FNV-1a per 8 byte
    uint64_t h = 1469598103934665603u, v;
    for (size_t i = 0; i + 8 <= b.size(); i += 8) { std::memcpy(&v, &b[i], 8); h = (h ^ v) * 1099511628211u; h ^= h >> 29; }
    return h;
}

template <class F> static bool until(F f, double limit = 5000) {
    for (const auto t = Clock::now(); ms(t) < limit; std::this_thread::sleep_for(std::chrono::microseconds(300))) if (f()) return true;
    return false;
}

static bool grab(Player& p, int64_t f, Bytes& b, int64_t stride = 1) {
    b.resize(size_t(p.head().bytes));
    p.want(f, stride);
    return until([&] { return p.copy(f, b.data()); });
}

static void frames(const fs::path& clip) {
    const std::string name = clip.filename().string();
    try {
        std::vector<uint64_t> want;
        std::vector<double> time;
        const auto in = VideoIn::open(clip);
        while (const auto f = in->next()) { want.push_back(mark(download(f->nv12))); time.push_back(f->time); }
        Player p(cli, clip);
        if (!until([&] { return p.ready() || !p.problem().empty(); }) || !p.ready()) { check(false, name + ": tidak terbuka: " + p.problem()); return; }
        const auto& v = in->info();
        bool times = p.frames() == int64_t(want.size());
        for (int64_t i = 0; times && i < p.frames(); ++i) times &= std::abs(p.time(i) - time[size_t(i)]) < 1e-9 && p.at(p.time(i)) == i && p.at((p.time(i) + p.time(i + 1)) / 2) == i;
        check(times && p.head().width == v.width && p.head().height == v.height && p.head().bits == v.bits, name + ": waktu dan nomor " + std::to_string(want.size()) + " frame benar");
        Bytes b;
        int wrong = 0;
        auto same = [&](int64_t f) {
            const bool came = grab(p, f, b);
            if (came && mark(b) == want[size_t(f)]) return;
            ++wrong;
            const auto as = std::find(want.begin(), want.end(), mark(b));
            printf("       frame %lld: %s, isinya frame %lld\n", static_cast<long long>(f), came ? "salah" : "tidak datang", as == want.end() ? -1 : static_cast<long long>(as - want.begin()));
        };
        std::mt19937 random(7);
        double worst = 0, sum = 0;
        for (int i = 0; i < 50; ++i) { const auto t = Clock::now(); same(int64_t(random() % want.size())); worst = std::max(worst, ms(t)); sum += ms(t); }
        check(!wrong, name + ": 50 lompatan acak, " + std::to_string(wrong) + " salah");
        printf("       lompatan rata-rata %.0f ms, terlama %.0f ms\n", sum / 50, worst);
        wrong = 0;
        const int64_t middle = int64_t(want.size()) / 2;
        for (int64_t i = 0; i < std::min<int64_t>(20, middle); ++i) same(middle + i);
        for (int64_t i = 20; i-- > 0;) same(std::max<int64_t>(0, middle - 20 + i));
        same(0); same(int64_t(want.size()) - 1); same(0);
        check(!wrong, name + ": maju, mundur, awal, dan akhir, " + std::to_string(wrong) + " salah");
        wrong = 0;  // bolak-balik sebelum sekitarnya selesai diisi
        for (int i = 0; i < 12 && !wrong; ++i) { same(2); if (i % 2) std::this_thread::sleep_for(std::chrono::milliseconds(200)); same(int64_t(want.size()) - 2); }
        check(!wrong, name + ": bolak-balik dua frame berjauhan, " + std::to_string(wrong) + " salah");
        wrong = 0;
        for (int64_t f = 0; f < int64_t(want.size()); f += 7) { grab(p, f, b, 7); wrong += mark(b) != want[size_t(f)]; }
        check(!wrong, name + ": putar cepat tiap 7 frame, " + std::to_string(wrong) + " salah");
    } catch (const std::exception& e) { check(false, name + ": " + e.what()); }
}

struct Screen {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    Screen() { if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) throw std::runtime_error("D3D11"); }
    Bytes read(ID3D11ShaderResourceView* v, int& w, int& h) {
        Microsoft::WRL::ComPtr<ID3D11Resource> r;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> t, copy;
        v->GetResource(&r);
        r.As(&t);
        D3D11_TEXTURE2D_DESC d;
        t->GetDesc(&d);
        d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        device->CreateTexture2D(&d, nullptr, &copy);
        context->CopyResource(copy.Get(), t.Get());
        D3D11_MAPPED_SUBRESOURCE m;
        context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m);
        w = int(d.Width); h = int(d.Height);
        Bytes out(size_t(w) * size_t(h) * 3);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) for (int c = 0; c < 3; ++c) out[(size_t(y) * size_t(w) + size_t(x)) * 3 + size_t(c)] = static_cast<uint8_t*>(m.pData)[size_t(y) * m.RowPitch + size_t(x) * 4 + size_t(c)];
        context->Unmap(copy.Get(), 0);
        return out;
    }
};

static void colors(Screen& screen, const fs::path& clip) {
    const std::string name = clip.filename().string();
    Player p(cli, clip);
    if (!until([&] { return p.ready() || !p.problem().empty(); }) || !p.ready()) { check(false, name + ": tidak terbuka: " + p.problem()); return; }
    Picture11 picture(screen.device.Get(), screen.context.Get());
    Bytes b;
    grab(p, 10, b);
    picture.set(p.head(), 1e6f, [&](uint8_t* to) { std::memcpy(to, b.data(), b.size()); return true; });
    int w = 0, h = 0;
    const Bytes got = screen.read(picture.view(), w, h);
    // ffmpeg membaca tanda warna klip sendiri, lalu memutar gambarnya menurut catatan putaran.
    const Bytes ref = output("ffmpeg.exe", "-i \"" + clip.string() + "\" -map 0:v:0 -vf \"select='eq(n,10)',scale=in_color_matrix=" + (p.head().red == .299 ? "bt601" : p.head().red == .2627 ? "bt2020" : "bt709") + ":in_range=" +
                             (p.head().fullRange ? "full" : "limited") + ":flags=bilinear+accurate_rnd+full_chroma_int+full_chroma_inp,format=rgb24\" -frames:v 1 -f rawvideo -");
    if (name == "anamorf.mp4") check(std::abs(picture.aspect() - 16.f / 9) < 1e-4f, name + ": tampil 16:9");
    if (got.size() != ref.size()) { check(false, name + ": ukuran " + std::to_string(got.size()) + " lawan " + std::to_string(ref.size())); return; }
    // Hanya bagian yang warnanya rata: di tepi, cara memperbesar warna memang berbeda antar program.
    int64_t flat = 0, off = 0;
    int most = 0;
    double mean = 0;
    auto at = [&](int x, int y, int c) { return int(ref[(size_t(y) * size_t(w) + size_t(x)) * 3 + size_t(c)]); };
    for (int y = 3; y < h - 3; ++y) for (int x = 3; x < w - 3; ++x) {
        bool even = true;
        for (int c = 0; c < 3 && even; ++c) for (const int d : {-3, 3}) even &= std::abs(at(x, y, c) - at(x + d, y, c)) <= 1 && std::abs(at(x, y, c) - at(x, y + d, c)) <= 1;
        for (int c = 0; c < 3; ++c) {
            const int d = std::abs(at(x, y, c) - got[(size_t(y) * size_t(w) + size_t(x)) * 3 + size_t(c)]);
            mean += d;
            if (even) { ++flat; off += d > 2; most = std::max(most, d); }
        }
    }
    mean /= double(got.size());
    char text[200];
    snprintf(text, sizeof text, "%s: %dx%d, bagian rata %.0f%%, lebih dari 2 tingkat: %.4f%% (paling jauh %d), rata-rata semua %.2f", name.c_str(), w, h, 100. * double(flat) / double(got.size()), 100. * double(off) / double(std::max<int64_t>(1, flat)), most, mean);
    check(flat > int64_t(got.size()) / 50 && double(off) < 1e-4 * double(flat) && mean < 1.5, text);
}

static fs::path long480() {  // hasil 480 fps 1080p sungguhan
    const fs::path f = fs::absolute("out/uji-player/hasil480.mp4");
    if (!fs::exists(f)) {
        fs::create_directories(f.parent_path());
        const std::string cmd = "\"\"" + fs::absolute("build/yunploprem-cli.exe").string() + "\" data/klip/video_v12.mp4 --out \"" + f.string() + "\" --mesin medium --start 5 --seconds 5 >nul\"";
        if (std::system(cmd.c_str())) throw std::runtime_error("klip 480 fps tidak bisa dibuat");
    }
    return f;
}

static void speed() {
    Player p(cli, long480());
    if (!until([&] { return p.ready(); })) { check(false, "hasil 480 fps tidak terbuka"); return; }
    Bytes b;
    grab(p, 0, b);
    // Putar seperti jendela: 60 gambar per detik; gambar yang belum siap = patah.
    for (const auto& [rate, name] : {std::pair(1., "1x"), {1. / 8, "1/8"}, {1. / 16, "1/16"}}) {
        const int64_t stride = std::max<int64_t>(1, std::llround(rate * 480 / 60));
        int late = 0, shown = 0;
        double t = .5;
        grab(p, p.at(t) / stride * stride, b, stride);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        for (auto tick = Clock::now(); shown < 180; ++shown) {
            tick += std::chrono::microseconds(16667);
            t += rate / 60;
            const int64_t f = p.at(t) / stride * stride;
            p.want(f, stride);
            late += !p.copy(f, b.data());
            std::this_thread::sleep_until(tick);
        }
        check(!late, std::string("putar ") + name + ": " + std::to_string(late) + " dari " + std::to_string(shown) + " gambar terlambat");
    }
    std::mt19937 random(3);
    std::vector<double> took;
    for (int i = 0; i < 60; ++i) { const auto t = Clock::now(); grab(p, int64_t(random() % uint64_t(p.frames())), b); took.push_back(ms(t)); }
    std::sort(took.begin(), took.end());
    char text[120];
    snprintf(text, sizeof text, "lompatan di hasil 480 fps: tengah %.0f ms, terlama %.0f ms (batas 250)", took[30], took.back());
    check(took.back() < 250, text);
}

int main(int argc, char** argv) try {
    std::string part;
    for (int i = 1; i < argc; ++i) if (fs::path(argv[i]).extension() == ".exe") cli = fs::path("build") / argv[i]; else part = argv[i];
    cli = fs::absolute(cli);
    const fs::path made = "data/buatan";
    if (part.empty() || part == "frame") {
        for (const char* f : {"h264_60.mkv", "h264_5994.mp4", "vfr.mp4", "hevc10.mp4", "av1.mp4", "tanpa_waktu.avi", "potong_kiri_atas.mp4"}) frames(made / f);
        frames(long480());
        Player bad(cli, made / "terpotong.mp4");
        until([&] { return bad.ready() || !bad.problem().empty(); });
        check(bad.problem().find("rusak") != std::string::npos || bad.problem().find("terpotong") != std::string::npos, "klip rusak: " + bad.problem());
    }
    if (part.empty() || part == "warna") {
        Screen s;
        for (const char* f : {"h264_60.mkv", "bt601.mp4", "bt2020.mp4", "anamorf.mp4", "bt709_full.mp4", "hevc10.mp4", "putar90.mp4", "potong_kiri_atas.mp4"}) colors(s, made / f);
    }
    if (part.ends_with(".mp4")) for (int i = 0; i < 6; ++i) frames(made / part);
    if (part.empty() || part == "laju") speed();
    return verdict();
} catch (const std::exception& e) { std::cout << "GAGAL  " << e.what() << std::endl; return 1; }
