#include "ui_kit.h"

#include "paths.h"

namespace {

bool video(const fs::path& p) {
    std::wstring e = p.extension().wstring();
    for (wchar_t& c : e) c = wchar_t(towlower(c));
    for (const wchar_t* k : {L".mp4", L".mov", L".mkv", L".avi", L".webm", L".m4v", L".ts", L".mts", L".flv", L".wmv"}) if (e == k) return true;
    return false;
}

// "klip 2" sebelum "klip 10".
bool before(const fs::path& x, const fs::path& y) {
    const std::wstring a = x.filename().wstring(), b = y.filename().wstring();
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (iswdigit(a[i]) && iswdigit(b[j])) {
            while (i < a.size() && a[i] == L'0') ++i;
            while (j < b.size() && b[j] == L'0') ++j;
            size_t m = i, n = j;
            while (m < a.size() && iswdigit(a[m])) ++m;
            while (n < b.size() && iswdigit(b[n])) ++n;
            if (m - i != n - j) return m - i < n - j;
            if (const int c = a.compare(i, m - i, b, j, n - j)) return c < 0;
            i = m;
            j = n;
        } else {
            const auto c = towlower(a[i++]), d = towlower(b[j++]);
            if (c != d) return c < d;
        }
    }
    return a.size() - i < b.size() - j;
}

}  // namespace

Ui::Ui(JobQueue& q, Host& h, Viewer& v, Prefs& p) : queue_(q), host_(h), viewer_(v), prefs_(p) {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGuiStyle& st = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    st.Colors[ImGuiCol_NavCursor] = ImGui::ColorConvertU32ToFloat4(kAccent);
    st.Colors[ImGuiCol_PopupBg] = st.Colors[ImGuiCol_Border] = {0, 0, 0, 0};
    st.Colors[ImGuiCol_ModalWindowDimBg] = {0, 0, 0, .45f};
    st.Colors[ImGuiCol_FrameBg] = ImGui::ColorConvertU32ToFloat4(kWell);
    st.Colors[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
    st.Colors[ImGuiCol_ScrollbarGrab] = {1, 1, 1, .18f};
    st.Colors[ImGuiCol_ScrollbarGrabHovered] = st.Colors[ImGuiCol_ScrollbarGrabActive] = {1, 1, 1, .32f};
    if (!q.jobs().empty()) select(q.jobs().front().id);
}

void Ui::ready() {
    if (prefs_.language == spoken_) return;
    spoken_ = prefs_.language;
    setLanguage(spoken_);
    about_.clear();
    ImFontAtlas* all = ImGui::GetIO().Fonts;
    all->ClearFonts();
    loaded_.clear();
    auto load = [&](const char* file) {
        const std::string p = std::string("C:\\Windows\\Fonts\\") + file;
        return fs::exists(p) ? all->AddFontFromFileTTF(p.c_str(), 15) : all->AddFontDefaultVector();
    };
    normal_ = load("segoeui.ttf");
    bold_ = load("seguisb.ttf");
    number_ = load("bahnschrift.ttf");
    // Huruf bahasanya sendiri digabung paling dulu: satu huruf Han digambar berbeda di Jepang, Cina, Taiwan, dan Korea.
    constexpr const char* own[][3] = {{"ja", "YuGothM.ttc", "YuGothB.ttc"}, {"zh_hans", "msyh.ttc", "msyhbd.ttc"}, {"zh_hant", "msjh.ttc", "msjhbd.ttc"}, {"ko", "malgun.ttf", "malgunbd.ttf"}};
    for (const auto& [code, file, bold] : own) if (!strcmp(code, language().code)) {
        merge(bold, {bold_});
        merge(file, {normal_, number_});
    }
    merge("segoeui.ttf", {number_});  // huruf yang tidak ada di Bahnschrift
}

void Ui::merge(const std::string& file, std::initializer_list<ImFont*> into) {
    const std::string p = "C:\\Windows\\Fonts\\" + file;
    if (!loaded_.insert(p).second || !fs::exists(p)) return;
    for (ImFont* f : into) {
        ImFontConfig c;
        c.MergeMode = true;
        c.DstFont = f;
        ImGui::GetIO().Fonts->AddFontFromFileTTF(p.c_str(), 15, &c);
    }
}

// Font Jepang, Korea, Cina, dan emoji besar; dimuat hanya kalau ada nama berkas yang memakainya.
void Ui::fontsFor(const std::string& s) {
    bool cjk = false, hangul = false, emoji = false;
    for (const char* p = s.data(), *end = p + s.size(); p < end;) {
        unsigned c = 0;
        p += std::max(1, ImTextCharFromUtf8(&c, p, end));
        cjk |= c >= 0x2e80 && c < 0xac00;
        hangul |= (c >= 0xac00 && c < 0xd7b0) || (c >= 0x1100 && c < 0x1200);
        emoji |= c >= 0x1f000 || (c >= 0x2600 && c < 0x27c0);
    }
    if (cjk) { merge("YuGothM.ttc", {normal_, bold_}); merge("msyh.ttc", {normal_, bold_}); }
    if (hangul) merge("malgun.ttf", {normal_, bold_});
    if (emoji) merge("seguisym.ttf", {normal_, bold_});
}

// Dear ImGui menghitung ukuran dari tinggi baris, bukan dari tinggi huruf (em).
ImFont* Ui::use(ImFont* f, float px) {
    f = f ? f : normal_;
    ImGui::PushFont(f, px * (f == number_ ? 1.2f : 1.33f));
    return f;
}

ImVec2 Ui::measure(const std::string& t, float px, ImFont* f) {
    use(f, px);
    const ImVec2 m = ImGui::CalcTextSize(t.data(), t.data() + t.size());
    ImGui::PopFont();
    return m;
}

void Ui::text(ImVec2 p, const std::string& t, float px, ImU32 color, ImFont* f, float width) {
    use(f, px);
    std::string shown = t;
    if (width > 0 && ImGui::CalcTextSize(t.c_str()).x > width) {
        while (!shown.empty() && ImGui::CalcTextSize((shown + "…").c_str()).x > width) {
            while (!shown.empty() && (shown.back() & 0xc0) == 0x80) shown.pop_back();  // satu huruf UTF-8 utuh
            if (!shown.empty()) shown.pop_back();
        }
        shown += "…";
        cut_.insert(t);
    }
    ImGui::GetWindowDrawList()->AddText({std::floor(p.x), std::floor(p.y)}, color, shown.c_str());
    ImGui::PopFont();
}

float Ui::widest(float least, std::initializer_list<std::pair<std::string, float>> lines) {
    for (const auto& [t, px] : lines) least = std::max(least, measure(t, px, px > 16 ? bold_ : nullptr).x / s_ + 48);
    return least;
}

// Kaca: isi tembus pandang dengan garis tepi yang lebih terang di atas. frost: ada gambar tajam di belakangnya, jadi diburamkan dulu.
void Ui::panel(ImVec2 a, ImVec2 b, float round, bool frost) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float r = round * s_;
    if (frost) {
        const ImVec2 span = picture1_ - picture0_;
        if (picture_.glass && span.x > 0) d->AddImageRounded(picture_.glass, a, b, (a - picture0_) / span, (b - picture0_) / span, IM_COL32(190, 190, 190, 255), r);
        else d->AddRectFilled(a, b, IM_COL32(52, 56, 62, 255), r);
    }
    d->AddRectFilled(a, b, frost ? IM_COL32(22, 24, 28, 150) : kGlass, r);
    const int from = d->VtxBuffer.Size;
    d->AddRect(a + ImVec2(.5f, .5f), b - ImVec2(.5f, .5f), IM_COL32_WHITE, r, std::max(1.f, std::floor(s_)));
    for (int i = from; i < d->VtxBuffer.Size; ++i) {
        ImDrawVert& v = d->VtxBuffer[i];
        const float down = std::clamp((v.pos.y - a.y) / std::max(1.f, b.y - a.y), 0.f, 1.f);
        v.col = fade(v.col, .30f - .19f * down);
    }
}

