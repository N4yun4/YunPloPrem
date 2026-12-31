// Pratinjau: garis geser asli dan hasil, tombol putar, garis waktu, dan titik potong.
#include "ui_kit.h"

namespace {

constexpr double kRates[] = {1, .5, .25, .125, .0625};

std::string moment(double t) {
    const int64_t ms = std::llround(std::max(0., t) * 1000);
    return std::format("{}:{:02},{:03}", ms / 60000, ms / 1000 % 60, ms % 1000);
}

}  // namespace

void Ui::toggle() { viewer_.play(!viewer_.playing()); }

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
    const bool live = viewer_.live() && !viewer_.watching(), moving = !live && viewer_.before();
    const ImTextureID left = live ? viewer_.live() : moving ? ImTextureID(viewer_.before()) : picture_.large, right = moving ? ImTextureID(viewer_.after()) : 0;
    const float aspect = live || moving ? viewer_.aspect() : picture_.aspect;
    if (left) {
        const ImVec2 space = b - a;
        const float w = std::min(space.x, space.y * aspect), h = w / aspect;
        picture0_ = {std::floor((a.x + b.x - w) / 2), std::floor((a.y + b.y - h) / 2)};
        picture1_ = picture0_ + ImVec2(std::floor(w), std::floor(h));
        // Sudut gambar mengikuti sudut kotak; di sisi yang ada ruang kosongnya sudutnya makin lurus.
        const float spare = std::max(picture0_.x - a.x, picture0_.y - a.y), round = std::max(0.f, 18 * s_ - spare);
        ImGui::SetNextItemAllowOverlap();
        if (hit("layar", picture0_, picture1_) && !live) toggle();
        d->AddImageRounded(left, picture0_, picture1_, {0, 0}, {1, 1}, IM_COL32_WHITE, round);
        if (right) {
            const ImVec2 span = picture1_ - picture0_;
            const float x = std::floor(picture0_.x + span.x * split_);
            if (x < picture1_.x) d->AddImageRounded(right, {x, picture0_.y}, picture1_, {(x - picture0_.x) / span.x, 0}, {1, 1}, IM_COL32_WHITE, round, ImDrawFlags_RoundCornersRight);
            ImGui::SetNextItemAllowOverlap();
            hit("geser", {x - 16 * s_, picture0_.y}, {x + 16 * s_, picture1_.y});
            const bool on = ImGui::IsItemActive() || ImGui::IsItemHovered();
            if (on) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0)) split_ = std::clamp((ImGui::GetIO().MousePos.x - picture0_.x) / span.x, 0.f, 1.f);
            for (const float part : {0.f, .25f, .5f, .75f, 1.f}) { const float px = picture0_.x + span.x * part, py = (picture0_.y + picture1_.y) / 2; places_[std::format("geser.{:.0f}", part * 100)] = {px, py, px, py}; }
            const ImVec2 c{x, std::floor(picture0_.y + span.y * .5f)};
            d->AddRectFilled({x - s_, picture0_.y}, {x + s_, picture1_.y}, IM_COL32(255, 255, 255, 230));
            d->AddCircleFilled(c, (on ? 17 : 16) * s_, IM_COL32(255, 255, 255, 235), 40);
            for (const float way : {-1.f, 1.f}) {
                const ImVec2 tip = c + at(way * 9, 0);
                d->AddLine(tip, tip + at(-way * 4, -4), kInk, 1.6f * s_);
                d->AddLine(tip, tip + at(-way * 4, 4), kInk, 1.6f * s_);
            }
        }
    } else if (picture_.problem.empty()) {
        const std::string t = "Membaca klip…";
        text((a + b) / 2 - measure(t, 15) / 2, t, 15, kDim);
    }
    auto tag = [&](const std::string& t, bool toRight) {
        const ImVec2 m = measure(t, 13, number_), box = m + at(24, 11), p = toRight ? ImVec2(b.x - 14 * s_ - box.x, a.y + 14 * s_) : a + at(14, 14);
        panel(p, p + box, 14, true);
        text(p + at(12, 5.5f), t, 13, kText, number_);
    };
    if (live) tag(comma(std::format("Sedang dibuat, {:.1f} dtk", j->from + double(j->done) / j->set.target)), false);
    else if (right) {
        tag("Asli, " + ::rate(j->fps), false);
        tag(j->set.slowmo ? std::format("Hasil, slow-mo {:.3g}x", j->set.target / 60.) : std::format("Hasil, {} fps", j->set.target), true);
    } else if (j->width) tag(std::format("{}x{}, {}", j->width, j->height, ::rate(j->fps)), false);

    std::vector<std::pair<std::string, ImU32>> lines;
    if (!picture_.problem.empty() && j->message.empty()) lines.emplace_back(picture_.problem, kBad);
    if (!j->message.empty()) lines.emplace_back(j->message, kBad);
    if (j->message.empty() && j->fps > j->set.target + .5) lines.emplace_back(std::format("Klip ini sudah {}. Naikkan fps hasil di atasnya.", ::rate(j->fps)), kAccent);
    for (const auto& n : j->notes) lines.emplace_back(n, kText);
    if (picture_.problem.empty() && !viewer_.problem().empty()) lines.emplace_back(viewer_.problem(), kBad);
    float edge = b.x - 14 * s_;
    if (j->state == JobState::Done && !j->out.empty()) {
        float w = 0;
        if (pill("lihat", "Buka folder hasil", {edge, b.y - 52 * s_}, true, true, &w)) host_.showInFolder(j->out);
        edge -= w + 14 * s_;
    }
    if (!lines.empty()) {
        const float room = std::min(edge - a.x - 42 * s_, 640 * s_);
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

// Titik awal atau akhir potongan dipasang di posisi putar.
void Ui::mark(bool from) {
    const Job* j = queue_.find(selected_);
    if (!j || !j->fps || (j->state != JobState::Waiting && j->state != JobState::Failed && j->state != JobState::Cancelled)) return;
    const double t = viewer_.time(), end = j->to > 0 ? j->to : j->seconds;
    if (from) queue_.trim(j->id, t, t < end ? j->to : 0);
    else queue_.trim(j->id, t + 1 / j->fps > j->from ? j->from : 0, t + 1 / j->fps);  // frame yang tampil ikut
}

void Ui::transport(ImVec2 a, ImVec2 b) {
    panel(a, b, 18);
    const Job* j = queue_.find(selected_);
    if (!j) return;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float mid = (a.y + b.y) / 2;
    const bool ok = viewer_.problem().empty() && picture_.problem.empty();
    float x = a.x + 26 * s_;
    auto round = [&](const char* name, float r) {
        const bool pressed = hit(name, {x - r * s_, mid - r * s_}, {x + r * s_, mid + r * s_}, ok);
        if (ok && ImGui::IsItemHovered()) d->AddCircleFilled({x, mid}, r * s_, kFill, 32);
        return pressed;
    };
    const ImU32 tone = ok ? kText : kFaint;
    auto arrow = [&](float way) {  // segitiga dan garis: satu frame
        d->AddTriangleFilled({x + way * 4 * s_, mid}, {x - way * 3 * s_, mid - 5 * s_}, {x - way * 3 * s_, mid + 5 * s_}, tone);
        d->AddRectFilled({x + way * 5.5f * s_ - s_, mid - 5 * s_}, {x + way * 5.5f * s_ + s_, mid + 5 * s_}, tone);
    };
    if (round("mundur", 15)) viewer_.step(-1);
    arrow(-1);
    x += 37 * s_;
    if (round("putar", 19)) toggle();
    if (viewer_.playing()) for (const float k : {-1.f, 1.f}) d->AddRectFilled({x + k * 4 * s_ - 1.8f * s_, mid - 7 * s_}, {x + k * 4 * s_ + 1.8f * s_, mid + 7 * s_}, tone, s_);
    else d->AddTriangleFilled({x + 8 * s_, mid}, {x - 5 * s_, mid - 8 * s_}, {x - 5 * s_, mid + 8 * s_}, tone);
    x += 37 * s_;
    if (round("maju", 15)) viewer_.step(1);
    arrow(1);
    x += 28 * s_;

    text({x, mid - 17 * s_}, moment(viewer_.time()), 15, tone, number_);
    const int64_t all = viewer_.frames();
    text({x, mid + 3 * s_}, all && viewer_.frame() >= 0 ? std::format("frame {}", viewer_.frame() + 1) : j->seconds > 0 ? "dari " + moment(j->seconds) : "", 12, kDim, number_);
    x += 88 * s_;

    float right = b.x - 14 * s_;
    {   // hanya pratinjau
        const ImVec2 c{right - 14 * s_, mid};
        if (hit("lebar", c - at(15, 15), c + at(15, 15))) wide_ = !wide_;
        if (ImGui::IsItemHovered()) d->AddCircleFilled(c, 15 * s_, kFill, 32);
        const float in = wide_ ? 2.f : 6.f, out = wide_ ? 6.f : 2.f;
        for (const float k : {-1.f, 1.f}) {
            const ImVec2 corner = c + at(k * in, -k * in);
            d->AddLine(corner, corner - at(k * (in - out), 0), kText, 1.5f * s_);
            d->AddLine(corner, corner + at(0, k * (in - out)), kText, 1.5f * s_);
        }
        right = c.x - 24 * s_;
    }
    const int now = int(std::min_element(std::begin(kRates), std::end(kRates), [&](double p, double q) { return std::abs(p - prefs_.rate) < std::abs(q - prefs_.rate); }) - std::begin(kRates));
    auto speed = [&](int i) { prefs_.rate = kRates[i]; keep(); };
    if (right - x > 500 * s_) {
        const float w = 232 * s_;
        if (const int i = choose("laju", right - w, mid - 17.5f * s_, w, {{"1", "1x"}, {"2", "1/2"}, {"4", "1/4"}, {"8", "1/8"}, {"16", "1/16"}}, now, ok, true); i >= 0) speed(i);
        right -= w;
    } else {
        const char* names[] = {"1x", "1/2", "1/4", "1/8", "1/16"};
        const ImVec2 p{right - 54 * s_, mid - 17.5f * s_}, q{right, mid + 17.5f * s_};
        if (hit("laju", p, q, ok)) speed((now + 1) % 5);
        d->AddRectFilled(p, q, ImGui::IsItemHovered() ? kOn : kWell, 10 * s_);
        const ImVec2 m = measure(names[now], 14, number_);
        text((p + q) / 2 - m / 2, names[now], 14, tone, number_);
        right = p.x;
    }
    timeline({x + 10 * s_, a.y}, {right - 22 * s_, b.y}, *j);
}

void Ui::timeline(ImVec2 a, ImVec2 b, const Job& j) {
    if (j.seconds <= 0 || b.x - a.x < 40 * s_) return;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float mid = (a.y + b.y) / 2, w = b.x - a.x, thick = 3 * s_;
    const bool free = j.state == JobState::Waiting || j.state == JobState::Failed || j.state == JobState::Cancelled;
    auto where = [&](double t) { return a.x + w * float(std::clamp(t / j.seconds, 0., 1.)); };
    const double mouse = std::clamp(double(ImGui::GetIO().MousePos.x - a.x) / w, 0., 1.) * j.seconds;
    if (!cutting_) { cutFrom_ = float(j.from); cutTo_ = float(j.to > 0 ? j.to : j.seconds); }
    const bool cut = j.from || j.to || cutting_;

    ImGui::SetNextItemAllowOverlap();
    hit("waktu", {a.x - 8 * s_, mid - 14 * s_}, {b.x + 8 * s_, mid + 14 * s_}, viewer_.problem().empty());
    const bool held = ImGui::IsItemActive(), over = held || ImGui::IsItemHovered();
    if (held && (ImGui::IsItemActivated() || ImGui::GetIO().MouseDelta.x != 0)) { viewer_.play(false); viewer_.go(mouse); }
    for (int i = 0; i <= 10; ++i) places_[std::format("waktu.{}", i * 10)] = {a.x + w * float(i) / 10, mid, a.x + w * float(i) / 10, mid};

    d->AddRectFilled({a.x, mid - thick}, {b.x, mid + thick}, IM_COL32(0, 0, 0, 90), thick);
    d->AddRectFilled({where(cutFrom_), mid - thick}, {where(cutTo_), mid + thick}, IM_COL32(255, 255, 255, cut ? 90 : 60), cut ? 0 : thick);
    if (j.done && j.state != JobState::Done) d->AddRectFilled({where(j.from), mid - thick}, {where(j.from + j.length() * double(j.done) / double(std::max<int64_t>(1, j.total))), mid + thick}, kAccent);  // yang sudah jadi

    if (free && j.fps > 0) for (const int k : {1, 2}) {
        const float x = where(k == 1 ? cutFrom_ : cutTo_), way = k == 1 ? -1.f : 1.f;
        const ImVec2 p{x + (k == 1 ? -9 : -1) * s_, mid - 13 * s_}, q{x + (k == 1 ? 1 : 9) * s_, mid + 13 * s_};
        hit(k == 1 ? "potong.awal" : "potong.akhir", p, q);
        const bool grab = ImGui::IsItemActive(), on = grab || ImGui::IsItemHovered();
        if (on) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (grab && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2 * s_)) {
            cutting_ = k;
            const float least = float(2 / j.fps);
            if (k == 1) cutFrom_ = std::min(float(mouse), cutTo_ - least); else cutTo_ = std::max(float(mouse), cutFrom_ + least);
            viewer_.play(false);
            viewer_.go(k == 1 ? cutFrom_ : cutTo_ - .5 / j.fps);
        }
        if (!grab && cutting_ == k) { cutting_ = 0; queue_.trim(j.id, cutFrom_, cutTo_); return; }
        const ImU32 c = cut ? kAccent : on ? kText : IM_COL32(255, 255, 255, 120);
        d->AddRectFilled({x - s_, mid - 10 * s_}, {x + s_, mid + 10 * s_}, c);
        for (const float y : {-10.f, 8.f}) d->AddRectFilled({std::min(x, x - way * 5 * s_), mid + y * s_}, {std::max(x, x - way * 5 * s_), mid + (y + 2) * s_}, c);
    }
    d->AddCircleFilled({where(viewer_.time()), mid}, (over ? 8 : 7) * s_, viewer_.problem().empty() ? kText : kFaint, 32);
}
