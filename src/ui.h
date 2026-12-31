// Isi jendela: antrean, pengaturan, gambar klip, dan tombol render. Digambar dengan Dear ImGui, tanpa mengenal Windows atau D3D11.
#pragma once
#include "queue.h"

#include <imgui.h>

#include <functional>
#include <map>
#include <set>

struct Picture {                    // gambar satu klip; 0 = belum ada
    ImTextureID thumb = 0;          // kecil, untuk daftar
    ImTextureID large = 0;          // besar, hanya untuk klip yang dipilih
    ImTextureID glass = 0;          // yang besar, sudah diburamkan
    float aspect = 16.f / 9;
    std::string problem;            // klip tidak bisa dibaca
};

struct Host {                       // yang hanya bisa dilakukan jendela Windows
    std::function<void()> chooseClips;
    std::function<std::filesystem::path()> chooseFolder;                 // kosong = tidak jadi
    std::function<void(const std::filesystem::path&)> showInFolder;
    std::function<void()> minimize, maximize, close;   // close bertanya dulu kalau masih merender
    std::function<void()> quit;                                          // menutup tanpa bertanya
    std::function<Picture(int id)> picture;
    bool maximized = false;
    bool motion = true;             // false: pengguna mematikan animasi Windows
};

class Ui {
public:
    Ui(JobQueue&, Host&);

    void draw(float scale);                                              // di antara NewFrame dan Render
    void add(const std::vector<std::filesystem::path>&);                 // berkas atau folder
    void askClose();                                                     // render masih berjalan
    int selected() const { return selected_; }                           // id klip; 0 = tidak ada
    bool moving() const { return moving_; }                              // ada animasi yang belum selesai
    const std::map<std::string, ImVec4>& places() const { return places_; }  // nama tombol dan kotaknya (x0, y0, x1, y1)

private:
    ImVec2 at(float x, float y) const { return {x * s_, y * s_}; }
    void text(ImVec2 p, const std::string&, float size, ImU32, ImFont* = nullptr, float width = 0);   // width > 0: dipotong dengan ...
    ImVec2 measure(const std::string&, float size, ImFont* = nullptr);
    ImFont* use(ImFont*, float size);                                    // PushFont dengan ukuran huruf seperti di program lain
    void fontsFor(const std::string&);
    void panel(ImVec2 a, ImVec2 b, float round, bool frost = false);
    bool hit(const std::string& name, ImVec2 a, ImVec2 b, bool enabled = true);
    bool pill(const std::string& name, const std::string& label, ImVec2 rightTop, bool main, bool enabled = true, float* width = nullptr);
    int choose(const std::string& name, float x, float y, float w, const std::vector<std::pair<const char*, const char*>>&, int on, bool enabled = true, bool numbers = false);
    void titleBar(float w);
    void list(ImVec2 a, ImVec2 b);
    void settings(ImVec2 a, ImVec2 b);
    void options(ImVec2 corner);
    void preview(ImVec2 a, ImVec2 b);
    void bar(ImVec2 a, ImVec2 b);
    void menu();
    void question();
    void remove(int id);
    void apply(const JobSettings&, int id);
    void rate(float x, float& y, float w, bool enabled);
    JobSettings current() const;
    void begin();

    JobQueue& queue_;
    Host& host_;
    ImFont* normal_ = nullptr;
    ImFont* bold_ = nullptr;
    ImFont* number_ = nullptr;
    std::set<std::string> loaded_;                                       // font tambahan yang sudah dimuat
    std::map<std::string, ImVec4> places_;
    std::map<std::string, float> slide_;
    JobSettings fresh_;                                                  // untuk klip yang ditambahkan berikutnya
    Picture picture_;                                                    // klip yang dipilih
    ImVec2 picture0_, picture1_;
    float s_ = 1;
    int selected_ = 0, menuFor_ = 0, dragging_ = 0;
    double limit_ = 0;
    int fps_ = 0, fpsFor_ = 0;                                           // angka yang sedang diketik, dan klipnya
    bool moving_ = false, asking_ = false, openMenu_ = false;
};