bool Ui::hit(const std::string& name, ImVec2 a, ImVec2 b, bool enabled) {
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(name.c_str(), {std::max(1.f, b.x - a.x), std::max(1.f, b.y - a.y)}, ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
    if (enabled && ImGui::IsItemVisible()) places_[name] = {a.x, a.y, b.x, b.y};
    return pressed;
}

bool Ui::pill(const std::string& name, const std::string& label, ImVec2 rightTop, bool main, bool enabled, float* width) {
    const ImVec2 m = measure(label, 15, bold_);
    const float w = m.x + 40 * s_, h = 38 * s_;
    const ImVec2 a{rightTop.x - w, rightTop.y}, b{rightTop.x, rightTop.y + h};
    const bool pressed = hit(name, a, b, enabled);
    const bool over = enabled && ImGui::IsItemHovered();
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float dim = enabled ? 1.f : .4f;
    if (main) d->AddRectFilled(a, b, fade(over ? IM_COL32(255, 222, 128, 255) : kAccent, dim), h / 2);
    else {
        d->AddRectFilled(a, b, fade(over ? kOn : kFill, dim), h / 2);
        d->AddRect(a, b, fade(IM_COL32(255, 255, 255, 46), dim), h / 2);
    }
    text({a.x + 20 * s_, a.y + (h - m.y) / 2 - s_}, label, 15, main ? kInk : fade(kText, dim), bold_);
    if (width) *width = w;
    return pressed;
}

int Ui::choose(const std::string& name, float x, float y, float w, const std::vector<std::pair<const char*, const char*>>& items, int on, bool enabled, bool numbers) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float h = 35 * s_, in = 3 * s_, each = (w - 2 * in) / float(items.size()), dim = enabled ? 1.f : .5f;
    d->AddRectFilled({x, y}, {x + w, y + h}, kWell, 10 * s_);
    if (on >= 0) {
        float& pos = slide_.try_emplace(name, float(on)).first->second;
        const float left = float(on) - pos;
        pos += moves() && std::abs(left) > .01f ? left * std::min(1.f, ImGui::GetIO().DeltaTime * 18) : left;
        moving_ |= pos != float(on);
        const float x0 = x + in + pos * each;
        d->AddRectFilled({x0, y + in}, {x0 + each, y + h - in}, fade(kOn, dim), 8 * s_);
    }
    int pressed = -1;
    for (int i = 0; i < int(items.size()); ++i) {
        const ImVec2 a{x + in + float(i) * each, y + in}, b{a.x + each, y + h - in};
        if (hit(name + "." + items[size_t(i)].first, a, b, enabled) && i != on) pressed = i;
        const bool lit = i == on || (enabled && ImGui::IsItemHovered());
        ImFont* f = numbers ? number_ : normal_;
        float px = 14;  // mengecil sedikit kalau tulisannya panjang
        const float room = each - 8 * s_;
        ImVec2 m = measure(items[size_t(i)].second, px, f);
        while (m.x > room && px > 11) m = measure(items[size_t(i)].second, px -= .5f, f);
        text({(a.x + b.x - std::min(m.x, room)) / 2, (a.y + b.y - m.y) / 2 - (numbers ? 0 : s_)}, items[size_t(i)].second, px, fade(lit ? kText : kDim, dim), f, room);
    }
    return pressed;
}

void Ui::draw(float scale) {
    s_ = scale;
    moving_ = false;
    places_.clear();
    cut_.clear();
    ImGuiStyle& st = ImGui::GetStyle();
    st.FontScaleDpi = scale;
    st.WindowPadding = st.FramePadding = st.ItemSpacing = {0, 0};
    st.WindowBorderSize = st.PopupBorderSize = st.ChildBorderSize = 0;
    st.ScrollbarSize = 8 * scale;
    st.ScrollbarRounding = 4 * scale;
    st.FrameRounding = 10 * scale;

    std::erase_if(chosen_, [&](int id) { return !queue_.find(id); });
    if (!queue_.find(selected_)) select(!chosen_.empty() ? *chosen_.begin() : queue_.jobs().empty() ? 0 : queue_.jobs().front().id);
    picture_ = selected_ ? host_.picture(selected_) : Picture{};
    fontsFor(utf8(host_.data));  // muncul di peringatan kalau tidak bisa disimpan
    for (const Job& j : queue_.jobs()) fontsFor(utf8(j.source.filename()));

    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(screen);
    ImGui::Begin("utama", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (picture_.glass && prefs_.backdrop) {  // latar: gambar klip yang diburamkan, dipotong supaya memenuhi jendela
        const float want = screen.x / screen.y, have = picture_.aspect;
        const float u = have > want ? want / have : 1, v = have > want ? 1 : have / want;
        d->AddImage(picture_.glass, {0, 0}, screen, {.5f - u / 2, .5f - v / 2}, {.5f + u / 2, .5f + v / 2}, IM_COL32(150, 150, 150, 255));
        d->AddRectFilledMultiColor({0, 0}, {screen.x, 110 * s_}, IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 90), 0, 0);
    } else d->AddRectFilledMultiColor({0, 0}, screen, IM_COL32(58, 66, 78, 255), IM_COL32(86, 74, 62, 255), IM_COL32(28, 30, 36, 255), IM_COL32(24, 34, 42, 255));

    const float w = screen.x, h = screen.y, left = kEdge * s_, side = left + kSide * s_, right = w - kEdge * s_, bottom = h - kEdge * s_, gap = kGap * s_, top = kTitle * s_;
    const float set = bottom - 330 * s_, barTop = bottom - 66 * s_;
    titleBar(w);
    if (page_ >= 0) {
        pages({left, top}, {right, barTop - gap});
        bar({left, barTop}, {right, bottom});
    } else {
        const float x = wide_ ? left : side + gap, tools = selected_ ? barTop - gap - (tested() ? 142 : 56) * s_ : barTop;
        preview({x, top}, {right, tools - gap});
        if (selected_) {
            panel({x, tools}, {right, barTop - gap}, 18);
            transport({x, tools}, {right, tools + 56 * s_});
            if (const Trial* t = tested()) strip({x + 18 * s_, tools + 56 * s_}, {right - 18 * s_, barTop - gap - 14 * s_}, *t);
        }
        if (!wide_) {
            list({left, top}, {side, set - gap});
            settings({left, set}, {side, bottom});
        }
        bar({x, barTop}, {right, bottom});
        options({side + gap, bottom});
        presets({side + gap, bottom});
        chores();
        menu();
    }
    question();
    later();
    keys();
    ImGui::End();
}

