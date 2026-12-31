#include "ui.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace fs = std::filesystem;

namespace {

constexpr ImU32 kText = IM_COL32(255, 255, 255, 255), kDim = IM_COL32(255, 255, 255, 172), kFaint = IM_COL32(255, 255, 255, 80);
constexpr ImU32 kAccent = IM_COL32(255, 210, 87, 255), kInk = IM_COL32(36, 28, 5, 255), kBad = IM_COL32(255, 158, 138, 255);
constexpr ImU32 kGlass = IM_COL32(22, 24, 28, 122), kWell = IM_COL32(0, 0, 0, 70), kFill = IM_COL32(255, 255, 255, 36), kOn = IM_COL32(255, 255, 255, 56);
constexpr float kEdge = 16, kGap = 12, kTitle = 40, kSide = 316, kRow = 63;

std::string utf8(const fs::path& p) { const auto u = p.u8string(); return {u.begin(), u.end()}; }

std::string comma(std::string s) { std::replace(s.begin(), s.end(), '.', ','); return s; }

std::string clock(double seconds) {
    const int64_t s = std::max<int64_t>(1, std::llround(seconds));
    if (s < 60) return std::format("{} dtk", s);
    if (s < 600 && s % 60) return std::format("{} mnt {} dtk", s / 60, s % 60);
    if (s < 3600) return std::format("{} mnt", (s + 30) / 60);
    return (s + 30) / 60 % 60 ? std::format("{} jam {} mnt", (s + 30) / 3600, (s + 30) / 60 % 60) : std::format("{} jam", (s + 30) / 3600);
}

std::string size(double bytes) {
    if (bytes < 1e6) return std::format("{:.0f} KB", bytes / 1e3);
    if (bytes < 1e9) return std::format("{:.0f} MB", bytes / 1e6);
    return comma(std::format("{:.1f} GB", bytes / 1e9));
}

std::string rate(double fps) { return comma(std::format("{:.4g} fps", fps)); }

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

ImU32 fade(ImU32 c, float a) { return (c & 0x00ffffff) | (ImU32(float(c >> 24) * a) << 24); }

}  // namespace

Ui::Ui(JobQueue& q, Host& h) : queue_(q), host_(h) {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    auto load = [&](const char* file) {
        const std::string p = std::string("C:\\Windows\\Fonts\\") + file;
        return fs::exists(p) ? io.Fonts->AddFontFromFileTTF(p.c_str(), 15) : io.Fonts->AddFontDefaultVector();
    };
    normal_ = load("segoeui.ttf");
    bold_ = load("seguisb.ttf");
    number_ = load("bahnschrift.ttf");
    ImGuiStyle& st = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    st.Colors[ImGuiCol_NavCursor] = ImGui::ColorConvertU32ToFloat4(kAccent);
    st.Colors[ImGuiCol_PopupBg] = st.Colors[ImGuiCol_Border] = {0, 0, 0, 0};
    st.Colors[ImGuiCol_ModalWindowDimBg] = {0, 0, 0, .45f};
    st.Colors[ImGuiCol_FrameBg] = ImGui::ColorConvertU32ToFloat4(kWell);
    st.Colors[ImGuiCol_ScrollbarBg] = {0, 0, 0, 0};
    st.Colors[ImGuiCol_ScrollbarGrab] = {1, 1, 1, .18f};
    st.Colors[ImGuiCol_ScrollbarGrabHovered] = st.Colors[ImGuiCol_ScrollbarGrabActive] = {1, 1, 1, .32f};
    if (!q.jobs().empty()) selected_ = q.jobs().front().id;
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
    auto add = [&](const char* file) {
        const std::string p = std::string("C:\\Windows\\Fonts\\") + file;
        if (!loaded_.insert(p).second || !fs::exists(p)) return;
        for (ImFont* f : {normal_, bold_}) {
            ImFontConfig c;
            c.MergeMode = true;
            c.DstFont = f;
            ImGui::GetIO().Fonts->AddFontFromFileTTF(p.c_str(), 15, &c);
        }
    };
    if (cjk) { add("YuGothM.ttc"); add("msyh.ttc"); }
    if (hangul) add("malgun.ttf");
    if (emoji) add("seguisym.ttf");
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
    }
    ImGui::GetWindowDrawList()->AddText({std::floor(p.x), std::floor(p.y)}, color, shown.c_str());
    ImGui::PopFont();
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
        pos += host_.motion && std::abs(left) > .01f ? left * std::min(1.f, ImGui::GetIO().DeltaTime * 18) : left;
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
        const ImVec2 m = measure(items[size_t(i)].second, 14, f);
        text({(a.x + b.x - m.x) / 2, (a.y + b.y - m.y) / 2 - (numbers ? 0 : s_)}, items[size_t(i)].second, 14, fade(lit ? kText : kDim, dim), f);
    }
    return pressed;
}

