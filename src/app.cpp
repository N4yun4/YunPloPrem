// YunPloPrem.exe: jendela Windows dan D3D11 untuk src/ui.*. Merender dan membaca klip dilakukan yunploprem-cli.exe.
#include "ui.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

fs::path pathOf(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

void need(HRESULT r, const char* what) {
    if (FAILED(r)) throw std::runtime_error(std::format("{} gagal (kode {:#x}). Perbarui driver kartu grafis lalu coba lagi.", what, unsigned(r)));
}

struct Image { int w = 0, h = 0; std::vector<uint8_t> bgra; };

Image readBmp(const fs::path& file) {  // hanya bentuk yang ditulis yunploprem-cli.exe --intip
    std::ifstream in(file, std::ios::binary);
    BITMAPFILEHEADER head{};
    BITMAPINFOHEADER info{};
    Image i;
    if (!in.read(reinterpret_cast<char*>(&head), sizeof head) || !in.read(reinterpret_cast<char*>(&info), sizeof info)) return {};
    if (head.bfType != 0x4d42 || info.biBitCount != 32 || info.biWidth < 1 || info.biWidth > 4096 || info.biHeight >= 0 || info.biHeight < -4096) return {};
    i.w = info.biWidth;
    i.h = -info.biHeight;
    i.bgra.resize(size_t(i.w) * size_t(i.h) * 4);
    return in.read(reinterpret_cast<char*>(i.bgra.data()), std::streamsize(i.bgra.size())) ? i : Image{};
}

// Rata-rata kotak menjadi w x h, dalam pecahan supaya gradasi halusnya tidak bergaris.
std::vector<float> shrink(const Image& i, int w, int h) {
    std::vector<float> out(size_t(w) * size_t(h) * 4);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const int x0 = x * i.w / w, x1 = std::max(x0 + 1, (x + 1) * i.w / w), y0 = y * i.h / h, y1 = std::max(y0 + 1, (y + 1) * i.h / h);
        float sum[4]{};
        for (int b = y0; b < y1; ++b) for (int a = x0; a < x1; ++a) for (int c = 0; c < 4; ++c) sum[c] += i.bgra[(size_t(b) * size_t(i.w) + size_t(a)) * 4 + size_t(c)];
        for (int c = 0; c < 4; ++c) out[(size_t(y) * size_t(w) + size_t(x)) * 4 + size_t(c)] = sum[c] / float((x1 - x0) * (y1 - y0)) / 255;
    }
    return out;
}

void blur(std::vector<float>& p, int w, int h, int radius) {  // tiga kali rata-rata kotak = mendekati Gauss
    std::vector<float> line;
    auto pass = [&](int n, int count, size_t step, size_t next) {
        line.resize(size_t(n));
        for (int k = 0; k < count; ++k) for (size_t c = 0; c < 3; ++c) {
            float* v = p.data() + size_t(k) * next + c;
            for (int i = 0; i < n; ++i) line[size_t(i)] = v[size_t(i) * step];
            for (int i = 0; i < n; ++i) {
                float sum = 0;
                for (int d = -radius; d <= radius; ++d) sum += line[size_t(std::clamp(i + d, 0, n - 1))];
                v[size_t(i) * step] = sum / float(2 * radius + 1);
            }
        }
    };
    for (int i = 0; i < 3; ++i) { pass(w, h, 4, size_t(w) * 4); pass(h, w, size_t(w) * 4, 4); }
}

struct Gpu {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11Texture2D> target;
    ComPtr<ID3D11RenderTargetView> view;
    int w = 0, h = 0;

