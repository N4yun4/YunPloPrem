// Memori bersama antara jendela dan pembaca pratinjau (yunploprem-cli.exe --putar) atau mesin render.
// Urutannya: ShareHead, waktu tiap frame (frames + 1 angka double), ShareSlot sebanyak slots, lalu gambarnya mulai dari `data`.
#pragma once
#include <atomic>
#include <cstdint>
#include <string>

struct ShareHead {
    static constexpr uint32_t kMagic = 0x32505059;
    uint32_t magic;
    int32_t width, height, bits, rotation, fullRange, slots;
    double red, blue, pixel;                 // bagian merah dan biru di dalam kecerahan; lebar banding tinggi satu piksel
    int64_t frames, slotTable, data, bytes;  // letak tabel dan gambar; bytes = ukuran satu gambar NV12 atau P010
};

struct ShareSlot {
    std::atomic<uint32_t> version;           // ganjil: sedang ditulis
    std::atomic<int64_t> index;              // -1 = kosong
};

class ShareView {                            // sisi jendela
public:
    ShareView() = default;
    ~ShareView() { close(); }
    ShareView(const ShareView&) = delete;
    ShareView& operator=(const ShareView&) = delete;

    bool open(const std::string& name);
    void close();
    explicit operator bool() const { return head_; }
    const ShareHead& head() const { return *head_; }
    const double* times() const { return reinterpret_cast<const double*>(head_ + 1); }
    bool has(int64_t frame) const;
    bool copy(int64_t frame, uint8_t* to) const;  // head().bytes byte; false = belum ada
    int64_t newest() const;                       // nomor frame terbesar yang tersimpan; -1 = belum ada

private:
    void* map_ = nullptr;
    const ShareHead* head_ = nullptr;
};
