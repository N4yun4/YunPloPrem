// Halaman Pengaturan, preset, pintasan keyboard, dan hitungan mundur setelah semua klip selesai.
#include "ui_kit.h"

namespace {
constexpr const char* kPages[] = {"Klip baru", "Render", "Tampilan", "Pintasan", "Tentang"};  // kunci untuk tr()
constexpr const char* kPageNames[] = {"halaman.klip", "halaman.render", "halaman.tampilan", "halaman.pintasan", "halaman.tentang"};
constexpr double kCountdown = 30;
}  // namespace

void Ui::pages(ImVec2 a, ImVec2 b) {
    panel(a, b, 18);
    ImDrawList* d = ImGui::GetWindowDrawList();
    text(a + at(24, 20), tr("Pengaturan"), 20, kText, bold_);
    if (pill("halaman.tutup", tr("Selesai"), {b.x - 20 * s_, a.y + 16 * s_}, false)) page_ = -1;
    float y = a.y + 72 * s_;
    for (int i = 0; i < 5; ++i) {
        const ImVec2 p{a.x + 14 * s_, y}, q{a.x + 190 * s_, y + 38 * s_};
        if (hit(kPageNames[i], p, q)) page_ = i;
        if (i == page_ || ImGui::IsItemHovered()) d->AddRectFilled(p, q, i == page_ ? kOn : kFill, 10 * s_);
        text({p.x + 14 * s_, p.y + 10 * s_}, tr(kPages[i]), 14, i == page_ ? kText : kDim, i == page_ ? bold_ : nullptr, 154 * s_);
        y += 42 * s_;
    }
    if (page_ < 0) return;

    ImGui::SetCursorScreenPos({a.x + 214 * s_, a.y + 68 * s_});
    ImGui::BeginChild("isi", {b.x - a.x - 222 * s_, b.y - a.y - 80 * s_}, 0, ImGuiWindowFlags_NoBackground);
    d = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float x = origin.x, w = std::min(ImGui::GetContentRegionAvail().x - 16 * s_, 760 * s_), right = x + w;
    y = origin.y;
    // Nama dan keterangan di kiri, pengaturnya di kanan.
    auto row = [&](const char* name, const char* why, float control) {
        const float room = w - control * s_ - 16 * s_;
        text({x, y + (why ? 7 : 16) * s_}, name, 15, kText, nullptr, room);
        const float above = y;
        if (why) {
            use(normal_, 13);
            d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {std::floor(x), std::floor(y + 28 * s_)}, kDim, why, nullptr, room);
            y += ImGui::CalcTextSize(why, nullptr, false, room).y - ImGui::GetFontSize();  // keterangan panjang dilipat
            ImGui::PopFont();
        }
        y += 60 * s_;
        d->AddRectFilled({x, y - 4 * s_}, {right, y - 3 * s_}, IM_COL32(255, 255, 255, 16));
        return above + 11 * s_;  // atas pengatur setinggi 35
    };
    auto flag = [&](const char* id, const char* name, const char* why, bool& on) {
        const float top = row(name, why, 46) + 5 * s_;
        const ImVec2 p{right - 46 * s_, top}, q{right, top + 26 * s_};
        const bool pressed = hit(id, p, q);
        if (pressed) { on = !on; keep(); }
        const bool over = ImGui::IsItemHovered();
        d->AddRectFilled(p, q, on ? kAccent : over ? kOn : kWell, 13 * s_);
        if (!on) d->AddRect(p, q, IM_COL32(255, 255, 255, 50), 13 * s_);
        d->AddCircleFilled({on ? q.x - 13 * s_ : p.x + 13 * s_, top + 13 * s_}, 9 * s_, on ? kInk : kText, 32);
    };
    auto pick = [&](const char* id, const char* name, const char* why, float wide, const std::vector<std::pair<const char*, const char*>>& items, int on, bool enabled = true) {
        const float top = row(name, why, wide);
        return choose(id, right - wide * s_, top, wide * s_, items, on, enabled);
    };
    JobSettings& s = prefs_.fresh;
    switch (page_) {
    case 0: {
        text({x, y}, tr("Dipakai untuk klip yang ditambahkan nanti. Klip yang sudah di antrean tidak berubah."), 13, kDim, nullptr, w);
        y += 26 * s_;
        if (const int i = pick("baru.jenis", tr("Jenis klip"), tr("AMV jadi membatasi ukuran berkas 60 MB"), 260, {{"mentah", tr("Klip mentah")}, {"amv", tr("AMV jadi")}}, s.amv); i >= 0) { s.setAmv(i == 1); keep(); }
        {
            float top = row(tr("Fps hasil"), tr("Digeser per 60, atau ketik angka 24 sampai 960"), 330) - 22 * s_;
            const float left = right - 330 * s_;
            // Tulisan dan kelipatannya sudah ada di kiri, jadi yang digambar rate() disembunyikan.
            ImGui::PushClipRect({left - 12 * s_, top + 20 * s_}, {right + 4 * s_, top + 62 * s_}, true);
            rate(left, top, 330 * s_, true, s, 0, [this](int v) { prefs_.fresh.target = v; keep(); });
            ImGui::PopClipRect();
        }
        if (const int i = pick("baru.mode", tr("Mode"), tr("Cepat jauh lebih singkat, gerakan rumit sedikit kurang rapi"), 260, {{"kualitas", tr("Kualitas")}, {"cepat", tr("Cepat")}}, s.engine == EngineKind::VfgHigh ? 0 : 1); i >= 0) { s.engine = i ? EngineKind::VfgMedium : EngineKind::VfgHigh; keep(); }
        if (const int i = pick("baru.simpan", tr("Simpan sebagai"), tr("Slow-mo: semua frame diputar 60 fps, tanpa suara"), 260, {{"asli", tr("Kecepatan asli")}, {"slowmo", tr("Slow-mo")}}, s.slowmo); i >= 0) { s.slowmo = i == 1; keep(); }
        if (const int i = pick("baru.codec", tr("Format"), tr("H.264 paling mudah dibuka di program edit"), 260, {{"h264", "H.264"}, {"hevc", "HEVC"}, {"av1", "AV1"}}, int(s.codec)); i >= 0) { s.codec = Codec(i); keep(); }
        flag("baru.suara", tr("Ikutkan suara klip asli"), tr("Tidak berlaku untuk slow-mo"), s.audio);
        const std::string folder = s.folder.empty() ? tr("Folder fps di samping klip") : utf8(s.folder);
        if (!s.folder.empty()) fontsFor(folder);
        const float top = row(tr("Folder hasil"), folder.c_str(), 200);
        float wide = 0;
        if (pill("baru.folder", tr("Pilih"), {right, top - 2 * s_}, false, true, &wide)) if (const fs::path p = host_.chooseFolder(); !p.empty()) { s.folder = p; keep(); }
        if (!s.folder.empty() && pill("baru.folder.asal", tr("Bawaan"), {right - wide - 8 * s_, top - 2 * s_}, false)) { s.folder.clear(); keep(); }
        break;
    }
    case 1: {
        flag("render.otomatis", tr("Mulai begitu klip ditambahkan"), tr("Tanpa menekan Mulai render"), prefs_.autoStart);
        if (const int i = pick("render.lalu", tr("Setelah semua selesai"), tr("Hanya untuk sekali ini, dan bisa dibatalkan selama 30 detik"), 340, {{"diam", tr("Diam")}, {"tutup", tr("Tutup")}, {"tidur", tr("Tidurkan PC")}, {"mati", tr("Matikan PC")}}, int(then)); i >= 0) then = Then(i);
        constexpr int gigs[] = {0, 2, 5, 10, 20};
        const int at = int(std::find(std::begin(gigs), std::end(gigs), prefs_.keepGB) - std::begin(gigs));
        if (const int i = pick("render.disk", tr("Jeda kalau ruang disk hampir habis"), tr("Sisa ruang di drive tujuan, dalam GB"), 280, {{"0", tr("Mati")}, {"2", "2"}, {"5", "5"}, {"10", "10"}, {"20", "20"}}, at < 5 ? at : -1); i >= 0) { prefs_.keepGB = gigs[i]; keep(); }
        flag("render.kabar", tr("Pemberitahuan Windows saat selesai"), tr("Muncul kalau jendelanya sedang tidak dipakai"), prefs_.notify);
        flag("render.bunyi", tr("Bunyi saat selesai"), nullptr, prefs_.chime);
        flag("render.bersih", tr("Hapus klip yang selesai saat ditutup"), tr("Hanya dari antrean; berkas hasilnya tetap ada"), prefs_.clearDone);
        break;
    }
    case 2: {
        {
            const float top = row(tr("Bahasa"), nullptr, 300) - 2 * s_;
            const std::string shown = prefs_.language == "windows" ? std::format("{} ({})", tr("Ikuti Windows"), language().name) : language().name;
            if (pill("tampilan.bahasa", shown, {right, top}, false)) {
                for (const Language& l : languages()) fontsFor(l.name);
                ImGui::OpenPopup("bahasa");
            }
            auto line = [&](const char* name, const char* code, const char* label) { return Row{name, label, prefs_.language == code ? "•" : nullptr, true, [this, code] { prefs_.language = code; keep(); }}; };
            std::vector<std::string> names;
            for (const Language& l : languages()) names.push_back(std::string("bahasa.") + l.code);
            std::vector<Row> all{line("bahasa.windows", "windows", tr("Ikuti Windows"))};
            for (size_t i = 0; i < names.size(); ++i) all.push_back(line(names[i].c_str(), languages()[i].code, languages()[i].name));
            rows("bahasa", {right - 220 * s_, top + 44 * s_}, 220, all);
        }
        constexpr int sizes[] = {90, 100, 110, 125, 150};
        const int at = int(std::find(std::begin(sizes), std::end(sizes), prefs_.size) - std::begin(sizes));
        if (const int i = pick("tampilan.ukuran", tr("Ukuran tampilan"), tr("Ditambahkan ke skala layar Windows"), 340, {{"90", "90%"}, {"100", "100%"}, {"110", "110%"}, {"125", "125%"}, {"150", "150%"}}, at < 5 ? at : -1); i >= 0) { prefs_.size = sizes[i]; keep(); }
        flag("tampilan.latar", tr("Latar dari gambar klip"), tr("Kalau mati, latarnya warna polos"), prefs_.backdrop);
        flag("tampilan.animasi", tr("Animasi"), host_.motion ? nullptr : tr("Sedang dimatikan oleh Windows"), prefs_.motion);
        flag("tampilan.ulang", tr("Putar pratinjau berulang"), tr("Kembali ke awal potongan setelah sampai akhir"), prefs_.loop);
        break;
    }
    case 3: {
        const std::pair<const char*, const char*> list[] = {
            {tr("Spasi"), tr("Putar atau jeda pratinjau")}, {"← →", tr("Mundur atau maju satu frame hasil")}, {"Shift + ← →", tr("Mundur atau maju sepuluh frame")}, {"Home, End", tr("Ke awal atau akhir klip")},
            {"I, O", tr("Pasang awal dan akhir potongan")}, {"U", tr("Uji 1 detik dari posisi putar, atau batalkan")}, {"F", tr("Hanya pratinjau")}, {"Ctrl + O", tr("Pilih klip")}, {"Ctrl + Shift + O", tr("Masukkan satu folder")}, {"Ctrl + Enter", tr("Mulai render")}, {"Ctrl + A", tr("Pilih semua klip")}, {"Ctrl + D", tr("Gandakan klip")},
            {tr("Ctrl + klik, Shift + klik"), tr("Pilih beberapa klip")}, {"Del", tr("Hapus dari antrean")}, {"Ctrl + ,", tr("Buka atau tutup Pengaturan")}, {"Tab", tr("Pindah antar tombol")}};
        for (const auto& [key, what] : list) {
            const ImVec2 m = measure(key, 13), q{right, y + 26 * s_}, p{q.x - m.x - 20 * s_, y};
            text({x, y + 4 * s_}, what, 14, kText, nullptr, p.x - x - 12 * s_);
            d->AddRectFilled(p, q, kWell, 7 * s_);
            text({p.x + 10 * s_, p.y + 5 * s_}, key, 13, kText);
            y += 34 * s_;
        }
        break;
    }
    default: {
        if (about_.empty()) about_ = host_.about();
        std::string all;
        float column = 150 * s_;
        for (const auto& [name, value] : about_) column = std::max(column, measure(name, 14).x + 20 * s_);
        for (const auto& [name, value] : about_) {
            text({x, y}, name, 14, kDim);
            text({x + column, y}, value, 14, kText, nullptr, w - column);
            all += name + ": " + value + "\n";
            y += 28 * s_;
        }
        y += 12 * s_;
        float at = right, wide = 0;
        auto button = [&](const char* id, const char* label) { const bool on = pill(id, label, {at, y}, false, true, &wide); at -= wide + 8 * s_; return on; };
        if (button("tentang.salin", tr("Salin keterangan"))) ImGui::SetClipboardText(all.c_str());
        if (button("tentang.catatan", tr("Catatan render"))) {
            const fs::path log = host_.data / "catatan.txt";
            std::error_code e;
            host_.openFile(fs::exists(log, e) ? log : host_.data);
        }
        if (button("tentang.folder", tr("Folder pengaturan"))) host_.openFile(host_.data);
        y += 58 * s_;
        const float top = row(tr("Kembalikan ke bawaan"), tr("Semua pilihan di Pengaturan. Antrean dan preset tetap ada."), 200);
        const bool sure = ImGui::GetTime() < resetAt_;
        if (pill("tentang.reset", sure ? tr("Yakin? Tekan lagi") : tr("Kembalikan"), {right, top - 2 * s_}, sure)) {
            if (sure) { prefs_.reset(); then = Then::Nothing; keep(); }
            resetAt_ = sure ? 0 : ImGui::GetTime() + 5;
        }
        moving_ |= sure;
        y += 8 * s_;
        const char* licences = tr("Dibuat dengan NVIDIA Video Effects dan TensorRT, Dear ImGui (MIT), FFmpeg (LGPL), dan RIFE (MIT). Semua klip diproses di PC ini; tidak ada yang dikirim ke internet.");
        use(normal_, 13);
        d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {x, y}, kDim, licences, nullptr, w);
        y += ImGui::CalcTextSize(licences, nullptr, false, w).y + 8 * s_;
        ImGui::PopFont();
    }
    }
    ImGui::SetCursorScreenPos({x, y});
    ImGui::Dummy({1, 1});
    ImGui::EndChild();
}