    Gpu() {
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        need(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context), "Membuka D3D11");
    }

    void attach(HWND window) {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        need(device.As(&dxgi), "Membuka DXGI");
        need(dxgi->GetAdapter(&adapter), "Membuka DXGI");
        need(adapter->GetParent(IID_PPV_ARGS(&factory)), "Membuka DXGI");
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        d.Scaling = DXGI_SCALING_NONE;
        need(factory->CreateSwapChainForHwnd(device.Get(), window, &d, nullptr, nullptr, &swap), "Membuat layar");
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    }

    void resize(int width, int height) {
        if (width < 1 || height < 1 || (width == w && height == h && view)) return;
        view.Reset();
        target.Reset();
        w = width;
        h = height;
        if (swap) {
            need(swap->ResizeBuffers(0, UINT(w), UINT(h), DXGI_FORMAT_UNKNOWN, 0), "Mengubah ukuran layar");
            need(swap->GetBuffer(0, IID_PPV_ARGS(&target)), "Mengambil layar");
        } else {
            const CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_B8G8R8A8_UNORM, UINT(w), UINT(h), 1, 1, D3D11_BIND_RENDER_TARGET);
            need(device->CreateTexture2D(&d, nullptr, &target), "Membuat layar uji");
        }
        need(device->CreateRenderTargetView(target.Get(), nullptr, &view), "Membuat layar");
    }

    ComPtr<ID3D11ShaderResourceView> texture(const void* data, int width, int height, DXGI_FORMAT format, int pixel) {
        const CD3D11_TEXTURE2D_DESC d(format, UINT(width), UINT(height), 1, 1, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
        const D3D11_SUBRESOURCE_DATA from{data, UINT(width * pixel), 0};
        ComPtr<ID3D11Texture2D> t;
        ComPtr<ID3D11ShaderResourceView> v;
        need(device->CreateTexture2D(&d, &from, &t), "Membuat gambar");
        need(device->CreateShaderResourceView(t.Get(), nullptr, &v), "Membuat gambar");
        return v;
    }

    void save(const fs::path& to) {
        D3D11_TEXTURE2D_DESC d;
        target->GetDesc(&d);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> copy;
        need(device->CreateTexture2D(&d, nullptr, &copy), "Menyalin layar");
        context->CopyResource(copy.Get(), target.Get());
        D3D11_MAPPED_SUBRESOURCE m;
        need(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m), "Menyalin layar");
        const BITMAPFILEHEADER head{0x4d42, DWORD(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)) + DWORD(w * h * 4), 0, 0, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)};
        const BITMAPINFOHEADER info{sizeof info, w, -h, 1, 32, BI_RGB, DWORD(w * h * 4), 0, 0, 0, 0};
        std::ofstream out(to, std::ios::binary);
        out.write(reinterpret_cast<const char*>(&head), sizeof head).write(reinterpret_cast<const char*>(&info), sizeof info);
        for (int y = 0; y < h; ++y) out.write(static_cast<const char*>(m.pData) + size_t(y) * m.RowPitch, w * 4);
        context->Unmap(copy.Get(), 0);
    }
};

// Gambar tiap klip, dibuat yunploprem-cli.exe satu per satu dan disimpan di pengaturan/gambar.
class Gallery {
public:
    Gallery(Gpu& g, JobQueue& q, fs::path folder, fs::path cli) : gpu_(g), queue_(q), folder_(std::move(folder)), cli_(std::move(cli)) {
        std::error_code e;
        fs::create_directories(folder_, e);
        std::vector<fs::path> old;  // milik klip yang sudah tidak ada di antrean
        for (const auto& f : fs::directory_iterator(folder_, e)) {
            const std::wstring n = f.path().stem().wstring();
            if (f.path().extension() == L".bmp" && !n.empty() && std::all_of(n.begin(), n.end(), iswdigit) && n.size() < 10 && !queue_.find(std::stoi(n))) old.push_back(f.path());
        }
        for (const auto& f : old) fs::remove(f, e);
    }