void Ui::titleBar(float w) {
    text(at(30, 9), "YunPloPrem", 14, kText, bold_);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 gear{w - 3 * 46 * s_ - 22 * s_, 16 * s_};
    if (hit("setelan", gear - at(20, 16), gear + at(20, 16))) page_ = page_ < 0 ? 0 : -1;
    const bool on = ImGui::IsItemHovered() || page_ >= 0;
    if (on) d->AddRectFilled(gear - at(17, 13), gear + at(17, 13), kFill, 7 * s_);
    const ImU32 tone = on ? kText : kDim;
    for (int i = 0; i < 8; ++i) {
        const float a = float(i) * IM_PI / 4;
        const ImVec2 way{std::cos(a), std::sin(a)};
        d->AddLine(gear + way * (4.8f * s_), gear + way * (7 * s_), tone, 2.2f * s_);
    }
    d->AddCircle(gear, 4.4f * s_, tone, 24, 1.5f * s_);
    d->AddCircleFilled(gear, 1.4f * s_, tone);
    const char* names[] = {"jendela.tutup", "jendela.besar", "jendela.kecil"};
    for (int i = 0; i < 3; ++i) {
        const ImVec2 b{w - float(i) * 46 * s_, 32 * s_}, a{b.x - 46 * s_, 0};
        if (hit(names[i], a, b)) (i == 0 ? host_.close : i == 1 ? host_.maximize : host_.minimize)();
        const bool over = ImGui::IsItemHovered();
        if (over) d->AddRectFilled(a, b, i == 0 ? IM_COL32(196, 43, 28, 255) : kFill);
        const ImVec2 c{std::floor((a.x + b.x) / 2) + .5f, std::floor((a.y + b.y) / 2) + .5f};
        const float r = std::floor(5 * s_), line = std::max(1.f, s_);
        const ImU32 color = over ? kText : kDim;
        if (i == 0) { d->AddLine(c - ImVec2(r, r), c + ImVec2(r, r), color, line); d->AddLine(c + ImVec2(-r, r), c + ImVec2(r, -r), color, line); }
        else if (i == 2) d->AddLine(c - ImVec2(r, 0), c + ImVec2(r, 0), color, line);
        else if (!host_.maximized) d->AddRect(c - ImVec2(r, r), c + ImVec2(r, r), color, 1.5f * s_, line);
        else {
            const float o = 2 * s_;
            d->AddRect(c + ImVec2(-r, -r + o), c + ImVec2(r - o, r), color, 1.5f * s_, line);
            d->AddLine(c + ImVec2(-r + o, -r), c + ImVec2(r, -r), color, line);
            d->AddLine(c + ImVec2(r, -r), c + ImVec2(r, r - o), color, line);
        }
    }
}