void Ui::draw(float scale) {
    s_ = scale;
    moving_ = false;
    places_.clear();
    ImGuiStyle& st = ImGui::GetStyle();
    st.FontScaleDpi = scale;
    st.WindowPadding = st.FramePadding = st.ItemSpacing = {0, 0};
    st.WindowBorderSize = st.PopupBorderSize = st.ChildBorderSize = 0;
    st.ScrollbarSize = 8 * scale;
    st.ScrollbarRounding = 4 * scale;
    st.FrameRounding = 10 * scale;

    if (!queue_.find(selected_)) selected_ = queue_.jobs().empty() ? 0 : queue_.jobs().front().id;
    picture_ = selected_ ? host_.picture(selected_) : Picture{};
    for (const Job& j : queue_.jobs()) fontsFor(utf8(j.source.filename()));

    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(screen);
    ImGui::Begin("utama", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (picture_.glass) {  // latar: gambar klip yang diburamkan, dipotong supaya memenuhi jendela
        const float want = screen.x / screen.y, have = picture_.aspect;
        const float u = have > want ? want / have : 1, v = have > want ? 1 : have / want;
        d->AddImage(picture_.glass, {0, 0}, screen, {.5f - u / 2, .5f - v / 2}, {.5f + u / 2, .5f + v / 2}, IM_COL32(150, 150, 150, 255));
        d->AddRectFilledMultiColor({0, 0}, {screen.x, 110 * s_}, IM_COL32(0, 0, 0, 90), IM_COL32(0, 0, 0, 90), 0, 0);
    } else d->AddRectFilledMultiColor({0, 0}, screen, IM_COL32(58, 66, 78, 255), IM_COL32(86, 74, 62, 255), IM_COL32(28, 30, 36, 255), IM_COL32(24, 34, 42, 255));

    const float w = screen.x, h = screen.y, left = kEdge * s_, side = left + kSide * s_, right = w - kEdge * s_, bottom = h - kEdge * s_, gap = kGap * s_, top = kTitle * s_;
    const float set = bottom - 330 * s_, barTop = bottom - 66 * s_;
    titleBar(w);
    preview({side + gap, top}, {right, barTop - gap});
    list({left, top}, {side, set - gap});
    settings({left, set}, {side, bottom});
    bar({side + gap, barTop}, {right, bottom});
    options({side + gap, bottom});
    menu();
    question();
    if (!ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) remove(selected_);
    ImGui::End();
}

void Ui::titleBar(float w) {
    text(at(30, 9), "YunPloPrem", 14, kText, bold_);
    ImDrawList* d = ImGui::GetWindowDrawList();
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
    text({a.x + 20 * s_, a.y + 18 * s_}, "Antrean", 15, kText, bold_);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 c{b.x - 32 * s_, a.y + 28 * s_};
    if (hit("tambah", c - at(16, 16), c + at(16, 16))) host_.chooseClips();
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    d->AddCircleFilled(c, 14 * s_, ImGui::IsItemHovered() ? kOn : kFill);
    const float r = 5 * s_;
    d->AddLine(c - ImVec2(r, 0), c + ImVec2(r, 0), kText, 1.5f * s_);
    d->AddLine(c - ImVec2(0, r), c + ImVec2(0, r), kText, 1.5f * s_);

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
        const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(p, q);  // juga saat kursor di atas tombol hapus
        if (pressed || ImGui::IsItemClicked(ImGuiMouseButton_Left)) selected_ = j.id;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { selected_ = menuFor_ = j.id; openMenu_ = true; }
        const bool busy = j.state == JobState::Running || j.state == JobState::Paused;
        if (held && !busy && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6 * s_)) dragging_ = j.id;
        if (dragging_ == j.id) {
            dropAt = std::clamp(int((ImGui::GetIO().MousePos.y - origin.y) / (row + 2 * s_)), 0, int(jobs.size()) - 1);
            if (!held) { queue_.move(j.id, dropAt); dragging_ = 0; dropAt = -1; }
        }
        const float dim = dragging_ == j.id ? .5f : 1.f;
        if (j.id == selected_ || over) d->AddRectFilled(p, q, j.id == selected_ ? IM_COL32(255, 255, 255, 38) : IM_COL32(255, 255, 255, 18), 12 * s_);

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
            if (!pic.problem.empty()) { state = "Tidak bisa dibaca"; color = kBad; }
            else state = j.width ? ::rate(j.fps) + ", " + clock(j.seconds) : "Membaca klip…";
            break;
        case JobState::Running:
        case JobState::Paused:
            part = j.total ? double(j.done) / double(j.total) : 0;
            if (j.state == JobState::Paused) state = std::format("Dijeda di {:.0f}%", std::floor(part * 100));
            else if (!j.done) state = "Menyiapkan…";
            else state = std::format("{:.0f}%, sisa {}", std::floor(part * 100), clock(queue_.secondsOf(j)));
            break;
        case JobState::Done: state = "Selesai, " + size(double(j.bytes)); break;
        case JobState::Failed: state = "Gagal"; color = kBad; break;
        case JobState::Cancelled: state = "Dibatalkan"; break;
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
            if (hit("hapus" + std::to_string(i + 1), k - at(13, 13), k + at(13, 13))) remove(j.id);
            const bool on = ImGui::IsItemHovered();
            if (on) d->AddCircleFilled(k, 12 * s_, kFill);
            const float e = 4 * s_;
            d->AddLine(k - ImVec2(e, e), k + ImVec2(e, e), on ? kText : kDim, 1.3f * s_);
            d->AddLine(k + ImVec2(-e, e), k + ImVec2(e, -e), on ? kText : kDim, 1.3f * s_);
        }
        ImGui::PopID();
    }
    if (dropAt >= 0) {
        const auto from = std::find_if(jobs.begin(), jobs.end(), [&](const Job& j) { return j.id == dragging_; }) - jobs.begin();
        const float y = origin.y + float(dropAt + (dropAt > from)) * (row + 2 * s_) - 1 * s_;
        d->AddRectFilled({origin.x + 8 * s_, y - 1 * s_}, {origin.x + width - 8 * s_, y + 1 * s_}, kAccent, s_);
    }
    if (jobs.empty()) text({origin.x + 12 * s_, origin.y + 2 * s_}, "Belum ada klip.", 14, kDim);
    ImGui::EndChild();
}