void Ui::presets(ImVec2 corner) {
    constexpr float kLine = 38;
    ImGui::SetNextWindowPos(corner, ImGuiCond_Always, {0, 1});
    ImGui::SetNextWindowSize(at(340, 118 + kLine * float(std::min<size_t>(8, prefs_.presets.size() + 1))));
    if (!ImGui::BeginPopup("preset", ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) return;
    const ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    panel(a, b, 18, true);
    text(a + at(16, 13), tr("Preset"), 13, kDim);
    ImGui::SetCursorScreenPos(a + at(8, 36));
    ImGui::BeginChild("daftar preset", {b.x - a.x - 12 * s_, b.y - a.y - 100 * s_}, 0, ImGuiWindowFlags_NoBackground);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const JobSettings now = current();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const int n = int(prefs_.presets.size());
    int drop = -1;
    for (int i = -1; i < n; ++i) {
        const Preset p = i < 0 ? Preset{tr("Bawaan"), {}} : prefs_.presets[size_t(i)];
        const ImVec2 q{origin.x, origin.y + float(i + 1) * kLine * s_}, r{b.x - 12 * s_, q.y + (kLine - 2) * s_};
        ImGui::SetNextItemAllowOverlap();
        if (hit(i < 0 ? "preset.bawaan" : "preset." + p.name, q, r)) { edit([&](JobSettings& k) { k = p.set; }); ImGui::CloseCurrentPopup(); }
        const bool over = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(q, r);
        if (over || p.set == now) d->AddRectFilled(q, r, p.set == now ? kOn : kFill, 9 * s_);
        fontsFor(p.name);
        const std::string what = std::format("{} fps, {}{}", p.set.target, p.set.engine == EngineKind::VfgHigh ? tr("Kualitas") : tr("Cepat"), p.set.slowmo ? std::string(", ") + tr("Slow-mo") : "");
        const float wide = measure(what, 13).x;
        text({q.x + 10 * s_, q.y + 9 * s_}, p.name, 14, kText, nullptr, r.x - q.x - wide - 56 * s_);
        text({r.x - wide - 34 * s_, q.y + 10 * s_}, what, 13, kDim);
        if (i < 0) continue;
        const ImVec2 c{r.x - 16 * s_, (q.y + r.y) / 2};
        if (hit("preset.hapus." + p.name, c - at(12, 12), c + at(12, 12))) drop = i;
        const ImU32 tone = ImGui::IsItemHovered() ? kText : over ? kDim : kFaint;
        d->AddLine(c - at(4, 4), c + at(4, 4), tone, 1.3f * s_);
        d->AddLine(c + at(-4, 4), c + at(4, -4), tone, 1.3f * s_);
    }
    ImGui::SetCursorScreenPos({origin.x, origin.y + float(n + 1) * kLine * s_});
    ImGui::Dummy({1, 1});
    ImGui::EndChild();
    if (drop >= 0) { prefs_.presets.erase(prefs_.presets.begin() + drop); keep(); }

    std::string name = name_;
    std::erase_if(name, [](char c) { return c == '\t' || c == '\n' || c == '\r'; });
    float wide = 0;
    const bool ok = name.find_first_not_of(' ') != name.npos;
    bool save = pill("preset.simpan", tr("Simpan"), {b.x - 14 * s_, b.y - 54 * s_}, true, ok, &wide);
    const ImVec2 f{a.x + 16 * s_, b.y - 52 * s_};
    const float room = b.x - 26 * s_ - wide - f.x;
    ImGui::SetCursorScreenPos(f);
    use(normal_, 14);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {12 * s_, (35 * s_ - ImGui::GetFontSize()) / 2});
    ImGui::SetNextItemWidth(room);
    save |= ImGui::InputTextWithHint("##nama", tr("Simpan pilihan ini sebagai…"), name_, sizeof name_, ImGuiInputTextFlags_EnterReturnsTrue) && ok;
    ImGui::PopStyleVar();
    ImGui::PopFont();
    places_["preset.nama"] = {f.x, f.y, f.x + room, f.y + 35 * s_};
    if (save) {
        std::erase_if(prefs_.presets, [&](const Preset& p) { return p.name == name; });  // nama yang sama diganti
        prefs_.presets.push_back({name, now});
        name_[0] = 0;
        keep();
    }
    ImGui::EndPopup();
}