    // true: ada gambar baru. Pekerjaannya satu langkah per panggilan supaya jendela tidak tersendat.
    bool poll(int selected) {
        bool changed = false;
        for (auto i = items_.begin(); i != items_.end();) {
            if (queue_.find(i->first)) { ++i; continue; }
            if (i->first != reading_) { std::error_code e; fs::remove(file(i->first), e); }
            i = items_.erase(i);
        }
        if (worker_) {
            for (const Event& e : worker_->events()) {
                if (e[0] == "klip" && e.size() == 7) {
                    try { queue_.describe(reading_, std::stoi(e[1]), std::stoi(e[2]), std::stod(e[3]), std::stod(e[4])); } catch (const std::exception&) {}
                    changed = true;
                }
                if (e[0] == "gagal" && e.size() == 2 && queue_.find(reading_)) { items_[reading_].picture.problem = e[1]; changed = true; }
            }
            if (worker_->ended()) {
                worker_.reset();
                if (!queue_.find(reading_)) { std::error_code e; fs::remove(file(reading_), e); }
                reading_ = 0;
            }
        }
        const Job* pick = nullptr;  // klip yang dipilih didahulukan
        for (const Job& j : queue_.jobs()) if (!items_[j.id].tried && (!pick || j.id == selected)) pick = &j;
        if (pick) {
            Item& i = items_[pick->id];
            if (pick->id != reading_ && pick->width && fs::exists(file(pick->id))) { load(pick->id, i); i.tried = true; changed = true; }
            else if (!worker_) {
                try {
                    if (!i.asked) { worker_ = std::make_unique<Worker>(cli_, std::vector<std::wstring>{L"--intip", pick->source.wstring(), file(pick->id).wstring()}); reading_ = pick->id; i.asked = true; }
                    else { i.tried = true; if (i.picture.problem.empty()) i.picture.problem = "Klip tidak bisa dibaca."; changed = true; }
                } catch (const std::exception& e) { i.picture.problem = e.what(); i.tried = true; changed = true; }
            }
        }
        if (selected != shown_ && (!selected || items_[selected].tried)) {
            shown_ = selected;
            large_.Reset();
            glass_.Reset();
            if (const Image p = selected ? readBmp(file(selected)) : Image{}; p.w) {
                large_ = gpu_.texture(p.bgra.data(), p.w, p.h, DXGI_FORMAT_B8G8R8X8_UNORM, 4);
                const int w = p.w >= p.h ? 160 : std::max(1, 160 * p.w / p.h), h = p.w >= p.h ? std::max(1, 160 * p.h / p.w) : 160;
                auto mini = shrink(p, w, h);
                blur(mini, w, h, 4);
                for (size_t i = 0; i < mini.size(); i += 4) std::swap(mini[i], mini[i + 2]);  // BGRA jadi RGBA
                glass_ = gpu_.texture(mini.data(), w, h, DXGI_FORMAT_R32G32B32A32_FLOAT, 16);
            }
            changed = true;
        }
        return changed;
    }

    bool busy() const {
        return worker_ || std::any_of(queue_.jobs().begin(), queue_.jobs().end(), [&](const Job& j) { const auto i = items_.find(j.id); return i == items_.end() || !i->second.tried; });
    }

    Picture get(int id) const {
        const auto i = items_.find(id);
        if (i == items_.end()) return {};
        Picture p = i->second.picture;
        if (id == shown_) { p.large = ImTextureID(large_.Get()); p.glass = ImTextureID(glass_.Get()); }
        return p;
    }

private:
    struct Item { Picture picture; ComPtr<ID3D11ShaderResourceView> thumb; bool asked = false, tried = false; };

    fs::path file(int id) const { return folder_ / (std::to_wstring(id) + L".bmp"); }

    void load(int id, Item& i) {
        const Image p = readBmp(file(id));
        if (!p.w) { std::error_code e; fs::remove(file(id), e); i.picture.problem = "Gambar klip tidak bisa dibuka."; return; }
        const int w = std::max(1, p.w >= p.h ? 192 : 192 * p.w / p.h), h = std::max(1, w * p.h / p.w);
        const auto f = shrink(p, w, h);
        std::vector<uint8_t> mini(f.size());
        for (size_t k = 0; k < f.size(); ++k) mini[k] = uint8_t(std::lround(f[k] * 255));
        i.thumb = gpu_.texture(mini.data(), w, h, DXGI_FORMAT_B8G8R8X8_UNORM, 4);
        i.picture.thumb = ImTextureID(i.thumb.Get());
        i.picture.aspect = float(p.w) / float(p.h);
    }