JobSettings Ui::current() const {
    const Job* j = queue_.find(selected_);
    return j ? j->set : fresh_;
}

void Ui::apply(const JobSettings& s, int id) {
    if (id) queue_.change(id, s); else fresh_ = s;
}

// Fps hasil: penggeser per 60 fps, dan angka yang bisa diketik untuk nilai lain.
void Ui::rate(float x, float& y, float w, bool enabled) {
    constexpr int kLow = 120, kHigh = 960, kStep = 60, kStops = (kHigh - kLow) / kStep;
    const int target = current().target;
    auto set = [&](int id, int value) {
        const Job* j = queue_.find(id);
        if (id && !j) return;
        JobSettings s = j ? j->set : fresh_;
        s.target = std::clamp(value, 24, 960);
        apply(s, id);
    };
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float h = 35 * s_, dim = enabled ? 1.f : .5f, box = 66 * s_;
    text({x, y}, "Fps hasil", 13, kDim);
    y += 22 * s_;

    const float x0 = x + 9 * s_, x1 = x + w - box - 23 * s_, mid = y + h / 2, each = (x1 - x0) / kStops;
    hit("fps", {x0 - 9 * s_, y}, {x1 + 9 * s_, y + h}, enabled);
    const bool held = ImGui::IsItemActive(), over = held || (enabled && ImGui::IsItemHovered());
    if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (enabled) for (int i = 0; i <= kStops; ++i) places_["fps." + std::to_string(kLow + i * kStep)] = {x0 + (float(i) - .5f) * each, y, x0 + (float(i) + .5f) * each, y + h};
    if (held) {
        const int want = kLow + kStep * std::clamp(int(std::lround((ImGui::GetIO().MousePos.x - x0) / each)), 0, kStops);
        if (want != target) set(selected_, want);
    }
    const float at = x0 + (x1 - x0) * std::clamp(float(target - kLow) / float(kHigh - kLow), 0.f, 1.f), r = (over ? 9 : 8) * s_;
    d->AddRectFilled({x0 - 3 * s_, mid - 3 * s_}, {x1 + 3 * s_, mid + 3 * s_}, fade(IM_COL32(0, 0, 0, 90), dim), 3 * s_);
    d->AddRectFilled({x0 - 3 * s_, mid - 3 * s_}, {at, mid + 3 * s_}, fade(IM_COL32(255, 255, 255, 130), dim), 3 * s_);
    for (const int stop : {240, 480, 720}) d->AddCircleFilled({x0 + float(stop - kLow) / kStep * each, mid + 12 * s_}, 1.5f * s_, fade(kFaint, dim));
    d->AddCircleFilled({at, mid}, r, fade(kText, enabled ? 1.f : .6f), 32);

    const ImVec2 a{x + w - box, y}, b{x + w, y + h};
    if (!ImGui::IsAnyItemActive() || fpsFor_ != selected_) fps_ = target;
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginDisabled(!enabled);
    use(number_, 15);
    const float pad = (box - ImGui::CalcTextSize(std::to_string(fps_).c_str()).x) / 2;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {std::max(6 * s_, pad), (h - ImGui::GetFontSize()) / 2});
    ImGui::SetNextItemWidth(box);
    ImGui::InputInt("##fps", &fps_, 0, 0, ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsItemActivated()) fpsFor_ = selected_;
    // Klip lain bisa sudah terpilih pada saat ini, jadi angkanya dipasang ke klip yang tadi diubah.
    if (ImGui::IsItemDeactivatedAfterEdit()) { set(fpsFor_, fps_); fps_ = current().target; }
    if (enabled) places_["fps.angka"] = {a.x, a.y, b.x, b.y};
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::EndDisabled();
}