void Ui::list(ImVec2 a, ImVec2 b) {
    panel(a, b, 18);
    text({a.x + 20 * s_, a.y + 18 * s_}, tr("Antrean"), 15, kText, bold_);
    if (const size_t n = queue_.jobs().size(); n > 1) text({a.x + 26 * s_ + measure(tr("Antrean"), 15, bold_).x, a.y + 19 * s_}, chosen_.size() > 1 ? trf("{} dari {} dipilih", chosen_.size(), n) : std::to_string(n), 14, kDim);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 c{b.x - 32 * s_, a.y + 28 * s_};
    if (hit("tambah", c - at(16, 16), c + at(16, 16))) host_.chooseClips();
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    d->AddCircleFilled(c, 14 * s_, ImGui::IsItemHovered() ? kOn : kFill);
    const float r = 5 * s_;
    d->AddLine(c - ImVec2(r, 0), c + ImVec2(r, 0), kText, 1.5f * s_);
    d->AddLine(c - ImVec2(0, r), c + ImVec2(0, r), kText, 1.5f * s_);
    const ImVec2 o{c.x - 34 * s_, c.y};
    if (hit("tambah.folder", o - at(16, 16), o + at(16, 16))) addFolder();
    if (ImGui::IsItemHovered()) { ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); ImGui::SetTooltip(tr("Masukkan satu folder")); }
    d->AddCircleFilled(o, 14 * s_, ImGui::IsItemHovered() ? kOn : kFill);
    for (const ImVec2 p : {ImVec2(-6, 5), ImVec2(-6, -5), ImVec2(-1.5f, -5), ImVec2(.5f, -2.5f), ImVec2(6, -2.5f), ImVec2(6, 5)}) d->PathLineTo(o + p * s_);
    d->PathStroke(kText, ImDrawFlags_Closed, 1.4f * s_);
    if (!queue_.jobs().empty()) {
        const ImVec2 k{o.x - 34 * s_, c.y};
        if (hit("urus", k - at(16, 16), k + at(16, 16))) { choresAt_ = {k.x - 15 * s_, k.y + 18 * s_}; ImGui::OpenPopup("urus"); }
        if (ImGui::IsItemHovered()) d->AddCircleFilled(k, 14 * s_, kFill);
        for (int i = -1; i <= 1; ++i) d->AddCircleFilled({k.x + float(i) * 5 * s_, k.y}, 1.6f * s_, kText);
    }

    ImGui::SetCursorScreenPos({a.x + 8 * s_, a.y + 52 * s_});
    ImGui::BeginChild("daftar", {b.x - a.x - 12 * s_, b.y - a.y - 62 * s_}, 0, ImGuiWindowFlags_NoBackground);
    d = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const std::vector<Job> jobs = queue_.jobs();  // salinan: tombolnya bisa mengubah antrean
    const float width = kSide * s_ - 16 * s_, row = kRow * s_;
    int dropAt = -1;
    for (int i = 0; i < int(jobs.size()); ++i) {
        const Job& j = jobs[size_t(i)];
        const ImVec2 p{origin.x, origin.y + float(i) * (row + 2 * s_)}, q{p.x + width, p.y + row};
        ImGui::PushID(j.id);
        ImGui::SetNextItemAllowOverlap();
        const bool pressed = hit("klip" + std::to_string(i + 1), p, q);
        const bool held = ImGui::IsItemActive();
        const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(p, q) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);  // juga saat kursor di atas tombol hapus
        const bool on = chosen_.contains(j.id);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || (pressed && !ImGui::IsMouseReleased(ImGuiMouseButton_Left))) {
            const ImGuiIO& io = ImGui::GetIO();
            if (io.KeyCtrl && on && chosen_.size() > 1) { chosen_.erase(j.id); if (selected_ == j.id) selected_ = *chosen_.begin(); }
            else if (io.KeyCtrl) { chosen_.insert(j.id); selected_ = j.id; }
            else if (io.KeyShift) {
                const auto from = std::find_if(jobs.begin(), jobs.end(), [&](const Job& k) { return k.id == selected_; }) - jobs.begin();
                chosen_.clear();
                for (auto k = std::min<ptrdiff_t>(from, i); k <= std::max<ptrdiff_t>(from, i); ++k) chosen_.insert(jobs[size_t(k)].id);
            } else select(j.id);
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { if (on) selected_ = j.id; else select(j.id); menuFor_ = j.id; openMenu_ = true; }
        const bool busy = j.state == JobState::Running || j.state == JobState::Paused;
        if (held && !busy && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6 * s_)) dragging_ = j.id;
        if (dragging_ == j.id) {
            dropAt = std::clamp(int((ImGui::GetIO().MousePos.y - origin.y) / (row + 2 * s_)), 0, int(jobs.size()) - 1);
            if (!held) { queue_.move(j.id, dropAt); dragging_ = 0; dropAt = -1; }
        }
        const float dim = dragging_ == j.id ? .5f : 1.f;
        if (on || over) d->AddRectFilled(p, q, j.id == selected_ ? IM_COL32(255, 255, 255, 38) : on ? IM_COL32(255, 255, 255, 28) : IM_COL32(255, 255, 255, 18), 12 * s_);
        if (on && j.id == selected_ && chosen_.size() > 1) d->AddRect(p, q, IM_COL32(255, 255, 255, 70), 12 * s_);

        const ImVec2 t{p.x + 8 * s_, p.y + 8 * s_}, u = t + at(84, 47);
        const Picture pic = host_.picture(j.id);
        if (pic.thumb) {
            constexpr float want = 84.f / 47;
            const float cu = pic.aspect > want ? want / pic.aspect : 1, cv = pic.aspect > want ? 1 : pic.aspect / want;
            d->AddImageRounded(pic.thumb, t, u, {.5f - cu / 2, .5f - cv / 2}, {.5f + cu / 2, .5f + cv / 2}, fade(kText, dim), 7 * s_);
        } else d->AddRectFilled(t, u, kWell, 7 * s_);

        const bool canRemove = over && !busy;
        const float x = u.x + 12 * s_, room = q.x - x - (canRemove ? 34 : 12) * s_;
        std::string state;
        ImU32 color = kDim;
        double part = -1;
        switch (j.state) {
        case JobState::Waiting:
            if (!pic.problem.empty()) { state = tr("Tidak bisa dibaca"); color = kBad; }
            else state = !j.width ? tr("Membaca klip…") : j.from || j.to ? trf("{}, {} dipotong", ::rate(j.fps), clock(j.length())) : ::rate(j.fps) + ", " + clock(j.length());
            break;
        case JobState::Running:
        case JobState::Paused:
            part = j.total ? double(j.done) / double(j.total) : 0;
            if (j.state == JobState::Paused) state = trf("Dijeda di {}%", int(part * 100));
            else if (!j.done) state = tr("Menyiapkan…");
            else state = trf("{}%, sisa {}", int(part * 100), clock(queue_.secondsOf(j)));
            break;
        case JobState::Done: state = trf("Selesai, {}", size(double(j.bytes))); break;
        case JobState::Failed: state = tr("Gagal"); color = kBad; break;
        case JobState::Cancelled: state = tr("Dibatalkan"); break;
        }
        const float lift = part >= 0 ? 4 * s_ : 0;
        text({x, p.y + 11 * s_ - lift}, utf8(j.source.filename()), 14, fade(kText, dim), bold_, room);
        text({x, p.y + 32 * s_ - lift}, state, 13, fade(color, dim), nullptr, room);
        if (part >= 0) {
            const ImVec2 l{x, p.y + 52 * s_}, m{q.x - 12 * s_, l.y + 3 * s_};
            d->AddRectFilled(l, m, IM_COL32(255, 255, 255, 46), 1.5f * s_);
            if (part > 0) d->AddRectFilled(l, {l.x + (m.x - l.x) * float(part), m.y}, kAccent, 1.5f * s_);
        }
        if (canRemove) {
            const ImVec2 k{q.x - 20 * s_, (p.y + q.y) / 2};
            if (hit("hapus" + std::to_string(i + 1), k - at(13, 13), k + at(13, 13))) remove({j.id});
            const bool near_ = ImGui::IsItemHovered();
            if (near_) d->AddCircleFilled(k, 12 * s_, kFill);
            const float e = 4 * s_;
            d->AddLine(k - ImVec2(e, e), k + ImVec2(e, e), near_ ? kText : kDim, 1.3f * s_);
            d->AddLine(k + ImVec2(-e, e), k + ImVec2(e, -e), near_ ? kText : kDim, 1.3f * s_);
        }
        ImGui::PopID();
    }
    if (dropAt >= 0) {
        const auto from = std::find_if(jobs.begin(), jobs.end(), [&](const Job& j) { return j.id == dragging_; }) - jobs.begin();
        const float y = origin.y + float(dropAt + (dropAt > from)) * (row + 2 * s_) - 1 * s_;
        d->AddRectFilled({origin.x + 8 * s_, y - 1 * s_}, {origin.x + width - 8 * s_, y + 1 * s_}, kAccent, s_);
    }
    if (jobs.empty()) text({origin.x + 12 * s_, origin.y + 2 * s_}, tr("Belum ada klip."), 14, kDim);
    ImGui::EndChild();
}

JobSettings Ui::current() const {
    const Job* j = queue_.find(selected_);
    return j ? j->set : prefs_.fresh;
}

void Ui::select(int id) {
    selected_ = id;
    chosen_ = id ? std::set<int>{id} : std::set<int>{};
}

