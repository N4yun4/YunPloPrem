#include "player.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <format>

Player::Player(const std::filesystem::path& cli, const std::filesystem::path& clip)
    : worker_(std::make_unique<Worker>(cli, std::vector<std::wstring>{L"--putar", std::filesystem::absolute(clip).wstring()})) {}

Player::~Player() { worker_->kill(); }

bool Player::ready() {
    for (const Event& e : worker_->events()) {
        if (e.size() != 2) continue;
        if (e[0] == "gagal") problem_ = e[1];
        if (e[0] == "buka" && !view_ && !view_.open(e[1])) problem_ = "Pratinjau tidak bisa dibuka.";
    }
    if (problem_.empty() && worker_->ended()) problem_ = "Pembaca pratinjau berhenti mendadak.";
    return view_ && problem_.empty();
}

double Player::time(int64_t f) const { return view_.times()[std::clamp<int64_t>(f, 0, frames())]; }

int64_t Player::at(double t) const {
    const double* from = view_.times();
    return std::clamp<int64_t>(std::upper_bound(from, from + frames(), t + 1e-5) - from - 1, 0, frames() - 1);
}

void Player::want(int64_t frame, int64_t stride) {
    if (frame == frame_ && stride == stride_) return;
    frame_ = frame;
    stride_ = stride;
    worker_->send(std::format("tuju {} {}", frame, stride).c_str());
}

bool ShareView::open(const std::string& name) {
    close();
    map_ = OpenFileMappingA(FILE_MAP_READ, FALSE, name.c_str());
    head_ = map_ ? static_cast<const ShareHead*>(MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0)) : nullptr;
    if (head_ && head_->magic != ShareHead::kMagic) close();
    return head_;
}

void ShareView::close() {
    if (head_) UnmapViewOfFile(head_);
    if (map_) CloseHandle(map_);
    head_ = nullptr;
    map_ = nullptr;
}

bool ShareView::copy(int64_t frame, uint8_t* to) const {
    const auto* base = reinterpret_cast<const uint8_t*>(head_);
    const auto* slot = reinterpret_cast<const ShareSlot*>(base + head_->slotTable);
    for (int i = 0; i < head_->slots; ++i) {
        const uint32_t before = slot[i].version;
        if (before % 2 || slot[i].index != frame) continue;
        std::memcpy(to, base + head_->data + head_->bytes * i, size_t(head_->bytes));
        std::atomic_thread_fence(std::memory_order_acquire);
        if (slot[i].version == before) return true;  // kalau tidak, gambarnya diganti selagi disalin
    }
    return false;
}

bool ShareView::has(int64_t frame) const {
    const auto* slot = reinterpret_cast<const ShareSlot*>(reinterpret_cast<const uint8_t*>(head_) + head_->slotTable);
    return std::any_of(slot, slot + head_->slots, [&](const ShareSlot& s) { return s.version % 2 == 0 && s.index == frame; });
}

int64_t ShareView::newest() const {
    int64_t most = -1;
    const auto* slot = reinterpret_cast<const ShareSlot*>(reinterpret_cast<const uint8_t*>(head_) + head_->slotTable);
    for (int i = 0; i < head_->slots; ++i) if (slot[i].version % 2 == 0) most = std::max<int64_t>(most, slot[i].index);
    return most;
}