void Ui::settings(ImVec2 a, ImVec2 b) {
    panel(a, b, 18);
    const Job* j = queue_.find(selected_);
    const bool free = !j || (j->state != JobState::Running && j->state != JobState::Paused);
    JobSettings s = current();
    const float x = a.x + 16 * s_, w = b.x - a.x - 32 * s_;
    float y = a.y + 13 * s_;
    auto label = [&](const char* t) { text({x, y}, t, 13, kDim); y += 22 * s_; };
    auto next = [&] { y += 48 * s_; };
    label("Jenis klip");
    if (const int i = choose("jenis", x, y, w, {{"mentah", "Klip mentah"}, {"amv", "AMV jadi"}}, s.amv, free); i >= 0) { s.setAmv(i == 1); apply(s, selected_); }
    next();
    rate(x, y, w, free);
    next();
    label("Mode");
    if (const int i = choose("mode", x, y, w, {{"kualitas", "Kualitas"}, {"cepat", "Cepat"}}, s.engine == EngineKind::VfgHigh ? 0 : s.engine == EngineKind::VfgMedium ? 1 : -1, free); i >= 0) { s.engine = i ? EngineKind::VfgMedium : EngineKind::VfgHigh; apply(s, selected_); }
    next();
    label("Simpan sebagai");
    if (const int i = choose("simpan", x, y, w, {{"asli", "Kecepatan asli"}, {"slowmo", "Slow-mo"}}, s.slowmo, free); i >= 0) { s.slowmo = i == 1; apply(s, selected_); }
    y += 47 * s_;

    auto link = [&](const char* name, const char* t, bool toRight, bool enabled) {
        const ImVec2 m = measure(t, 14);
        const float lx = toRight ? x + w - m.x : x;
        const bool pressed = hit(name, {lx - 6 * s_, y - 5 * s_}, {lx + m.x + 6 * s_, y + m.y + 5 * s_}, enabled);
        text({lx, y}, t, 14, enabled ? (ImGui::IsItemHovered() ? kText : IM_COL32(255, 255, 255, 215)) : kFaint);
        return pressed;
    };
    if (link("lain", "Pilihan lain", false, free)) { limit_ = s.limitMB; ImGui::OpenPopup("lain"); }
    const auto waiting = std::count_if(queue_.jobs().begin(), queue_.jobs().end(), [&](const Job& k) { return k.state == JobState::Waiting && k.id != selected_ && k.set != s; });
    if (link("semua", "Terapkan ke semua", true, waiting > 0)) {
        std::vector<int> ids;
        for (const Job& k : queue_.jobs()) if (k.state == JobState::Waiting) ids.push_back(k.id);
        for (const int id : ids) queue_.change(id, s);
    }
}