void Ui::keep() { if (!prefs_.save()) broken_ = tr("Pilihan tidak bisa disimpan. Periksa ruang disk dan izin folder pengaturan."); else broken_.clear(); }

// Mengubah satu pilihan di semua klip yang dipilih; tanpa klip, untuk klip yang ditambahkan nanti.
void Ui::edit(const std::function<void(JobSettings&)>& f) { edit(f, chosen_); }

void Ui::edit(const std::function<void(JobSettings&)>& f, const std::set<int>& ids) {
    if (ids.empty()) { f(prefs_.fresh); keep(); return; }
    for (const int id : ids) if (const Job* j = queue_.find(id)) { JobSettings s = j->set; f(s); queue_.change(id, s); }
}

// Fps hasil: penggeser per 60 fps, dan angka yang bisa diketik untuk nilai lain.
void Ui::rate(float x, float& y, float w, bool enabled, const JobSettings& now, double fps, const std::function<void(int)>& give) {
    constexpr int kLow = 120, kHigh = 960, kStep = 60, kStops = (kHigh - kLow) / kStep;
    const int target = now.target;
    const auto set = [&](int v) { give(std::clamp(v, 24, 960)); };
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float h = 35 * s_, dim = enabled ? 1.f : .5f, box = 66 * s_;
    float free = w;
    if (fps > 0) {
        const std::string times = now.slowmo ? trf("{}x lebih lambat", comma(std::format("{:.3g}", target / 60.))) : trf("{}x dari {} fps", comma(std::format("{:.3g}", target / fps)), comma(std::format("{:.4g}", fps)));
        free -= measure(times, 13).x;
        text({x + free, y}, times, 13, kDim);
        free -= 10 * s_;
    }
    text({x, y}, tr("Fps hasil"), 13, kDim, nullptr, free);
    y += 22 * s_;

    const float x0 = x + 9 * s_, x1 = x + w - box - 23 * s_, mid = y + h / 2, each = (x1 - x0) / kStops;
    hit("fps", {x0 - 9 * s_, y}, {x1 + 9 * s_, y + h}, enabled);
    const bool held = ImGui::IsItemActive(), over = held || (enabled && ImGui::IsItemHovered());
    if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (enabled) for (int i = 0; i <= kStops; ++i) places_["fps." + std::to_string(kLow + i * kStep)] = {x0 + (float(i) - .5f) * each, y, x0 + (float(i) + .5f) * each, y + h};
    if (held) {
        const int want = kLow + kStep * std::clamp(int(std::lround((ImGui::GetIO().MousePos.x - x0) / each)), 0, kStops);
        if (want != target) set(want);
    }
    const float at = x0 + (x1 - x0) * std::clamp(float(target - kLow) / float(kHigh - kLow), 0.f, 1.f), r = (over ? 9 : 8) * s_;
    d->AddRectFilled({x0 - 3 * s_, mid - 3 * s_}, {x1 + 3 * s_, mid + 3 * s_}, fade(IM_COL32(0, 0, 0, 90), dim), 3 * s_);
    d->AddRectFilled({x0 - 3 * s_, mid - 3 * s_}, {at, mid + 3 * s_}, fade(IM_COL32(255, 255, 255, 130), dim), 3 * s_);
    for (const int stop : {240, 480, 720}) d->AddCircleFilled({x0 + float(stop - kLow) / kStep * each, mid + 12 * s_}, 1.5f * s_, fade(kFaint, dim));
    d->AddCircleFilled({at, mid}, r, fade(kText, enabled ? 1.f : .6f), 32);

    const ImVec2 a{x + w - box, y}, b{x + w, y + h};
    if (!typing_) fps_ = target;
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginDisabled(!enabled);
    use(number_, 15);
    const float pad = (box - ImGui::CalcTextSize(std::to_string(fps_).c_str()).x) / 2;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {std::max(6 * s_, pad), (h - ImGui::GetFontSize()) / 2});
    ImGui::SetNextItemWidth(box);
    ImGui::InputInt("##fps", &fps_, 0, 0, ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsItemActivated()) { typing_ = true; typed_ = give; }
    // Klip lain bisa sudah terpilih pada saat ini, jadi angkanya dipasang ke klip yang tadi diubah.
    if (ImGui::IsItemDeactivatedAfterEdit() && typed_) { fps_ = std::clamp(fps_, 24, 960); typed_(fps_); }
    if (ImGui::IsItemDeactivated()) typing_ = false;
    if (enabled) places_["fps.angka"] = {a.x, a.y, b.x, b.y};
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::EndDisabled();
}

void Ui::settings(ImVec2 a, ImVec2 b) {
    panel(a, b, 18);
    const Job* j = queue_.find(selected_);
    const bool free = !j || (j->state != JobState::Running && j->state != JobState::Paused);
    const JobSettings s = current();
    const float x = a.x + 16 * s_, w = b.x - a.x - 32 * s_;
    float y = a.y + 13 * s_;
    {
        const ImVec2 m = measure(tr("Preset"), 13);
        const float px = x + w - m.x;
        if (hit("preset", {px - 6 * s_, y - 4 * s_}, {px + m.x + 6 * s_, y + m.y + 4 * s_}, free)) ImGui::OpenPopup("preset");
        text({px, y}, tr("Preset"), 13, free ? (ImGui::IsItemHovered() ? kText : IM_COL32(255, 255, 255, 215)) : kFaint);
    }
    auto label = [&](const char* t) { text({x, y}, t, 13, kDim, nullptr, w); y += 22 * s_; };
    auto next = [&] { y += 48 * s_; };
    label(tr("Jenis klip"));
    if (const int i = choose("jenis", x, y, w, {{"mentah", tr("Klip mentah")}, {"amv", tr("AMV jadi")}}, s.amv, free); i >= 0) edit([&](JobSettings& k) { k.setAmv(i == 1); });
    next();
    rate(x, y, w, free, s, j ? j->fps : 0, [this, ids = chosen_](int v) { edit([&](JobSettings& k) { k.target = v; }, ids); });
    next();
    label(tr("Mode"));
    if (const int i = choose("mode", x, y, w, {{"kualitas", tr("Kualitas")}, {"cepat", tr("Cepat")}}, s.engine == EngineKind::VfgHigh ? 0 : s.engine == EngineKind::VfgMedium ? 1 : -1, free); i >= 0) edit([&](JobSettings& k) { k.engine = i ? EngineKind::VfgMedium : EngineKind::VfgHigh; });
    next();
    label(tr("Simpan sebagai"));
    if (const int i = choose("simpan", x, y, w, {{"asli", tr("Kecepatan asli")}, {"slowmo", tr("Slow-mo")}}, s.slowmo, free); i >= 0) edit([&](JobSettings& k) { k.slowmo = i == 1; });
    y += 47 * s_;

    auto link = [&](const char* name, const char* t, bool toRight, bool enabled) {
        ImVec2 m = measure(t, 14);
        m.x = std::min(m.x, w * .62f);
        const float lx = toRight ? x + w - m.x : x;
        const bool pressed = hit(name, {lx - 6 * s_, y - 5 * s_}, {lx + m.x + 6 * s_, y + m.y + 5 * s_}, enabled);
        text({lx, y}, t, 14, enabled ? (ImGui::IsItemHovered() ? kText : IM_COL32(255, 255, 255, 215)) : kFaint, nullptr, m.x + 1);
        return pressed;
    };
    if (link("lain", tr("Pilihan lain"), false, free)) { limit_ = s.limitMB; ImGui::OpenPopup("lain"); }
    const auto waiting = std::count_if(queue_.jobs().begin(), queue_.jobs().end(), [&](const Job& k) { return k.state == JobState::Waiting && !chosen_.contains(k.id) && k.set != s; });
    if (link("semua", tr("Terapkan ke semua"), true, waiting > 0)) {
        std::vector<int> ids;
        for (const Job& k : queue_.jobs()) if (k.state == JobState::Waiting) ids.push_back(k.id);
        for (const int id : ids) queue_.change(id, s);
    }
}

