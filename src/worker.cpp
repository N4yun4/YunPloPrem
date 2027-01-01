#include "worker.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <format>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x == INVALID_HANDLE_VALUE ? nullptr : x) {}
    Handle(Handle&& o) noexcept : h(std::exchange(o.h, nullptr)) {}
    Handle& operator=(Handle&& o) noexcept { std::swap(h, o.h); return *this; }
    ~Handle() { close(); }
    void close() { if (h) CloseHandle(std::exchange(h, nullptr)); }
};

Event split(std::string_view s) {
    Event e;
    for (size_t at = 0;;) {
        const size_t tab = s.find('\t', at);
        e.emplace_back(s.substr(at, tab - at));
        if (tab == s.npos) return e;
        at = tab + 1;
    }
}

[[noreturn]] void failed() { throw std::runtime_error(std::format("Mesin render tidak bisa dijalankan (galat Windows {}). Periksa apakah yunploprem-cli.exe masih ada di folder aplikasi.", GetLastError())); }

}  // namespace

struct Worker::Impl {
    Handle job, process, in, out;
    std::mutex lock;
    std::vector<Event> ready;
    bool closed = false;
    std::jthread reader;

    Impl(const std::filesystem::path& program, std::wstring line) {
        SECURITY_ATTRIBUTES share{sizeof share, nullptr, TRUE};
        Handle childIn, childOut;
        // Ujung milik aplikasi tidak boleh diwariskan: proses anak harus tahu kalau aplikasinya mati.
        if (!CreatePipe(&childIn.h, &in.h, &share, 0) || !CreatePipe(&out.h, &childOut.h, &share, 1 << 16)) failed();
        SetHandleInformation(in.h, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out.h, HANDLE_FLAG_INHERIT, 0);
        Handle none(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &share, OPEN_EXISTING, 0, nullptr));

        job = Handle(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job.h || !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limit, sizeof limit)) failed();

        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 2, 0, &bytes);
        std::vector<char> room(bytes);
        STARTUPINFOEXW si{};
        si.StartupInfo = {.cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = childIn.h, .hStdOutput = childOut.h, .hStdError = none.h};
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room.data());
        HANDLE shared[] = {childIn.h, childOut.h, none.h};
        if (!si.lpAttributeList || !InitializeProcThreadAttributeList(si.lpAttributeList, 2, 0, &bytes)) failed();
        PROCESS_INFORMATION pi{};
        const bool ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, shared, sizeof shared, nullptr, nullptr)
            && UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job.h, sizeof job.h, nullptr, nullptr)
            && CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                              program.has_parent_path() ? program.parent_path().c_str() : nullptr, &si.StartupInfo, &pi);
        const DWORD error = GetLastError();
        DeleteProcThreadAttributeList(si.lpAttributeList);
        if (!ok) { SetLastError(error); failed(); }
        process = Handle(pi.hProcess);
        CloseHandle(pi.hThread);
        childIn.close();
        childOut.close();
        reader = std::jthread([this] { read(); });
    }

    ~Impl() {
        send("batal");
        in.close();
        if (WaitForSingleObject(process.h, 5000) != WAIT_OBJECT_0) TerminateProcess(process.h, 1);
    }

    void read() {
        std::string text;
        char some[4096];
        for (DWORD n; ReadFile(out.h, some, sizeof some, &n, nullptr) && n;) {
            text.append(some, n);
            size_t at = 0;
            const std::lock_guard hold(lock);
            for (size_t end; (end = text.find('\n', at)) != text.npos; at = end + 1) {
                std::string_view s(text.data() + at, end - at);
                if (s.ends_with('\r')) s.remove_suffix(1);
                if (!s.empty()) ready.push_back(split(s));
            }
            text.erase(0, at);
        }
        const std::lock_guard hold(lock);
        closed = true;
    }

    void send(const char* word) {
        const std::string s = std::string(word) + "\n";
        DWORD n;
        if (in.h) WriteFile(in.h, s.data(), DWORD(s.size()), &n, nullptr);  // gagal kalau prosesnya sudah selesai
    }
};

std::wstring commandLine(const std::vector<std::wstring>& arguments) {
    std::wstring line;
    for (const std::wstring& a : arguments) {
        line += line.empty() ? L"\"" : L" \"";
        size_t slashes = 0;
        for (const wchar_t c : a) {  // garis miring hanya perlu digandakan di depan tanda kutip
            if (c == L'\\') { ++slashes; continue; }
            line.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
            slashes = 0;
            line += c;
        }
        line.append(slashes * 2, L'\\');
        line += L'"';
    }
    return line;
}

Worker::Worker(const std::filesystem::path& program, const std::vector<std::wstring>& arguments)
    : impl_(std::make_unique<Impl>(program, L"\"" + program.wstring() + L"\" " + commandLine(arguments))) {}
Worker::~Worker() = default;

std::vector<Event> Worker::events() {
    const std::lock_guard hold(impl_->lock);
    return std::exchange(impl_->ready, {});
}
bool Worker::ended() {
    const std::lock_guard hold(impl_->lock);
    return impl_->closed && impl_->ready.empty() && WaitForSingleObject(impl_->process.h, 0) == WAIT_OBJECT_0;
}
int Worker::exitCode() const {
    DWORD code = 0;
    GetExitCodeProcess(impl_->process.h, &code);
    return int(code);
}
void Worker::send(const char* word) { impl_->send(word); }
void Worker::kill() { TerminateProcess(impl_->process.h, 1); }
