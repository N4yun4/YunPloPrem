// Pembaca pratinjau (yunploprem-cli.exe --putar klip.mp4) dan sisi penulis memori bersamanya.
#pragma once
#include "share.h"
#include "video_in.h"

class ShareOut {
public:
    ShareOut(const VideoInfo&, const std::vector<double>& times, int slots);
    ~ShareOut();
    ShareOut(const ShareOut&) = delete;
    ShareOut& operator=(const ShareOut&) = delete;

    const std::string& name() const { return name_; }
    ShareHead& head() const { return *head_; }
    ShareSlot* begin() const { return slot_; }
    ShareSlot* end() const { return slot_ + head_->slots; }
    void store(ShareSlot* to, int64_t frame, const GpuBuf& nv12);

private:
    std::string name_;
    void* map_ = nullptr;
    ShareHead* head_ = nullptr;
    ShareSlot* slot_ = nullptr;
    bool pinned_ = false;
};

// Menulis "buka <tab> nama memori bersama" lalu melayani "tuju <frame> <langkah>" dari stdin sampai stdin ditutup atau "batal".
int serve(const std::filesystem::path& clip);