    Gpu& gpu_;
    JobQueue& queue_;
    fs::path folder_, cli_;
    std::map<int, Item> items_;
    std::unique_ptr<Worker> worker_;
    int reading_ = 0, shown_ = 0;
    ComPtr<ID3D11ShaderResourceView> large_, glass_;
};

struct App {
    HWND window = nullptr;
    HANDLE single = nullptr;
    Gpu gpu;
    std::unique_ptr<JobQueue> queue;
    std::unique_ptr<Gallery> gallery;
    Host host;
    std::unique_ptr<Ui> ui;
    float scale = 1;
    int frames = 3;            // berapa kali lagi layar digambar sebelum diam
    bool quit = false, awake = false;

    App(const fs::path& data, const fs::path& cli) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui_ImplDX11_Init(gpu.device.Get(), gpu.context.Get());
        queue = std::make_unique<JobQueue>(data, cli);
        gallery = std::make_unique<Gallery>(gpu, *queue, data / "gambar", cli);
        host.picture = [this](int id) { return gallery->get(id); };
        ui = std::make_unique<Ui>(*queue, host);
    }
    ~App() {
        ui.reset();
        gallery.reset();
        queue.reset();
        ImGui_ImplDX11_Shutdown();
        if (window) ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        SetThreadExecutionState(ES_CONTINUOUS);
        if (window) DestroyWindow(window);
    }

    void update() {
        if (queue->poll()) frames = std::max(frames, 1);
        if (gallery->poll(ui->selected())) frames = std::max(frames, 2);
        if (const bool work = queue->running() && !queue->paused(); work != awake) {
            awake = work;
            SetThreadExecutionState(awake ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
        }
    }

    void draw() {
        ImGui_ImplDX11_NewFrame();
        if (window) ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ui->draw(scale);
        ImGui::Render();
        const float black[4]{.08f, .09f, .1f, 1};
        gpu.context->OMSetRenderTargets(1, gpu.view.GetAddressOf(), nullptr);
        gpu.context->ClearRenderTargetView(gpu.view.Get(), black);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (gpu.swap) gpu.swap->Present(1, 0);
        frames = std::max(frames - 1, ui->moving() ? 1 : 0);
    }
};

App* app = nullptr;

// Kotak pilih berkas atau folder milik Windows.
std::vector<fs::path> choose(bool folder) {
    std::vector<fs::path> out;
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dialog)))) return out;
    FILEOPENDIALOGOPTIONS o{};
    dialog->GetOptions(&o);
    dialog->SetOptions(o | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST));
    const COMDLG_FILTERSPEC types[]{{L"Video", L"*.mp4;*.mov;*.mkv;*.avi;*.webm;*.m4v;*.ts;*.mts;*.flv;*.wmv"}, {L"Semua berkas", L"*.*"}};
    if (!folder) dialog->SetFileTypes(2, types);
    dialog->SetTitle(folder ? L"Pilih folder hasil" : L"Pilih klip");
    ComPtr<IShellItemArray> items;
    DWORD n = 0;
    if (FAILED(dialog->Show(app->window)) || FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&n))) return out;
    for (DWORD i = 0; i < n; ++i) {
        ComPtr<IShellItem> item;
        PWSTR p = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out.emplace_back(p); CoTaskMemFree(p); }
    }
    return out;
}

void reveal(const fs::path& p) {
    if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(p.c_str())) { SHOpenFolderAndSelectItems(id, 0, nullptr, 0); ILFree(id); return; }
    ShellExecuteW(nullptr, L"open", p.parent_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);  // berkasnya sudah dipindah
}