void Ui::options(ImVec2 corner) {
    ImGui::SetNextWindowPos({corner.x, corner.y}, ImGuiCond_Always, {0, 1});
    ImGui::SetNextWindowSize(at(392, 500));
    if (!ImGui::BeginPopup("lain", ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) return;
    const ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    panel(a, b, 18, true);
    const JobSettings s = current();
    const float x = a.x + 16 * s_, w = b.x - a.x - 32 * s_;
    float y = a.y + 13 * s_;
    auto label = [&](const char* t) { text({x, y}, t, 13, kDim, nullptr, w); y += 22 * s_; };
    label(tr("Jaga pergantian adegan"));
    if (const int i = choose("cut", x, y, w, {{"mati", tr("Mati")}, {"rendah", tr("Rendah")}, {"sedang", tr("Sedang")}, {"tinggi", tr("Tinggi")}}, int(s.cut)); i >= 0) edit([&](JobSettings& k) { k.cut = CutLevel(i); });
    y += 48 * s_;
    label(tr("Frame kembar"));
    if (const int i = choose("kembar", x, y, w, {{"rata", tr("Ratakan")}, {"haluskan", tr("Haluskan")}, {"biarkan", tr("Biarkan")}}, !s.dedupe ? 2 : !s.even); i >= 0) edit([&](JobSettings& k) { k.dedupe = i < 2; k.even = i == 0; });
    y += 48 * s_;
    label(tr("Haluskan gerakan yang berhenti sampai (frame)"));
    if (const int i = choose("diam", x, y, w, {{"1", "1"}, {"2", "2"}, {"3", "3"}, {"4", "4"}, {"5", "5"}}, s.maxGap - 1, s.dedupe && !s.even, true); i >= 0) edit([&](JobSettings& k) { k.maxGap = i + 1; });
    y += 48 * s_;
    label(tr("Format"));
    if (const int i = choose("codec", x, y, w, {{"h264", "H.264"}, {"hevc", "HEVC"}, {"av1", "AV1"}}, int(s.codec)); i >= 0) edit([&](JobSettings& k) { k.codec = Codec(i); });
    y += 48 * s_;
    label(tr("Suara klip asli"));
    if (const int i = choose("suara", x, y, w, {{"ikut", tr("Ikutkan")}, {"tanpa", tr("Tanpa suara")}}, s.slowmo || !s.audio, !s.slowmo); i >= 0) edit([&](JobSettings& k) { k.audio = i == 0; });
    y += 48 * s_;
    label(tr("Batas ukuran (MB, 0 = tanpa batas)"));
    const ImVec2 f{x, y}, g{x + 110 * s_, y + 35 * s_};
    ImGui::SetCursorScreenPos(f);
    use(number_, 15);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {12 * s_, (35 * s_ - ImGui::GetFontSize()) / 2});
    ImGui::SetNextItemWidth(g.x - f.x);
    ImGui::InputDouble("##batas", &limit_, 0, 0, "%.4g");
    ImGui::PopStyleVar();
    ImGui::PopFont();
    places_["batas"] = {f.x, f.y, g.x, g.y};
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        limit_ = std::isfinite(limit_) && limit_ > 0 ? std::clamp(limit_, 1., 1e6) : 0;
        edit([&](JobSettings& k) { k.limitMB = limit_; });
    }
    y += 48 * s_;
    label(tr("Folder hasil"));
    float wide = 0;
    if (pill("folder", tr("Pilih"), {x + w, y - 2 * s_}, false, true, &wide)) {
        if (const fs::path p = host_.chooseFolder(); !p.empty()) edit([&](JobSettings& k) { k.folder = p; });
    }
    float room = w - wide - 12 * s_;
    if (!s.folder.empty()) {
        float back = 0;
        if (pill("folder.asal", tr("Bawaan"), {x + w - wide - 8 * s_, y - 2 * s_}, false, true, &back)) edit([&](JobSettings& k) { k.folder.clear(); });
        room -= back + 8 * s_;
        fontsFor(utf8(s.folder));
    }
    text({x, y + 8 * s_}, s.folder.empty() ? trf("{}fps, di samping klip", s.target) : utf8(s.folder), 14, kText, nullptr, room);
    ImGui::EndPopup();
}

void Ui::begin() {
    const auto any = [&](JobState s) { return std::any_of(queue_.jobs().begin(), queue_.jobs().end(), [&](const Job& j) { return j.state == s; }); };
    if (!any(JobState::Waiting)) {
        std::vector<int> again;
        for (const Job& j : queue_.jobs()) if (j.state != JobState::Done) again.push_back(j.id);
        for (const int id : again) queue_.retry(id);
    }
    queue_.start();
}

