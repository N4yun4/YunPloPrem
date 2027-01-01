// Bahasa jendela. Teks Indonesia di kode adalah kuncinya; terjemahannya di src/bahasa/<kode>.txt, ikut di dalam YunPloPrem.exe.
// Teks yang belum diterjemahkan tetap tampil dalam bahasa Indonesia. Kelengkapannya diperiksa tests/uji_bahasa.py.
#pragma once
#include <format>
#include <span>
#include <string>

struct Language { const char* code; const char* name; bool comma; };   // comma: 1,5 dan bukan 1.5
std::span<const Language> languages();
const Language* findLanguage(const std::string& code);                  // nullptr = tidak ada
const char* windowsLanguage();                                          // kode yang paling cocok dengan bahasa Windows
void setLanguage(const std::string& code);                              // windows = ikut bahasa Windows; kode lain yang tidak dikenal = id
const Language& language();

const char* tr(const char* id);

// Seperti std::format. Jumlah dan jenis {} di teks Indonesia diperiksa saat kompilasi.
template <class... A>
std::string trf(std::format_string<const A&...> id, const A&... a) {
    try { return std::vformat(tr(id.get().data()), std::make_format_args(a...)); } catch (const std::format_error&) { return std::vformat(id.get(), std::make_format_args(a...)); }
}

// Pesan yang sudah jadi dari mesin render atau antrean. Isi {} dikenali dari pola di bagian "# pesan", lalu dipasang lagi.
std::string trMessage(const std::string& message);