void Ui::allDone() {
    if (then == Then::Nothing) return;
    counting_ = true;
    thenAt_ = ImGui::GetTime() + kCountdown;
}

void Ui::later() {
    if (counting_ && queue_.running()) { counting_ = false; }  // render dimulai lagi
    if (counting_ && !ImGui::IsPopupOpen("nanti")) ImGui::OpenPopup("nanti");
    ImGui::SetNextWindowPos(ImGui::GetIO().DisplaySize / 2, ImGuiCond_Always, {.5f, .5f});
    const char* what[] = {"", tr("Aplikasi akan ditutup"), tr("PC akan ditidurkan"), tr("PC akan dimatikan")};
    ImGui::SetNextWindowSize(at(widest(440, {{what[int(then)], 18.f}, {trf("Semua klip sudah selesai. Berjalan dalam {} detik.", 30), 14.f}}), 168));
    if (!ImGui::BeginPopupModal("nanti", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) return;
    const ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    panel(a, b, 18, true);
    const double left = thenAt_ - ImGui::GetTime();
    text(a + at(24, 22), what[int(then)], 18, kText, bold_);
    text(a + at(24, 54), trf("Semua klip sudah selesai. Berjalan dalam {} detik.", std::max(0, int(std::ceil(left)))), 14, kDim);
    float w = 0;
    const bool stop = pill("nanti.batal", tr("Batalkan"), {b.x - 24 * s_, b.y - 60 * s_}, true, true, &w) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || !counting_;
    const bool go = pill("nanti.sekarang", tr("Sekarang"), {b.x - 34 * s_ - w, b.y - 60 * s_}, false) || left <= 0;
    moving_ = true;
    if (stop || go) {
        const Then t = std::exchange(then, Then::Nothing);
        counting_ = false;
        ImGui::CloseCurrentPopup();
        if (go && !stop) host_.finish(t);
    }
    ImGui::EndPopup();
}

void Ui::keys() {
    const ImGuiIO& io = ImGui::GetIO();
    const bool open = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup), closed = std::exchange(popped_, open) && !open;
    if (io.WantTextInput || open || closed) return;  // Escape yang menutup daftar tidak ikut menutup Pengaturan
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Comma)) page_ = page_ < 0 ? 0 : -1;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) host_.chooseClips();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_O)) addFolder();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter) && !queue_.running() && !queue_.jobs().empty()) begin();
    if (page_ >= 0) { if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) page_ = -1; return; }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A)) all();
    if (!selected_) return;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_D)) select(queue_.copy(selected_));
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) remove(chosen_);
    if (!io.KeyCtrl && !io.KeyAlt) {
        if (ImGui::IsKeyPressed(ImGuiKey_I, false)) mark(true);
        if (ImGui::IsKeyPressed(ImGuiKey_O, false)) mark(false);
        if (ImGui::IsKeyPressed(ImGuiKey_U, false) && picture_.problem.empty()) tryOut();
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) || (wide_ && ImGui::IsKeyPressed(ImGuiKey_Escape, false))) wide_ = !wide_;
    }
    // Setelah Tab, panah dan Spasi memindah dan menekan tombol. Sebelum itu, keduanya milik pratinjau.
    if (io.NavVisible) return;
    const ImGuiID mine = ImGui::GetID("pratinjau");
    for (const ImGuiKey k : {ImGuiKey_Space, ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_Home, ImGuiKey_End}) ImGui::SetKeyOwner(k, mine);
    const int step = io.KeyShift ? 10 : 1;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, ImGuiInputFlags_None, mine)) toggle();
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, mine)) viewer_.step(-step);
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, mine)) viewer_.step(step);
    const Job* j = queue_.find(selected_);
    if (j && ImGui::IsKeyPressed(ImGuiKey_Home, ImGuiInputFlags_None, mine)) { viewer_.play(false); viewer_.go(j->from); }
    if (j && ImGui::IsKeyPressed(ImGuiKey_End, ImGuiInputFlags_None, mine)) { viewer_.play(false); viewer_.go(j->to > 0 ? j->to - .5 / std::max(1., j->fps) : j->seconds); }
}