void Ui::options(ImVec2 corner) {
    ImGui::SetNextWindowPos({corner.x, corner.y}, ImGuiCond_Always, {0, 1});
    ImGui::SetNextWindowSize(at(392, 430));
    if (!ImGui::BeginPopup("lain", ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) return;
    const ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    panel(a, b, 18, true);
    JobSettings s = current();
    const float x = a.x + 16 * s_, w = b.x - a.x - 32 * s_;
    float y = a.y + 13 * s_;
    auto label = [&](const char* t) { text({x, y}, t, 13, kDim); y += 22 * s_; };
    label("Jaga pergantian adegan");
    if (const int i = choose("cut", x, y, w, {{"mati", "Mati"}, {"rendah", "Rendah"}, {"sedang", "Sedang"}, {"tinggi", "Tinggi"}}, int(s.cut)); i >= 0) { s.cut = CutLevel(i); apply(s, selected_); }
    y += 48 * s_;
    label("Frame kembar");
    if (const int i = choose("kembar", x, y, w, {{"haluskan", "Haluskan"}, {"biarkan", "Biarkan"}}, !s.dedupe); i >= 0) { s.dedupe = i == 0; apply(s, selected_); }
    y += 48 * s_;
    label("Haluskan gerakan yang berhenti sampai (frame)");
    if (const int i = choose("diam", x, y, w, {{"1", "1"}, {"2", "2"}, {"3", "3"}, {"4", "4"}, {"5", "5"}}, s.maxGap - 1, s.dedupe, true); i >= 0) { s.maxGap = i + 1; apply(s, selected_); }
    y += 48 * s_;
    label("Format");
    if (const int i = choose("codec", x, y, w, {{"h264", "H.264"}, {"hevc", "HEVC"}, {"av1", "AV1"}}, int(s.codec)); i >= 0) { s.codec = Codec(i); apply(s, selected_); }
    y += 48 * s_;
    label("Batas ukuran (MB, 0 = tanpa batas)");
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
        s.limitMB = limit_;
        apply(s, selected_);
    }
    y += 48 * s_;
    label("Folder hasil");
    float wide = 0;
    if (pill("folder", "Pilih", {x + w, y - 2 * s_}, false, true, &wide)) {
        if (const fs::path p = host_.chooseFolder(); !p.empty()) { s.folder = p; apply(s, selected_); }
    }
    float room = w - wide - 12 * s_;
    if (!s.folder.empty()) {
        float back = 0;
        if (pill("folder.asal", "Bawaan", {x + w - wide - 8 * s_, y - 2 * s_}, false, true, &back)) { s.folder.clear(); apply(s, selected_); }
        room -= back + 8 * s_;
        fontsFor(utf8(s.folder));
    }
    text({x, y + 8 * s_}, s.folder.empty() ? std::format("{}fps, di samping klip", s.target) : utf8(s.folder), 14, kText, nullptr, room);
    ImGui::EndPopup();
}