void Ui::bar(ImVec2 a, ImVec2 b) {
    panel(a, b, 18);
    const auto& jobs = queue_.jobs();
    auto count = [&](std::initializer_list<JobState> of) { return int(std::count_if(jobs.begin(), jobs.end(), [&](const Job& j) { return std::find(of.begin(), of.end(), j.state) != of.end(); })); };
    const int waiting = count({JobState::Waiting}), again = count({JobState::Failed, JobState::Cancelled}), done = count({JobState::Done});
    const float top = a.y + 14 * s_;
    float right = b.x - 16 * s_, w = 0;
    std::string head, more;
    ImU32 color = kDim;
    auto progress = [&](double part) {
        const ImVec2 l{a.x + 18 * s_, b.y - 7 * s_}, m{b.x - 18 * s_, b.y - 4 * s_};
        ImDrawList* d = ImGui::GetWindowDrawList();
        d->AddRectFilled(l, m, IM_COL32(255, 255, 255, 30), 1.5f * s_);
        if (part > 0) d->AddRectFilled(l, {l.x + (m.x - l.x) * float(part), m.y}, kAccent, 1.5f * s_);
    };
    if (queue_.running()) {
        const auto now = std::find_if(jobs.begin(), jobs.end(), [](const Job& j) { return j.state == JobState::Running || j.state == JobState::Paused; });
        if (pill("batalkan", tr("Batalkan"), {right, top}, false, true, &w)) queue_.cancel();
        right -= w + 10 * s_;
        const bool held = queue_.paused();
        if (pill(held ? "lanjut" : "jeda", held ? tr("Lanjutkan") : tr("Jeda"), {right, top}, held, true, &w)) { if (held) queue_.resume(); else queue_.pause(); }
        right -= w;
        if (now != jobs.end()) {
            head = jobs.size() > 1 ? trf("Klip {} dari {}", now - jobs.begin() + 1, jobs.size()) : std::string(tr("Merender"));
            const double left = queue_.secondsLeft();
            more = held ? tr("Dijeda. GPU bebas dipakai program lain.") : left > 0 ? trf("Sisa {}", clock(left)) : tr("Menghitung waktu…");
            if (held && !queue_.notice().empty()) { more = trMessage(queue_.notice()); color = kAccent; }
            if (const double f = queue_.framesPerSecond(); f > 0 && !held) more += ", " + trf("{} frame/dtk", std::lround(f));
            if (const GpuUse g = queue_.gpu(); g.totalMiB && !held) {
                more += std::format(", GPU {}%, {}°C", g.load, g.celsius);
                if (right - a.x > 520 * s_) more += ", " + trf("VRAM {} dari {} GB", comma(std::format("{:.1f}", g.usedMiB / 1024.)), std::lround(g.totalMiB / 1024.));
            }
            if (then == Then::Close) head = trf("{}, lalu aplikasi ditutup", head);
            if (then == Then::Sleep) head = trf("{}, lalu PC tidur", head);
            if (then == Then::ShutDown) head = trf("{}, lalu PC dimatikan", head);
            progress(queue_.progress());
        }
    } else {
        if (pill("mulai", !waiting && again ? tr("Ulangi render") : tr("Mulai render"), {right, top}, true, waiting + again > 0, &w)) { begin(); return; }
        right -= w;
        const int busy = queue_.testing();
        const Job* j = queue_.find(busy ? busy : selected_);
        bool over = false;
        if (busy) {
            if (pill("uji.batal", tr("Batalkan uji"), {right - 10 * s_, top}, false, true, &w)) { queue_.stopTrial(); return; }
            right -= w + 10 * s_;
        } else if (j && j->state != JobState::Done && page_ < 0) {
            const bool ok = j->width && picture_.problem.empty();
            if (pill("uji", tr("Uji 1 detik"), {right - 10 * s_, top}, false, ok, &w)) { tryOut(); return; }
            over = ok && ImGui::IsItemHovered();
            right -= w + 10 * s_;
        }
        if (waiting) {
            head = trf("{} klip menunggu", waiting);
            const double left = queue_.secondsLeft();
            double bytes = 0;
            for (const Job& k : jobs) if (k.state == JobState::Waiting) bytes += double(std::max<int64_t>(0, queue_.bytesOf(k)));
            if (left > 0) more = bytes > 0 ? trf("Sekitar {} dan {}", clock(left), size(bytes)) : trf("Sekitar {}", clock(left));
        } else if (done) head = again ? trf("{} selesai, {} belum", done, again) : trf("{} klip selesai", done);
        else head = again ? trf("{} klip belum selesai", again) : "";
        if (busy) {
            const Trial& t = *queue_.trial(busy);
            const double left = queue_.secondsToTry(*j);
            head = jobs.size() > 1 ? trf("Menguji 1 detik {}", utf8(j->source.filename())) : tr("Menguji 1 detik");
            more = t.done ? trf("Sisa {}", clock(left)) : trf("Menyiapkan, sekitar {}", clock(left));
            progress(t.total ? double(t.done) / double(t.total) : 0);
        } else if (over) more = trf("Membuat satu detik dari posisi putar untuk dilihat dulu, sekitar {}.", clock(queue_.secondsToTry(*j)));
        else if (const std::string p = queue_.roomProblem(); !p.empty()) { more = trMessage(p); color = kAccent; }
        else if (!queue_.notice().empty()) { more = trMessage(queue_.notice()); color = kAccent; }
        else if (!broken_.empty()) { more = broken_; color = kAccent; }
    }
    const float x = a.x + 20 * s_, room = right - x - 16 * s_;
    if (more.empty()) text({x, a.y + 23 * s_}, head, 15, kText, bold_, room);
    else {
        text({x, a.y + 12 * s_}, head, 15, kText, bold_, room);
        text({x, a.y + 33 * s_}, more, 13, color, nullptr, room);
    }
}

