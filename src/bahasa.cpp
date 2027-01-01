#include "bahasa.h"

#include <windows.h>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

constexpr Language kLanguages[] = {
    {"id", "Bahasa Indonesia", true}, {"en", "English", false}, {"ja", "日本語", false}, {"zh_hans", "简体中文", false}, {"zh_hant", "繁體中文", false}, {"ko", "한국어", false},
    {"es", "Español", true}, {"pt", "Português (Brasil)", true}, {"fr", "Français", true}, {"de", "Deutsch", true}, {"ru", "Русский", true}, {"vi", "Tiếng Việt", true}};

const Language* now = kLanguages;
std::unordered_map<std::string, std::string> texts;
std::vector<std::pair<std::string, std::string>> messages;  // urut: pesan yang membungkus pesan lain lebih dulu

std::string_view resource(const std::string& code) {
    const std::wstring name = L"BAHASA_" + std::wstring(code.begin(), code.end());
    const HMODULE self = GetModuleHandleW(nullptr);
    const HRSRC r = FindResourceW(self, name.c_str(), RT_RCDATA);
    const HGLOBAL data = r ? LoadResource(self, r) : nullptr;
    return data ? std::string_view(static_cast<const char*>(LockResource(data)), SizeofResource(self, r)) : std::string_view();
}

// Mencocokkan pesan dengan pola; isi tiap {} masuk ke found.
bool match(std::string_view s, std::string_view pattern, std::vector<std::string>& found) {
    found.clear();
    size_t hole = pattern.find("{}");
    if (!s.starts_with(pattern.substr(0, hole))) return false;
    if (hole == pattern.npos) return s.size() == pattern.size();
    s.remove_prefix(hole);
    for (;;) {
        pattern.remove_prefix(hole + 2);
        hole = pattern.find("{}");
        const std::string_view after = pattern.substr(0, hole);
        size_t end = s.size();
        if (hole == pattern.npos) { if (!s.ends_with(after)) return false; end -= after.size(); }
        else if ((end = s.find(after)) == s.npos) return false;
        found.emplace_back(s.substr(0, end));
        if (hole == pattern.npos) return true;
        s.remove_prefix(end + after.size());
    }
}

std::string fill(const std::string& pattern, const std::vector<std::string>& values) {
    std::string out;
    size_t next = 0;
    for (size_t i = 0; i < pattern.size(); ++i) {
        const size_t close = pattern[i] == '{' ? pattern.find('}', i) : pattern.npos;
        if (close == pattern.npos) { out += pattern[i]; continue; }
        const size_t at = close == i + 1 ? next++ : size_t(pattern[i + 1] - '0');
        if (at < values.size()) out += values[at];
        i = close;
    }
    return out;
}

std::string translate(const std::string& s, int depth) {
    std::vector<std::string> found;
    for (const auto& [from, to] : messages) {
        if (!match(s, from, found)) continue;
        for (std::string& v : found) {
            if (depth < 4) v = translate(v, depth + 1);  // pesan di dalam pesan
            const bool number = !v.empty() && std::count(v.begin(), v.end(), '.') == 1 && v.front() != '.' && v.back() != '.' && v.find_first_not_of("0123456789.") == v.npos;
            if (number && now->comma) std::replace(v.begin(), v.end(), '.', ',');
        }
        return fill(to, found);
    }
    return s;
}

}  // namespace

std::span<const Language> languages() { return kLanguages; }

const Language* findLanguage(const std::string& code) {
    const auto i = std::find_if(std::begin(kLanguages), std::end(kLanguages), [&](const Language& l) { return code == l.code; });
    return i == std::end(kLanguages) ? nullptr : i;
}

const Language& language() { return *now; }

const char* windowsLanguage() {
    ULONG n = 0, size = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &n, nullptr, &size)) return "en";
    std::vector<wchar_t> all(size);
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &n, all.data(), &size)) return "en";
    for (const wchar_t* p = all.data(); *p; p += wcslen(p) + 1) {
        std::string tag;
        for (const wchar_t* c = p; *c; ++c) tag += char(towlower(*c));
        if (tag.starts_with("zh")) return tag.find("hant") != tag.npos || tag.ends_with("-tw") || tag.ends_with("-hk") || tag.ends_with("-mo") ? "zh_hant" : "zh_hans";
        if (const Language* l = findLanguage(tag.substr(0, tag.find('-')))) return l->code;
    }
    return "en";
}

void setLanguage(const std::string& code) {
    const Language* l = findLanguage(code == "windows" ? windowsLanguage() : code);
    now = l ? l : kLanguages;
    texts.clear();
    messages.clear();
    std::string_view all = resource(now->code);
    std::string from;
    bool inMessages = false;
    while (!all.empty()) {
        const size_t end = std::min(all.find('\n'), all.size());
        std::string line(all.substr(0, end));
        all.remove_prefix(std::min(all.size(), end + 1));
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.starts_with("# ")) inMessages = line == "# pesan";
        else if (!line.starts_with("= ")) from = line;
        else if (inMessages) messages.emplace_back(from, line.substr(2));
        else texts[from] = line.substr(2);
    }
}

const char* tr(const char* id) {
    const auto i = texts.find(id);
    return i == texts.end() ? id : i->second.c_str();
}

std::string trMessage(const std::string& message) {
    if (messages.empty() || message.empty()) return message;
    std::string s = message;  // sebab kesalahan dari pustaka bisa beberapa baris
    std::replace(s.begin(), s.end(), '\n', ' ');
    const std::string t = translate(s, 0);
    return t == s ? message : t;
}