void Ui::preview(ImVec2 a, ImVec2 b) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const Job* j = queue_.find(selected_);
    picture0_ = a;
    picture1_ = b;
    if (!j) {
        panel(a, b, 18);
        const ImVec2 c = (a + b) / 2;
        const std::string head = "Seret klip atau folder ke sini", more = "MP4, MOV, MKV, AVI, atau WebM. Dari 15 fps sampai 240 fps.";
        text({c.x - measure(head, 24, bold_).x / 2, c.y - 62 * s_}, head, 24, kText, bold_);
        text({c.x - measure(more, 15).x / 2, c.y - 22 * s_}, more, 15, kDim);
        const float w = measure("Pilih klip", 15, bold_).x + 40 * s_;
        if (pill("pilih", "Pilih klip", {c.x + w / 2, c.y + 20 * s_}, true)) host_.chooseClips();
        return;
    }
    d->AddRectFilled(a, b, IM_COL32(0, 0, 0, 255), 18 * s_);
    if (picture_.large) {
        const ImVec2 space = b - a;
        const float w = std::min(space.x, space.y * picture_.aspect), h = w / picture_.aspect;
        picture0_ = {std::floor((a.x + b.x - w) / 2), std::floor((a.y + b.y - h) / 2)};
        picture1_ = picture0_ + ImVec2(std::floor(w), std::floor(h));
        // Sudut gambar mengikuti sudut kotak; di sisi yang ada ruang kosongnya sudutnya makin lurus.
        const float spare = std::max(picture0_.x - a.x, picture0_.y - a.y);
        d->AddImageRounded(picture_.large, picture0_, picture1_, {0, 0}, {1, 1}, IM_COL32_WHITE, std::max(0.f, 18 * s_ - spare));
    } else if (picture_.problem.empty()) {
        const std::string t = "Membaca klip…";
        text((a + b) / 2 - measure(t, 15) / 2, t, 15, kDim);
    }
    if (j->width) {
        const std::string t = std::format("{}x{}, {}", j->width, j->height, ::rate(j->fps));
        const ImVec2 m = measure(t, 13, number_), p = a + at(14, 14), q = p + m + at(24, 11);
        panel(p, q, 14, true);
        text(p + at(12, 5.5f), t, 13, kText, number_);
    }

    std::vector<std::pair<std::string, ImU32>> lines;
    if (!picture_.problem.empty() && j->message.empty()) lines.emplace_back(picture_.problem, kBad);
    if (!j->message.empty()) lines.emplace_back(j->message, kBad);
    if (j->message.empty() && j->fps > j->set.target + .5) lines.emplace_back(std::format("Klip ini sudah {}. Naikkan fps hasil di atasnya.", ::rate(j->fps)), kAccent);
    for (const auto& n : j->notes) lines.emplace_back(n, kText);
    float right = b.x - 14 * s_;
    if (j->state == JobState::Done && !j->out.empty()) {
        float w = 0;
        if (pill("lihat", "Buka folder hasil", {right, b.y - 52 * s_}, true, true, &w)) host_.showInFolder(j->out);
        right -= w + 14 * s_;
    }
    if (!lines.empty()) {
        const float room = std::min(right - a.x - 42 * s_, 640 * s_);
        use(normal_, 14);
        float h = 0, w = 0;
        for (const auto& [t, c] : lines) { const ImVec2 m = ImGui::CalcTextSize(t.c_str(), nullptr, false, room); h += m.y + 4 * s_; w = std::max(w, m.x); }
        const ImVec2 p{a.x + 14 * s_, b.y - 14 * s_ - h - 16 * s_};
        panel(p, p + ImVec2(w + 28 * s_, h + 16 * s_), 14, true);
        float y = p.y + 9 * s_;
        for (const auto& [t, c] : lines) {
            d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + 14 * s_, y}, c, t.c_str(), nullptr, room);
            y += ImGui::CalcTextSize(t.c_str(), nullptr, false, room).y + 4 * s_;
        }
        ImGui::PopFont();
    }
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
    if (queue_.running()) {
        const auto now = std::find_if(jobs.begin(), jobs.end(), [](const Job& j) { return j.state == JobState::Running || j.state == JobState::Paused; });
        if (pill("batalkan", "Batalkan", {right, top}, false, true, &w)) queue_.cancel();
        right -= w + 10 * s_;
        const bool held = queue_.paused();
        if (pill(held ? "lanjut" : "jeda", held ? "Lanjutkan" : "Jeda", {right, top}, held, true, &w)) { if (held) queue_.resume(); else queue_.pause(); }
        right -= w;
        if (now != jobs.end()) {
            head = jobs.size() > 1 ? std::format("Klip {} dari {}", now - jobs.begin() + 1, jobs.size()) : "Merender";
            const double left = queue_.secondsLeft();
            more = held ? "Dijeda. GPU bebas dipakai program lain." : left > 0 ? "Sisa " + clock(left) : "Menghitung waktu…";
            if (const double f = queue_.framesPerSecond(); f > 0 && !held) more += std::format(", {:.0f} frame/dtk", f);
            const double part = now->total ? double(now->done) / double(now->total) : 0;
            const ImVec2 l{a.x + 18 * s_, b.y - 7 * s_}, m{b.x - 18 * s_, b.y - 4 * s_};
            ImDrawList* d = ImGui::GetWindowDrawList();
            d->AddRectFilled(l, m, IM_COL32(255, 255, 255, 30), 1.5f * s_);
            if (part > 0) d->AddRectFilled(l, {l.x + (m.x - l.x) * float(part), m.y}, kAccent, 1.5f * s_);
        }
    } else {
        if (pill("mulai", !waiting && again ? "Ulangi render" : "Mulai render", {right, top}, true, waiting + again > 0, &w)) begin();
        right -= w;
        if (waiting) {
            head = std::format("{} klip menunggu", waiting);
            const double left = queue_.secondsLeft();
            double bytes = 0;
            for (const Job& j : jobs) if (j.state == JobState::Waiting) bytes += double(std::max<int64_t>(0, queue_.bytesOf(j)));
            if (left > 0) more = "Sekitar " + clock(left) + (bytes > 0 ? " dan " + size(bytes) : "");
        } else if (done) head = again ? std::format("{} selesai, {} belum", done, again) : std::format("{} klip selesai", done);
        else head = again ? std::format("{} klip belum selesai", again) : "";
        if (const std::string p = queue_.roomProblem(); !p.empty()) { more = p; color = kAccent; }
        else if (!queue_.notice().empty()) { more = queue_.notice(); color = kAccent; }
    }
    const float x = a.x + 20 * s_, room = right - x - 16 * s_;
    if (more.empty()) text({x, a.y + 23 * s_}, head, 15, kText, bold_, room);
    else {
        text({x, a.y + 12 * s_}, head, 15, kText, bold_, room);
        text({x, a.y + 33 * s_}, more, 13, color, nullptr, room);
    }
}