LRESULT CALLBACK handle(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (!app || !app->ui) return DefWindowProcW(window, message, w, l);
    const int border = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, GetDpiForWindow(window)) + GetSystemMetricsForDpi(SM_CYSIZEFRAME, GetDpiForWindow(window));
    switch (message) {
    case WM_NCCALCSIZE: {  // judul jendela digambar sendiri; tepi kiri, kanan, dan bawah tetap milik Windows
        if (!w) break;
        RECT& r = reinterpret_cast<NCCALCSIZE_PARAMS*>(l)->rgrc[0];
        const LONG top = r.top;
        DefWindowProcW(window, message, w, l);
        r.top = top + (IsZoomed(window) ? border : 0);
        return 0;
    }
    case WM_NCHITTEST: {
        const LRESULT r = DefWindowProcW(window, message, w, l);
        if (r != HTCLIENT) return r;
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(window, &p);
        const auto& places = app->ui->places();
        const auto mini = places.find("jendela.kecil");
        if (mini != places.end() && float(p.x) >= mini->second.x && float(p.y) < mini->second.w) return HTCLIENT;
        if (!IsZoomed(window) && p.y < border / 2) return HTTOP;
        return float(p.y) < 38 * app->scale ? HTCAPTION : HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
        const UINT dpi = GetDpiForWindow(window);
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {MulDiv(960, int(dpi), 96), MulDiv(640, int(dpi), 96)};
        return 0;
    }
    case WM_SIZE:
        app->host.maximized = w == SIZE_MAXIMIZED;
        if (w != SIZE_MINIMIZED) { app->gpu.resize(LOWORD(l), HIWORD(l)); app->frames = 3; app->draw(); }
        return 0;
    case WM_DPICHANGED: {
        const RECT& r = *reinterpret_cast<RECT*>(l);
        app->scale = float(HIWORD(w)) / 96;
        SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_PAINT:
        ValidateRect(window, nullptr);
        app->frames = 3;
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_DROPFILES: {
        const HDROP drop = HDROP(w);
        std::vector<fs::path> files;
        for (UINT i = 0, n = DragQueryFileW(drop, 0xffffffff, nullptr, 0); i < n; ++i) {
            std::wstring p(DragQueryFileW(drop, i, nullptr, 0) + 1, 0);
            DragQueryFileW(drop, i, p.data(), UINT(p.size()));
            p.pop_back();
            files.emplace_back(p);
        }
        DragFinish(drop);
        app->ui->add(files);
        app->frames = 3;
        return 0;
    }
    case WM_COPYDATA: {  // aplikasi dibuka lagi dengan klip; diteruskan ke jendela ini
        const auto& c = *reinterpret_cast<COPYDATASTRUCT*>(l);
        if (c.dwData != 1 || c.cbData % sizeof(wchar_t)) return FALSE;
        std::wstringstream all(std::wstring(static_cast<const wchar_t*>(c.lpData), c.cbData / sizeof(wchar_t)));
        std::vector<fs::path> files;
        for (std::wstring s; std::getline(all, s);) files.emplace_back(s);
        app->ui->add(files);
        app->frames = 3;
        return TRUE;
    }
    case WM_CLOSE:
        app->frames = 3;
        if (app->queue->running()) app->ui->askClose(); else app->quit = true;
        return 0;
    case WM_SYSCOMMAND: if ((w & 0xfff0) == SC_KEYMENU) return 0; break;  // Alt tidak membuka menu yang tidak ada
    default: break;
    }
    if (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST || message >= WM_KEYFIRST && message <= WM_KEYLAST || message == WM_MOUSELEAVE || message == WM_NCMOUSEMOVE || message == WM_SETFOCUS || message == WM_KILLFOCUS)
        app->frames = 3;
    if (ImGui_ImplWin32_WndProcHandler(window, message, w, l)) return 1;
    return DefWindowProcW(window, message, w, l);
}

