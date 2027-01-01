// Isi jendela: antrean, pengaturan klip, pratinjau, tombol render, dan halaman Pengaturan. Digambar dengan Dear ImGui, tanpa mengenal Windows atau D3D11.
#pragma once
#include "prefs.h"
#include "queue.h"
#include "viewer.h"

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

enum class Then { Nothing, Close, Sleep, ShutDown };   // setelah semua klip selesai; hanya untuk sekali ini

struct Host {                       // yang hanya bisa dilakukan jendela Windows
    std::function<void()> chooseClips;
    std::function<std::filesystem::path()> chooseSource;                 // folder berisi video; kosong = tidak jadi
    std::function<std::filesystem::path()> chooseFolder;                 // kosong = tidak jadi
    std::function<void(const std::filesystem::path&)> showInFolder;
    std::function<void(const std::filesystem::path&)> openFile;          // dengan program bawaan Windows
    std::function<void(Then)> finish;                                    // tutup aplikasi, tidurkan, atau matikan PC
    std::function<std::vector<std::pair<std::string, std::string>>()> about;  // versi, kartu grafis, dan sejenisnya
    std::filesystem::path data;                                          // folder pengaturan
    std::function<void()> minimize, maximize, close;   // close bertanya dulu kalau masih merender
    std::function<void()> quit;                                          // menutup tanpa bertanya
    std::function<Picture(int id)> picture;
    bool maximized = false;
    bool motion = true;             // false: pengguna mematikan animasi Windows
};

struct Strip {                      // isi pita frame
    std::string made;               // satu huruf per frame hasil: a = frame asli, b = buatan AI, d = ditahan
    struct Hold { double from, to; int frames; };
    std::vector<Hold> holds;        // lama tiap gambar klip asli bertahan, detik; lebih dari satu frame = tersendat
};
Strip stripOf(const Trial&);

class Ui {
public:
    Ui(JobQueue&, Host&, Viewer&, Prefs&);

    void ready();                                                        // sebelum NewFrame: memasang bahasa yang dipilih dan hurufnya
    void draw(float scale);                                              // di antara NewFrame dan Render
    void addFolder();
    void add(const std::vector<std::filesystem::path>&);                 // berkas atau folder
    void askClose();                                                     // render masih berjalan
    int selected() const { return selected_; }                           // id klip; 0 = tidak ada
    void allDone();                                                      // antrean habis: menjalankan `then` setelah hitungan mundur
    Then then = Then::Nothing;
    const std::set<std::string>& cut() const { return cut_; }            // tulisan yang tidak muat di tempatnya, untuk uji
    bool moving() const { return moving_; }                              // ada animasi yang belum selesai
    const std::map<std::string, ImVec4>& places() const { return places_; }  // nama tombol dan kotaknya (x0, y0, x1, y1)

private:
    ImVec2 at(float x, float y) const { return {x * s_, y * s_}; }
    void text(ImVec2 p, const std::string&, float size, ImU32, ImFont* = nullptr, float width = 0);   // width > 0: dipotong dengan ...
    ImVec2 measure(const std::string&, float size, ImFont* = nullptr);
    ImFont* use(ImFont*, float size);                                    // PushFont dengan ukuran huruf seperti di program lain
    void fontsFor(const std::string&);
    void merge(const std::string& file, std::initializer_list<ImFont*>);
    float widest(float least, std::initializer_list<std::pair<std::string, float>>);  // lebar kotak dialog supaya isinya muat; satuannya sebelum skala
    void panel(ImVec2 a, ImVec2 b, float round, bool frost = false);
    bool hit(const std::string& name, ImVec2 a, ImVec2 b, bool enabled = true);
    bool pill(const std::string& name, const std::string& label, ImVec2 rightTop, bool main, bool enabled = true, float* width = nullptr);
    int choose(const std::string& name, float x, float y, float w, const std::vector<std::pair<const char*, const char*>>&, int on, bool enabled = true, bool numbers = false);
    void titleBar(float w);
    void list(ImVec2 a, ImVec2 b);
    void settings(ImVec2 a, ImVec2 b);
    void options(ImVec2 corner);
    void preview(ImVec2 a, ImVec2 b);
    void transport(ImVec2 a, ImVec2 b);
    void timeline(ImVec2 a, ImVec2 b, const Job&);
    void strip(ImVec2 a, ImVec2 b, const Trial&);
    const Trial* tested() const;                                         // hasil uji klip yang dipilih; nullptr = belum ada
    void tryOut();
    void presets(ImVec2 corner);
    void pages(ImVec2 a, ImVec2 b);
    void later();
    void keys();
    void toggle();
    void mark(bool from);
    void bar(ImVec2 a, ImVec2 b);
    struct Row { const char* name; const char* label; const char* key; bool shown; std::function<void()> run; };
    void rows(const char* popup, ImVec2 where, float wide, const std::vector<Row>&);
    void menu();
    void chores();
    void all();
    void question();
    void select(int id);
    void remove(std::set<int> ids);
    void keep();
    void edit(const std::function<void(JobSettings&)>&);
    void edit(const std::function<void(JobSettings&)>&, const std::set<int>& ids);
    void rate(float x, float& y, float w, bool enabled, const JobSettings& now, double fps, const std::function<void(int)>& give);
    bool moves() const { return host_.motion && prefs_.motion; }
    JobSettings current() const;
    void begin();

    JobQueue& queue_;
    Host& host_;
    Viewer& viewer_;
    Prefs& prefs_;
    ImFont* normal_ = nullptr;
    ImFont* bold_ = nullptr;
    ImFont* number_ = nullptr;
    std::string spoken_;                                                 // bahasa yang sedang terpasang
    std::set<std::string> cut_;
    std::set<std::string> loaded_;                                       // font tambahan yang sudah dimuat
    std::map<std::string, ImVec4> places_;
    std::map<std::string, float> slide_;
    Picture picture_;                                                    // klip yang dipilih
    ImVec2 picture0_, picture1_;
    float s_ = 1;
    int selected_ = 0, menuFor_ = 0, dragging_ = 0;
    std::set<int> chosen_;                                               // semua yang dipilih, termasuk selected_
    double limit_ = 0;
    int fps_ = 0;                                                        // angka yang sedang diketik
    bool typing_ = false;
    std::function<void(int)> typed_;                                     // penerimanya, tetap sama walau klip lain dipilih
    ImVec2 choresAt_;
    int page_ = -1;                                                      // halaman Pengaturan yang terbuka; -1 = tutup
    bool wide_ = false;                                                  // hanya pratinjau
    bool popped_ = false;                 // ada daftar terbuka pada gambar sebelumnya
    float split_ = .5f, cutFrom_ = 0, cutTo_ = 0;
    int cutting_ = 0;                                                    // 1 atau 2: ujung potongan yang sedang digeser
    char name_[64] = "";
    std::string broken_;
    std::vector<std::pair<std::string, std::string>> about_;
    double thenAt_ = 0, resetAt_ = 0;
    bool moving_ = false, asking_ = false, openMenu_ = false, counting_ = false;
};