void Ui::menu() {
    const Job* j = queue_.find(menuFor_);
    if (std::exchange(openMenu_, false)) ImGui::OpenPopup("menu");
    const bool busy = j && (j->state == JobState::Running || j->state == JobState::Paused), done = j && j->state == JobState::Done;
    const bool again = j && !busy && j->state != JobState::Waiting;
    ImGui::SetNextWindowSize({200 * s_, (16 + 34 * float(1 + again + !busy)) * s_});
    if (!ImGui::BeginPopup("menu", ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) return;
    if (!j) { ImGui::CloseCurrentPopup(); ImGui::EndPopup(); return; }
    const ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(a, b, IM_COL32(50, 53, 59, 246), 12 * s_);
    ImGui::GetWindowDrawList()->AddRect(a, b, IM_COL32(255, 255, 255, 40), 12 * s_);
    float y = a.y + 8 * s_;
    auto item = [&](const char* name, const char* t) {
        const ImVec2 p{a.x + 6 * s_, y}, q{b.x - 6 * s_, y + 34 * s_};
        const bool pressed = hit(name, p, q);
        if (ImGui::IsItemHovered()) ImGui::GetWindowDrawList()->AddRectFilled(p, q, kFill, 8 * s_);
        text({p.x + 12 * s_, p.y + 8 * s_}, t, 14, kText);
        y += 34 * s_;
        if (pressed) ImGui::CloseCurrentPopup();
        return pressed;
    };
    const int id = j->id;
    const fs::path shown = done ? j->out : j->source;
    if (item("menu.folder", done ? "Buka folder hasil" : "Buka folder klip")) host_.showInFolder(shown);
    if (again && item("menu.ulangi", "Render ulang")) queue_.retry(id);
    if (!busy && item("menu.hapus", "Hapus dari antrean")) remove(id);
    ImGui::EndPopup();
}

void Ui::askClose() { asking_ = true; }

void Ui::question() {
    if (std::exchange(asking_, false)) ImGui::OpenPopup("tutup");
    ImGui::SetNextWindowPos(ImGui::GetIO().DisplaySize / 2, ImGuiCond_Always, {.5f, .5f});
    ImGui::SetNextWindowSize(at(440, 168));
    if (!ImGui::BeginPopupModal("tutup", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) return;
    const ImVec2 a = ImGui::GetWindowPos(), b = a + ImGui::GetWindowSize();
    panel(a, b, 18, true);
    text(a + at(24, 22), "Render masih berjalan", 18, kText, bold_);
    text(a + at(24, 54), "Kalau ditutup, klip ini diulang dari awal nanti.", 14, kDim);
    float w = 0;
    if (pill("tanya.tetap", "Tetap render", {b.x - 24 * s_, b.y - 60 * s_}, true, true, &w) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) ImGui::CloseCurrentPopup();
    if (pill("tanya.tutup", "Tutup", {b.x - 34 * s_ - w, b.y - 60 * s_}, false)) { host_.quit(); ImGui::CloseCurrentPopup(); }
    ImGui::EndPopup();
}

void Ui::remove(int id) {
    const auto& v = queue_.jobs();
    const auto i = std::find_if(v.begin(), v.end(), [&](const Job& j) { return j.id == id; });
    if (i == v.end()) return;
    const int neighbour = i + 1 != v.end() ? (i + 1)->id : i != v.begin() ? (i - 1)->id : 0;
    if (queue_.remove(id) && id == selected_) selected_ = neighbour;
}

void Ui::add(const std::vector<fs::path>& paths) {
    int first = 0;
    for (const fs::path& p : paths) {
        std::vector<fs::path> files;
        std::error_code e;
        if (fs::is_directory(p, e)) {
            for (const auto& f : fs::directory_iterator(p, fs::directory_options::skip_permission_denied, e)) if (f.is_regular_file(e) && video(f.path())) files.push_back(f.path());
            std::sort(files.begin(), files.end(), before);
        } else files.push_back(p);
        for (const fs::path& f : files) { const int id = queue_.add(f, fresh_); if (!first) first = id; }
    }
    if (first) selected_ = first;
}