int run(const fs::path& data, const fs::path& cli, const std::vector<fs::path>& files) {
    std::wstring name = L"YunPloPrem " + fs::absolute(data).wstring();  // satu jendela per folder pengaturan
    std::replace(name.begin(), name.end(), L'\\', L'/');
    struct Mutex { HANDLE h; ~Mutex() { CloseHandle(h); } } mutex{CreateMutexW(nullptr, FALSE, name.c_str())};
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = nullptr;
        for (int i = 0; i < 50 && !(other = FindWindowW(L"YunPloPrem", nullptr)); ++i) Sleep(100);
        if (!other) return 1;
        std::wstring all;
        for (const auto& f : files) all += fs::absolute(f).wstring() + L"\n";
        COPYDATASTRUCT c{1, DWORD(all.size() * sizeof(wchar_t)), all.data()};
        if (!all.empty()) SendMessageW(other, WM_COPYDATA, 0, LPARAM(&c));
        if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
        SetForegroundWindow(other);
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    need(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE), "Membuka COM");
    WNDCLASSEXW c{sizeof c};
    c.lpfnWndProc = handle;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    c.lpszClassName = L"YunPloPrem";
    RegisterClassExW(&c);

    App a(data, cli);
    app = &a;
    const UINT dpi = GetDpiForSystem();
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int w = std::min<int>(MulDiv(1360, int(dpi), 96), work.right - work.left), h = std::min<int>(MulDiv(820, int(dpi), 96), work.bottom - work.top);
    a.window = CreateWindowExW(0, c.lpszClassName, L"YunPloPrem", WS_OVERLAPPEDWINDOW, (work.left + work.right - w) / 2, (work.top + work.bottom - h) / 2, w, h, nullptr, nullptr, c.hInstance, nullptr);
    if (!a.window) throw std::runtime_error("Jendela tidak bisa dibuat.");
    a.scale = float(GetDpiForWindow(a.window)) / 96;
    ImGui_ImplWin32_Init(a.window);
    a.gpu.attach(a.window);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(a.window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    BOOL motion = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0);
    a.host.motion = motion;
    a.host.chooseClips = [&] { if (const auto f = choose(false); !f.empty()) a.ui->add(f); a.frames = 3; };
    a.host.chooseFolder = [&] { const auto f = choose(true); a.frames = 3; return f.empty() ? fs::path() : f.front(); };
    a.host.showInFolder = reveal;
    a.host.minimize = [&] { ShowWindow(a.window, SW_MINIMIZE); };
    a.host.maximize = [&] { PostMessageW(a.window, WM_SYSCOMMAND, IsZoomed(a.window) ? SC_RESTORE : SC_MAXIMIZE, 0); };
    a.host.close = [&] { PostMessageW(a.window, WM_CLOSE, 0, 0); };
    a.host.quit = [&] { a.quit = true; };
    DragAcceptFiles(a.window, TRUE);
    a.ui->add(files);
    SetWindowPos(a.window, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT r;
    GetClientRect(a.window, &r);
    a.gpu.resize(r.right, r.bottom);
    a.draw();
    ShowWindow(a.window, SW_SHOWDEFAULT);

    while (!a.quit) {
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
            if (m.message == WM_QUIT) a.quit = true;
        }
        a.update();
        const bool visible = !IsIconic(a.window);
        if (a.frames > 0 && visible) { a.draw(); continue; }
        // Diam: tidak ada yang digambar sampai ada masukan atau kabar dari mesin.
        const DWORD wait = a.queue->running() || a.gallery->busy() ? 50 : ImGui::GetIO().WantTextInput ? 300 : INFINITE;
        if (MsgWaitForMultipleObjectsEx(0, nullptr, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_TIMEOUT && ImGui::GetIO().WantTextInput) a.frames = std::max(a.frames, 1);
    }
    app = nullptr;
    return 0;
}