// Daftar pilihan kecil di dekat tombolnya. Baris yang tidak berlaku tidak ditampilkan.
void Ui::rows(const char* popup, ImVec2 where, float wide, const std::vector<Row>& all) {
    const auto n = std::count_if(all.begin(), all.end(), [](const Row& r) { return r.shown; });
    if (!ImGui::IsPopupOpen(popup)) return;
    for (const Row& r : all) if (r.shown) wide = std::max(wide, (measure(r.label, 14).x + (r.key ? measure(r.key, 13).x + 20 * s_ : 0)) / s_ + 36);
    if (where.x >= 0) {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos({std::max(8 * s_, std::min(where.x, screen.x - (wide + 8) * s_)), std::max(8 * s_, std::min(where.y, screen.y - (24 + 34 * float(n)) * s_))});
    }
    ImGui::SetNextWindowSize({wide * s_, (16 + 34 * float(n)) * s_});
    if (!ImGui::BeginPopup(popup, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) return;
    const ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(a, b, IM_COL32(50, 53, 59, 246), 12 * s_);
    ImGui::GetWindowDrawList()->AddRect(a, b, IM_COL32(255, 255, 255, 40), 12 * s_);
    float y = a.y + 8 * s_;
    const std::function<void()>* run = nullptr;
    for (const Row& r : all) {
        if (!r.shown) continue;
        const ImVec2 p{a.x + 6 * s_, y}, q{b.x - 6 * s_, y + 34 * s_};
        if (hit(r.name, p, q)) run = &r.run;
        if (ImGui::IsItemHovered()) ImGui::GetWindowDrawList()->AddRectFilled(p, q, kFill, 8 * s_);
        text({p.x + 12 * s_, p.y + 8 * s_}, r.label, 14, kText);
        if (r.key) text({q.x - 10 * s_ - measure(r.key, 13).x, p.y + 9 * s_}, r.key, 13, kFaint);
        y += 34 * s_;
    }
    if (run) { ImGui::CloseCurrentPopup(); (*run)(); }
    ImGui::EndPopup();
}

void Ui::menu() {
    if (std::exchange(openMenu_, false)) ImGui::OpenPopup("menu");
    const Job* j = queue_.find(menuFor_);
    if (!j) return;
    const bool busy = j->state == JobState::Running || j->state == JobState::Paused, done = j->state == JobState::Done, many = chosen_.size() > 1;
    const int id = j->id;
    const fs::path out = j->out, source = j->source;
    const auto first = std::find_if(queue_.jobs().begin(), queue_.jobs().end(), [](const Job& k) { return k.state == JobState::Waiting; });
    rows("menu", {-1, -1}, 224, {
        {"menu.buka", tr("Putar hasil"), nullptr, done, [&] { host_.openFile(out); }},
        {"menu.folder", done ? tr("Buka folder hasil") : tr("Buka folder klip"), nullptr, true, [&] { host_.showInFolder(done ? out : source); }},
        {"menu.dulu", tr("Render berikutnya"), nullptr, j->state == JobState::Waiting && first->id != id, [&] { queue_.hurry(id); }},
        {"menu.ulangi", tr("Render ulang"), nullptr, !busy && j->state != JobState::Waiting, [&] { queue_.retry(id); }},
        {"menu.utuh", tr("Pakai seluruh klip"), nullptr, !busy && (j->from || j->to), [&] { queue_.trim(id, 0, 0); }},
        {"menu.gandakan", tr("Gandakan"), "Ctrl+D", true, [&] { select(queue_.copy(id)); }},
        {"menu.hapus", many ? tr("Hapus yang dipilih") : tr("Hapus dari antrean"), "Del", !busy || many, [&] { remove(chosen_); }},
    });
}

void Ui::chores() {
    const auto any = [&](JobState s) { return std::any_of(queue_.jobs().begin(), queue_.jobs().end(), [&](const Job& j) { return j.state == s; }); };
    rows("urus", choresAt_, 236, {
        {"urus.semua", tr("Pilih semua"), "Ctrl+A", true, [&] { all(); }},
        {"urus.urut", tr("Urutkan menurut nama"), nullptr, queue_.jobs().size() > 1, [&] { queue_.sort(); }},
        {"urus.ulangi", tr("Ulangi yang belum berhasil"), nullptr, any(JobState::Failed) || any(JobState::Cancelled), [&] {
            std::vector<int> ids;
            for (const Job& j : queue_.jobs()) if (j.state == JobState::Failed || j.state == JobState::Cancelled) ids.push_back(j.id);
            for (const int id : ids) queue_.retry(id);
        }},
        {"urus.selesai", tr("Hapus yang selesai"), nullptr, any(JobState::Done), [&] { queue_.clearDone(); }},
    });
}

void Ui::all() { for (const Job& j : queue_.jobs()) chosen_.insert(j.id); }

void Ui::askClose() { asking_ = true; }

void Ui::question() {
    if (std::exchange(asking_, false)) ImGui::OpenPopup("tutup");
    ImGui::SetNextWindowPos(ImGui::GetIO().DisplaySize / 2, ImGuiCond_Always, {.5f, .5f});
    ImGui::SetNextWindowSize(at(widest(440, {{tr("Render masih berjalan"), 18.f}, {tr("Kalau ditutup, klip ini diulang dari awal nanti."), 14.f}}), 168));
    if (!ImGui::BeginPopupModal("tutup", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) return;
    const ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    panel(a, b, 18, true);
    text(a + at(24, 22), tr("Render masih berjalan"), 18, kText, bold_);
    text(a + at(24, 54), tr("Kalau ditutup, klip ini diulang dari awal nanti."), 14, kDim);
    float w = 0;
    if (pill("tanya.tetap", tr("Tetap render"), {b.x - 24 * s_, b.y - 60 * s_}, true, true, &w) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    if (pill("tanya.tutup", tr("Tutup"), {b.x - 34 * s_ - w, b.y - 60 * s_}, false)) { host_.quit(); ImGui::CloseCurrentPopup(); }
    ImGui::EndPopup();
}

// Berkasnya tidak disentuh. Klip yang sedang dirender tetap di antrean.
void Ui::remove(std::set<int> ids) {
    const auto& v = queue_.jobs();
    int next = 0;
    bool past = false;
    for (const Job& j : v) {  // sesudahnya yang dipilih: klip di bawahnya, atau yang terakhir tersisa
        if (ids.contains(j.id)) { past |= j.id == selected_; continue; }
        next = j.id;
        if (past) break;
    }
    const bool lost = ids.contains(selected_);
    for (const int id : ids) queue_.remove(id);
    if (lost && !queue_.find(selected_)) select(next);
}

void Ui::addFolder() { if (const fs::path p = host_.chooseSource(); !p.empty()) add({p}); }

void Ui::add(const std::vector<fs::path>& paths) {
    int first = 0;
    std::set<int> fresh;
    for (const fs::path& given : paths) {
        std::vector<fs::path> files;
        std::error_code e;
        const fs::path p = fs::absolute(given);  // mesin render berjalan di folder lain
        const bool many = fs::is_directory(longPath(p), e);
        if (many) {
            for (const auto& f : fs::directory_iterator(longPath(p), fs::directory_options::skip_permission_denied, e)) if (f.is_regular_file(e) && video(f.path())) files.push_back(p / f.path().filename());
            std::sort(files.begin(), files.end(), before);
        } else files.push_back(p);
        const size_t found = files.size();
        if (many) std::erase_if(files, [&](const fs::path& f) {  // folder yang sama dimasukkan lagi: hanya video barunya
            return std::any_of(queue_.jobs().begin(), queue_.jobs().end(), [&](const Job& j) { return j.source == f; });
        });
        for (const fs::path& f : files) { const int id = queue_.add(f, prefs_.fresh); if (!first) first = id; fresh.insert(id); }
        if (!many) continue;
        const auto u = p.filename().u8string();
        const std::string name(u.begin(), u.end());
        queue_.say(!found ? trf("Tidak ada video di folder {}.", name) : files.empty() ? trf("Semua video di folder {} sudah ada di antrean.", name)
                   : trf("{} video dari folder {} masuk antrean.", files.size(), name));
    }
    if (!first) return;
    select(first);
    if (fresh.size() > 1) chosen_ = fresh;  // pengaturan berikutnya berlaku untuk semuanya
    page_ = -1;
    if (prefs_.autoStart && !queue_.running()) queue_.start();
}