// YunPloPrem.exe --uji skrip.txt: menjalankan jendela tanpa menampilkannya. Satu perintah per baris; lihat tests/uji_app.py.
int test(const fs::path& script, const fs::path& data, const fs::path& cli) {
    App a(data, cli);
    ImGuiIO& io = ImGui::GetIO();
    a.host.chooseClips = [] { std::cout << "pilih klip\n"; };
    a.host.chooseFolder = [&] { return data / "hasil pilihan"; };
    a.host.showInFolder = [](const fs::path& p) { std::cout << "buka " << reinterpret_cast<const char*>(p.u8string().c_str()) << "\n"; };
    a.host.minimize = a.host.maximize = [] {};
    a.host.close = [&] { if (a.queue->running()) a.ui->askClose(); else a.quit = true; };
    a.host.quit = [&] { a.quit = true; };
    a.gpu.resize(1600, 900);
    io.ConfigInputTrickleEventQueue = false;

    std::ifstream in(script, std::ios::binary);
    std::string line;
    int number = 0;
    std::deque<std::function<void()>> steps;  // satu langkah per gambar
    std::function<bool()> until;
    Clock::time_point since;
    auto centre = [&](const std::string& n) -> ImVec2 {
        const auto i = a.ui->places().find(n);
        if (i == a.ui->places().end()) throw std::runtime_error("tombol tidak ada: " + n);
        return {(i->second.x + i->second.z) / 2, (i->second.y + i->second.w) / 2};
    };
    auto click = [&](const std::string& n, int button) {
        const ImVec2 p = centre(n);
        steps = {[&io, p] { io.AddMousePosEvent(p.x, p.y); }, [] {}, [&io, button] { io.AddMouseButtonEvent(button, true); }, [&io, button] { io.AddMouseButtonEvent(button, false); }, [] {}, [] {}};
    };
    while (!a.quit) {
        a.update();
        io.DisplaySize = {float(a.gpu.w), float(a.gpu.h)};
        io.DeltaTime = 1.f / 60;
        a.draw();
        a.gpu.context->Flush();
        if (!steps.empty()) { steps.front()(); steps.pop_front(); continue; }
        if (until) {
            if (until()) until = nullptr;
            else if (Clock::now() - since > std::chrono::seconds(90)) throw std::runtime_error(std::format("baris {}: terlalu lama menunggu: {}", number, line));
            else Sleep(5);
            continue;
        }
        if (!std::getline(in, line)) break;
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t space = line.find(' ');
        const std::string verb = line.substr(0, space), rest = space == line.npos ? "" : line.substr(space + 1);
        std::istringstream words(rest);
        since = Clock::now();
        if (verb.empty() || verb[0] == '#') continue;
        if (verb == "klik") click(rest, 0);
        else if (verb == "klik-kanan") click(rest, 1);
        else if (verb == "arahkan") { const ImVec2 p = centre(rest); io.AddMousePosEvent(p.x, p.y); steps = {[] {}, [] {}}; }
        else if (verb == "geser") {
            std::string from, to;
            words >> from >> to;
            const ImVec2 p = centre(from), q = centre(to);
            steps = {[&io, p] { io.AddMousePosEvent(p.x, p.y); }, [&io] { io.AddMouseButtonEvent(0, true); }, [&io, p, q] { io.AddMousePosEvent((p.x + q.x) / 2, (p.y + q.y) / 2); },
                     [&io, q] { io.AddMousePosEvent(q.x, q.y); }, [] {}, [&io] { io.AddMouseButtonEvent(0, false); }, [] {}, [] {}};
        }
        else if (verb == "seret") a.ui->add({pathOf(rest)});
        else if (verb == "tekan") {
            const ImGuiKey k = rest == "Delete" ? ImGuiKey_Delete : rest == "Escape" ? ImGuiKey_Escape : rest == "Enter" ? ImGuiKey_Enter : rest == "Tab" ? ImGuiKey_Tab : ImGuiKey_Space;
            steps = {[&io, k] { io.AddKeyEvent(k, true); }, [&io, k] { io.AddKeyEvent(k, false); }, [] {}, [] {}};
        }
        else if (verb == "isi") {  // seperti ketik, tetapi tanpa Enter
            steps = {[&io] { io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); }, [&io] { io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); },
                     [&io, rest] { io.AddInputCharactersUTF8(rest.c_str()); }, [] {}};
        }
        else if (verb == "ketik") {  // menggantikan isi kotak yang sedang aktif
            steps = {[&io] { io.AddKeyEvent(ImGuiMod_Ctrl, true); io.AddKeyEvent(ImGuiKey_A, true); }, [&io] { io.AddKeyEvent(ImGuiKey_A, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); },
                     [&io, rest] { io.AddInputCharactersUTF8(rest.c_str()); }, [&io] { io.AddKeyEvent(ImGuiKey_Enter, true); }, [&io] { io.AddKeyEvent(ImGuiKey_Enter, false); }, [] {}};
        }
        else if (verb == "ukuran") { int w = 0, h = 0; float s = 1; words >> w >> h >> s; a.gpu.resize(w, h); a.scale = s; steps = {[] {}, [] {}}; }
        else if (verb == "gambar") { for (int i = 0; i < 20; ++i) { a.update(); a.draw(); } a.gpu.save(pathOf(rest)); }
        else if (verb == "detik") until = [&, t = std::stod(rest)] { return std::chrono::duration<double>(Clock::now() - since).count() >= t; };
        else if (verb == "tunggu") {
            auto any = [&](JobState s) { return std::any_of(a.queue->jobs().begin(), a.queue->jobs().end(), [&](const Job& j) { return j.state == s; }); };
            if (rest == "gambar") until = [&] { return !a.gallery->busy(); };
            else if (rest == "maju") until = [&, any] { return any(JobState::Running) && a.queue->framesPerSecond() > 0; };
            else if (rest == "berhenti") until = [&] { return !a.queue->running(); };
            else if (rest == "selesai") until = [&, any] { return any(JobState::Done); };
            else if (rest.starts_with("ada:")) until = [&, n = rest.substr(4)] { return a.ui->places().contains(n); };
            else if (rest.starts_with("tanpa:")) until = [&, n = rest.substr(6)] { return !a.ui->places().contains(n); };
            else throw std::runtime_error("keadaan tidak dikenal: " + rest);
        }
        else if (verb == "tutup") { a.host.close(); steps = {[] {}, [] {}}; }
        else if (verb == "mati") TerminateProcess(GetCurrentProcess(), 9);
        else throw std::runtime_error("perintah tidak dikenal: " + line);
    }
    std::cout << (a.quit ? "ditutup\n" : "skrip selesai\n") << std::flush;
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
#ifdef _DEBUG
    for (const int kind : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) { _CrtSetReportMode(kind, _CRTDBG_MODE_FILE); _CrtSetReportFile(kind, _CRTDBG_FILE_STDOUT); }
    _CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
#endif
    wchar_t self[MAX_PATH * 4];
    GetModuleFileNameW(nullptr, self, DWORD(std::size(self)));
    const fs::path here = fs::path(self).parent_path();
    fs::path data = here / "pengaturan", script;
    std::vector<fs::path> files;
    int n = 0;
    wchar_t** v = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; i < n; ++i) {
        if (!wcscmp(v[i], L"--uji") && i + 1 < n) script = v[++i];
        else if (!wcscmp(v[i], L"--data") && i + 1 < n) data = v[++i];
        else files.emplace_back(v[i]);
    }
    LocalFree(v);
    try {
        return script.empty() ? run(data, here / "yunploprem-cli.exe", files) : test(script, data, here / "yunploprem-cli.exe");
    } catch (const std::exception& e) {
        app = nullptr;
        if (!script.empty()) { std::cout << "GAGAL " << e.what() << "\n" << std::flush; return 1; }
        const int m = MultiByteToWideChar(CP_UTF8, 0, e.what(), -1, nullptr, 0);
        std::wstring text(size_t(m), 0);
        MultiByteToWideChar(CP_UTF8, 0, e.what(), -1, text.data(), m);
        MessageBoxW(nullptr, text.c_str(), L"YunPloPrem", MB_OK | MB_ICONERROR);
        return 1;
    }
}
