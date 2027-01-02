#include "app_runtime.h"
#include "apps_registry.h"
#include "canvas.h"
#include "emergency_font.h"
#include "fhs_paths.h"
#include "font_renderer.h"
#include "memo_slip.h"
#include "mount_table.h"
#include "record_store.h"
#include "telemetry.h"
#include "weather_cache.h"

#if defined(FIRMWARE_TARGET_NATIVE)
#if defined(INKSLIP_INKAPP_GET)
#include "net/sim_inkapp_get.h"
#include <optional>
#endif
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <conio.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/types.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {

class SimMemBackend final : public core::IVfsBackend {
public:
    static constexpr size_t kMaxNodes = 24;
    static constexpr size_t kMaxBytes = 4096;

    // Borrow the CLI's read-only file for the run. Keep the usual 4 KiB
    // in-memory node limit for simulated writes, including replacements.
    bool seedFile(const char* path, std::FILE* input) {
        if (!input || std::fseek(input, 0, SEEK_END) != 0) return false;
        const long size = std::ftell(input);
        if (size < 0 || static_cast<unsigned long>(size) > UINT32_MAX) return false;
        const int i = alloc();
        if (i < 0 || find(path) >= 0 || std::strlen(path) >= sizeof(nodes_[i].path)) return false;
        std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", path);
        nodes_[i].used = true;
        nodes_[i].size = static_cast<uint32_t>(size);
        nodes_[i].input = input;
        return true;
    }

    bool isMounted() const override { return true; }
    bool isReadOnly() const override { return false; }
    core::VfsStat stat(const char* p) const override {
        if (std::strcmp(p, "/") == 0) return {0u, true, true, false};
        const int i = find(p);
        return i < 0 ? core::VfsStat{} : core::VfsStat{nodes_[i].size, true, nodes_[i].isDir, false};
    }
    size_t readAt(const char* p, uint32_t off, uint8_t* dst, size_t len) const override {
        const int i = find(p);
        if (i < 0 || nodes_[i].isDir || off >= nodes_[i].size) return 0u;
        const size_t avail = nodes_[i].size - off;
        const size_t n = len < avail ? len : avail;
        if (std::FILE* input = nodes_[i].input) {
            if (std::fseek(input, static_cast<long>(off), SEEK_SET) != 0) return 0u;
            return std::fread(dst, 1, n, input);
        }
        std::memcpy(dst, nodes_[i].data + off, n);
        return n;
    }
    bool writeAll(const char* p, const uint8_t* d, size_t n) override {
        if (n > kMaxBytes) return false;
        int i = find(p);
        if (i < 0) {
            i = alloc();
            if (i < 0) return false;
            std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", p);
        }
        nodes_[i].used = true;
        nodes_[i].isDir = false;
        nodes_[i].input = nullptr;
        nodes_[i].size = static_cast<uint32_t>(n);
        if (n > 0u) std::memcpy(nodes_[i].data, d, n);
        return true;
    }
    bool writeNew(const char* p, const uint8_t* data, size_t len) override {
        return find(p) < 0 && writeAll(p, data, len);
    }
    core::IStreamWriter* openWriteStream(const char* p) override {
        w_.begin(this, p);
        return &w_;
    }
    bool mkdir(const char* p) override {
        const int found = find(p);
        if (found >= 0) return nodes_[found].isDir;
        const int i = alloc();
        if (i < 0) return false;
        nodes_[i].used = true;
        nodes_[i].isDir = true;
        std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", p);
        return true;
    }
    bool remove(const char* p) override {
        const int i = find(p);
        if (i < 0) return false;
        nodes_[i] = {};
        return true;
    }
    bool rename(const char* a, const char* b) override {
        const int i = find(a);
        if (i < 0) return false;
        const int d = find(b);
        if (d >= 0 && d != i) nodes_[d] = {};
        std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", b);
        return true;
    }
    size_t listDir(const char* dir, core::VfsDirEntry* out, size_t maxOut) const override {
        const size_t dl = std::strlen(dir);
        const bool isRoot = (dl == 1u && dir[0] == '/');
        size_t cnt = 0;
        for (size_t i = 0; i < kMaxNodes && cnt < maxOut; ++i) {
            if (!nodes_[i].used) continue;
            const char* p = nodes_[i].path;
            const char* child = nullptr;
            if (isRoot) {
                if (p[0] != '/' || p[1] == '\0') continue;
                child = p + 1;
            } else {
                if (std::strncmp(p, dir, dl) != 0 || p[dl] != '/') continue;
                child = p + dl + 1;
            }
            if (std::strchr(child, '/') != nullptr) continue;
            out[cnt] = {};
            std::snprintf(out[cnt].name, sizeof(out[cnt].name), "%s", child);
            out[cnt].size = nodes_[i].size;
            out[cnt].isDir = nodes_[i].isDir;
            ++cnt;
        }
        return cnt;
    }
    size_t listDirStream(const char* dir, core::DirEntryVisitor visitor, void* user,
                         size_t maxOut) const override {
        if (!visitor || maxOut == 0u) return 0u;
        const size_t dl = std::strlen(dir);
        const bool isRoot = (dl == 1u && dir[0] == '/');
        size_t cnt = 0;
        for (size_t i = 0; i < kMaxNodes && cnt < maxOut; ++i) {
            if (!nodes_[i].used) continue;
            const char* p = nodes_[i].path;
            const char* child = nullptr;
            if (isRoot) {
                if (p[0] != '/' || p[1] == '\0') continue;
                child = p + 1;
            } else {
                if (std::strncmp(p, dir, dl) != 0 || p[dl] != '/') continue;
                child = p + dl + 1;
            }
            if (std::strchr(child, '/') != nullptr) continue;
            ++cnt;
            if (!visitor(user, child, nodes_[i].size, nodes_[i].isDir, false)) break;
        }
        return cnt;
    }
    core::StorageStats storageStats() const override { return {kMaxNodes * kMaxBytes, 0u, true, false}; }

private:
    struct Node {
        std::FILE* input = nullptr;
        bool used = false;
        bool isDir = false;
        uint32_t size = 0;
        char path[vfs::MountTable::kMaxPathLen]{};
        uint8_t data[kMaxBytes]{};
    };
    class Writer final : public core::IStreamWriter {
    public:
        void begin(SimMemBackend* o, const char* p) {
            o_ = o;
            len_ = 0;
            active_ = true;
            std::snprintf(path_, sizeof(path_), "%s", p);
        }
        bool write(const uint8_t* d, size_t n) override {
            if (!active_ || len_ + n > kMaxBytes) return false;
            std::memcpy(buf_ + len_, d, n);
            len_ += n;
            return true;
        }
        bool commit() override {
            if (!active_ || !o_) return false;
            active_ = false;
            return o_->writeAll(path_, buf_, len_);
        }
        void abort() override { active_ = false; }
    private:
        SimMemBackend* o_ = nullptr;
        char path_[vfs::MountTable::kMaxPathLen]{};
        uint8_t buf_[kMaxBytes]{};
        size_t len_ = 0;
        bool active_ = false;
    };
    int find(const char* p) const {
        for (size_t i = 0; i < kMaxNodes; ++i) {
            if (nodes_[i].used && std::strcmp(nodes_[i].path, p) == 0) return static_cast<int>(i);
        }
        return -1;
    }
    int alloc() const {
        for (size_t i = 0; i < kMaxNodes; ++i) {
            if (!nodes_[i].used) return static_cast<int>(i);
        }
        return -1;
    }
    Node nodes_[kMaxNodes]{};
    Writer w_{};
};

class SimPanel final : public core::IPanel {
public:
    bool init() override { return true; }
    bool flush(const uint8_t*, uint16_t, uint16_t, bool, core::RefreshMode mode, core::Rect dirty) override {
        ++flushes;
        lastMode = mode;
        lastDirty = dirty;
        return true;
    }
    void setInverted(bool inv) override { inverted = inv; }
    void setFlipped(bool f) override { flipped = f; }
    void powerOff() override {}
    core::Status hibernate() override { return core::Status::Ok(); }
    uint32_t flushes = 0;
    core::RefreshMode lastMode = core::RefreshMode::kNone;
    core::Rect lastDirty{};
    bool inverted = false;
    bool flipped = false;
};

// The live simulator deliberately keeps input semantic. The same Action values
// reach AppRuntime here as reach it through InputDriver on an embedded target.
class LiveActionQueue {
public:
    static constexpr size_t kCapacity = 32u;

    void push(core::Action action) {
        if (action == core::Action::kNone || count_ >= kCapacity) return;
        actions_[tail_] = action;
        tail_ = (tail_ + 1u) % kCapacity;
        ++count_;
    }

    bool pop(core::Action& action) {
        if (count_ == 0u) return false;
        action = actions_[head_];
        head_ = (head_ + 1u) % kCapacity;
        --count_;
        return true;
    }

private:
    core::Action actions_[kCapacity]{};
    size_t head_ = 0u;
    size_t tail_ = 0u;
    size_t count_ = 0u;
};

class TerminalLiveSurface final {
public:
    ~TerminalLiveSurface() { close(); }

    bool open(uint16_t width, uint16_t height, uint8_t) {
        width_ = width;
        height_ = height;
#if defined(_WIN32)
        if (!_isatty(_fileno(stdin)) || !_isatty(_fileno(stdout))) return false;
#else
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return false;
        if (tcgetattr(STDIN_FILENO, &savedTermios_) != 0) return false;
        termios raw = savedTermios_;
        raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) return false;
        savedFlags_ = fcntl(STDIN_FILENO, F_GETFL, 0);
        if (savedFlags_ >= 0) (void)fcntl(STDIN_FILENO, F_SETFL, savedFlags_ | O_NONBLOCK);
#endif
        active_ = true;
        std::fputs("\x1b[2J\x1b[H\x1b[?25l", stdout);
        std::fflush(stdout);
        return true;
    }

    void close() {
        if (!active_) return;
#if !defined(_WIN32)
        (void)tcsetattr(STDIN_FILENO, TCSANOW, &savedTermios_);
        if (savedFlags_ >= 0) (void)fcntl(STDIN_FILENO, F_SETFL, savedFlags_);
#endif
        std::fputs("\x1b[?25h\x1b[0m\n", stdout);
        std::fflush(stdout);
        active_ = false;
    }

    void pump() {
#if defined(_WIN32)
        while (_kbhit() != 0) {
            const int first = _getch();
            if (first == 0 || first == 224) {
                const int second = _getch();
                switch (second) {
                    case 72: queue_.push(core::Action::kPrev); break;  // Up
                    case 80: queue_.push(core::Action::kNext); break;  // Down
                    case 75: queue_.push(core::Action::kPrev); break;  // Left
                    case 77: queue_.push(core::Action::kNext); break;  // Right
                    default: break;
                }
            } else {
                acceptAscii(static_cast<char>(first));
            }
        }
#else
        char c = 0;
        while (read(STDIN_FILENO, &c, 1) == 1) {
            if (c == '\x1b') {
                char sequence[2]{};
                if (read(STDIN_FILENO, sequence, sizeof(sequence)) == 2 && sequence[0] == '[') {
                    switch (sequence[1]) {
                        case 'A': queue_.push(core::Action::kPrev); break;
                        case 'B': queue_.push(core::Action::kNext); break;
                        case 'D': queue_.push(core::Action::kPrev); break;
                        case 'C': queue_.push(core::Action::kNext); break;
                        default: break;
                    }
                } else {
                    queue_.push(core::Action::kBack);
                }
            } else {
                acceptAscii(c);
            }
        }
#endif
    }

    bool nextAction(core::Action& action) { return queue_.pop(action); }
    bool closed() const { return closed_; }
    void present(const gfx::Canvas& canvas) {
        const uint16_t w = canvas.width();
        const uint16_t h = canvas.height();
        const bool resized = (w != width_ || h != height_);
        width_ = w;
        height_ = h;
        const uint16_t outW = static_cast<uint16_t>((width_ + 1u) / 2u);
        const uint16_t outH = static_cast<uint16_t>((height_ + 1u) / 2u);
        std::fputs(resized ? "\x1b[2J\x1b[H" : "\x1b[H", stdout);
        for (uint16_t y = 0; y < outH; ++y) {
            for (uint16_t x = 0; x < outW; ++x) {
                bool ink = false;
                for (uint16_t py = y * 2u; py < height_ && py < y * 2u + 2u; ++py) {
                    for (uint16_t px = x * 2u; px < width_ && px < x * 2u + 2u; ++px) {
                        ink = ink || !canvas.getPixel(static_cast<int16_t>(px), static_cast<int16_t>(py));
                    }
                }
                std::fputc(ink ? '#' : ' ', stdout);
            }
            std::fputc('\n', stdout);
        }
        std::fprintf(stdout, "Keys: arrows/WASD move  Enter/Space confirm  Esc/B back  H home  Q quit\n");
        std::fflush(stdout);
    }

private:
    void acceptAscii(char c) {
        switch (c) {
            case 'q': case 'Q': closed_ = true; break;
            case 'w': case 'W': case 'k': case 'K': queue_.push(core::Action::kPrev); break;
            case 's': case 'S': case 'j': case 'J': queue_.push(core::Action::kNext); break;
            case 'a': case 'A': queue_.push(core::Action::kPrev); break;
            case 'd': case 'D': case 'l': case 'L': queue_.push(core::Action::kNext); break;
            case 'h': case 'H': queue_.push(core::Action::kHome); break;
            case '\r': case '\n': case ' ': queue_.push(core::Action::kConfirm); break;
            case 'b': case 'B': case '\b': queue_.push(core::Action::kBack); break;
            default: break;
        }
    }

    uint16_t width_ = 0;
    uint16_t height_ = 0;
    bool active_ = false;
    bool closed_ = false;
    LiveActionQueue queue_{};
#if !defined(_WIN32)
    termios savedTermios_{};
    int savedFlags_ = -1;
#endif
};

#if defined(_WIN32)
class GdiLiveSurface final {
public:
    ~GdiLiveSurface() {
        if (window_) DestroyWindow(window_);
        window_ = nullptr;
        if (gdiModule_) FreeLibrary(gdiModule_);
        gdiModule_ = nullptr;
        if (instance_ == this) instance_ = nullptr;
    }

    bool open(uint16_t width, uint16_t height, uint8_t scale) {
        width_ = width;
        height_ = height;
        scale_ = scale == 0u ? 1u : scale;
        instance_ = this;

        HINSTANCE module = GetModuleHandleA(nullptr);
        WNDCLASSA wc{};
        wc.hInstance = module;
        wc.lpfnWndProc = &GdiLiveSurface::windowProc;
        wc.lpszClassName = "InkSlipNativeSimulator";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        if (RegisterClassA(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            instance_ = nullptr;
            return false;
        }

        gdiModule_ = LoadLibraryA("gdi32.dll");
        if (!gdiModule_) {
            instance_ = nullptr;
            return false;
        }
        const FARPROC stretchProc = GetProcAddress(gdiModule_, "StretchDIBits");
        static_assert(sizeof(stretchProc) == sizeof(stretchDibBits_),
                      "Windows function pointers must have the same size");
        std::memcpy(&stretchDibBits_, &stretchProc, sizeof(stretchDibBits_));
        if (!stretchDibBits_) {
            FreeLibrary(gdiModule_);
            gdiModule_ = nullptr;
            instance_ = nullptr;
            return false;
        }

        RECT wanted{0, 0, static_cast<LONG>(width_) * scale_, static_cast<LONG>(height_) * scale_};
        AdjustWindowRect(&wanted, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
        window_ = CreateWindowExA(0, wc.lpszClassName,
                                  "InkSlip firmware simulator",
                                  WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                  CW_USEDEFAULT, CW_USEDEFAULT,
                                  wanted.right - wanted.left, wanted.bottom - wanted.top,
                                  nullptr, nullptr, module, this);
        if (!window_) {
            instance_ = nullptr;
            return false;
        }
        ShowWindow(window_, SW_SHOW);
        UpdateWindow(window_);
        return true;
    }

    void pump() {
        MSG msg{};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE) != 0) {
            if (msg.message == WM_QUIT) closed_ = true;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    bool nextAction(core::Action& action) { return queue_.pop(action); }
    bool closed() const { return closed_; }

    void present(const gfx::Canvas& canvas) {
        const uint16_t w = canvas.width();
        const uint16_t h = canvas.height();
        if (static_cast<size_t>(w) * h > kMaxPixels) return;
        const bool resized = (w != width_ || h != height_);
        width_ = w;
        height_ = h;
        for (uint16_t y = 0; y < h; ++y) {
            for (uint16_t x = 0; x < w; ++x) {
                pixels_[static_cast<size_t>(y) * w + x] =
                    canvas.getPixel(static_cast<int16_t>(x), static_cast<int16_t>(y))
                        ? 0x00FFFFFFu : 0x00000000u;
            }
        }
        if (resized && window_) {
            RECT wanted{0, 0, static_cast<LONG>(width_) * scale_,
                        static_cast<LONG>(height_) * scale_};
            AdjustWindowRect(&wanted, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
            SetWindowPos(window_, nullptr, 0, 0, wanted.right - wanted.left,
                         wanted.bottom - wanted.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (window_) InvalidateRect(window_, nullptr, FALSE);
    }

private:
    static constexpr size_t kMaxPixels = 400u * 300u;
    using StretchDibBitsFn = int (WINAPI*)(HDC, int, int, int, int, int, int, int, int,
                                           const VOID*, const BITMAPINFO*, UINT, DWORD);

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        GdiLiveSurface* self = reinterpret_cast<GdiLiveSurface*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTA*>(lParam);
            self = static_cast<GdiLiveSurface*>(create->lpCreateParams);
            SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        return self ? self->handleMessage(hwnd, message, wParam, lParam)
                    : DefWindowProcA(hwnd, message, wParam, lParam);
    }

    LRESULT handleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        switch (message) {
            case WM_ERASEBKGND:
                return 1;
            case WM_CLOSE:
                closed_ = true;
                DestroyWindow(hwnd);
                window_ = nullptr;
                return 0;
            case WM_DESTROY:
                closed_ = true;
                PostQuitMessage(0);
                return 0;
            case WM_KEYDOWN:
                acceptKey(wParam);
                return 0;
            case WM_PAINT: {
                PAINTSTRUCT paint{};
                HDC dc = BeginPaint(hwnd, &paint);
                RECT client{};
                GetClientRect(hwnd, &client);
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = static_cast<LONG>(width_);
                info.bmiHeader.biHeight = -static_cast<LONG>(height_);
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                info.bmiHeader.biCompression = BI_RGB;
                stretchDibBits_(dc, 0, 0, client.right, client.bottom, 0, 0,
                               width_, height_, pixels_, &info, DIB_RGB_COLORS, SRCCOPY);
                EndPaint(hwnd, &paint);
                return 0;
            }
            default:
                break;
        }
        return DefWindowProcA(hwnd, message, wParam, lParam);
    }

    void acceptKey(WPARAM key) {
        switch (key) {
            case VK_UP: case VK_LEFT: queue_.push(core::Action::kPrev); break;
            case VK_DOWN: case VK_RIGHT: queue_.push(core::Action::kNext); break;
            case VK_RETURN: case VK_SPACE: queue_.push(core::Action::kConfirm); break;
            case VK_ESCAPE: case VK_BACK: queue_.push(core::Action::kBack); break;
            case VK_HOME: queue_.push(core::Action::kHome); break;
            case 'Q': closed_ = true; if (window_) DestroyWindow(window_); break;
            default: break;
        }
    }

    static GdiLiveSurface* instance_;
    HWND window_ = nullptr;
    uint16_t width_ = 0;
    uint16_t height_ = 0;
    uint8_t scale_ = 1;
    bool closed_ = false;
    LiveActionQueue queue_{};
    uint32_t pixels_[kMaxPixels]{};
    HMODULE gdiModule_ = nullptr;
    StretchDibBitsFn stretchDibBits_ = nullptr;
};

GdiLiveSurface* GdiLiveSurface::instance_ = nullptr;
#endif

extern runtime::AppRuntime gSimRuntime;

template <typename Surface>
void runLiveLoop(Surface& surface, gfx::Canvas& canvas, gfx::FontRenderer& font, SimPanel& panel,
                 uint32_t& nowMs, uint8_t fps) {
    const uint32_t frameMs = fps == 0u ? 33u : (1000u / fps);
    const uint32_t simStartMs = nowMs;
    const uint64_t baseUtcSeconds = gSimRuntime.state().utcSeconds;
    const auto started = std::chrono::steady_clock::now();
    surface.present(canvas);

    while (!surface.closed()) {
        const auto current = std::chrono::steady_clock::now();
        const uint64_t elapsed = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(current - started).count());
        nowMs = simStartMs + static_cast<uint32_t>(elapsed);

        surface.pump();
        core::Action action = core::Action::kNone;
        bool hadAction = false;
        while (surface.nextAction(action)) {
            hadAction = true;
            gSimRuntime.dispatchEvent(core::Event::makeAction(action, nowMs));
        }

        auto& state = gSimRuntime.mutableState();
        const uint64_t liveUtc = baseUtcSeconds + elapsed / 1000u;
        if (state.utcSeconds != liveUtc) state.utcSeconds = liveUtc;
        gSimRuntime.tick(nowMs);
        const core::RefreshMode mode = gSimRuntime.render(canvas, font, panel);
        if (mode != core::RefreshMode::kNone || hadAction) surface.present(canvas);

        std::this_thread::sleep_for(std::chrono::milliseconds(frameMs));
    }
}

bool writePbm(const char* path, const gfx::Canvas& canvas) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const uint16_t w = canvas.width();
    const uint16_t h = canvas.height();
    std::fprintf(f, "P4\n%u %u\n", static_cast<unsigned>(w), static_cast<unsigned>(h));
    const uint16_t rb = static_cast<uint16_t>((w + 7u) / 8u);
    uint8_t row[64]{};
    for (uint16_t y = 0; y < h; ++y) {
        std::memset(row, 0, rb);
        for (uint16_t x = 0; x < w; ++x) {
            if (canvas.getPixel(static_cast<int16_t>(x), static_cast<int16_t>(y))) {
                row[x >> 3] |= static_cast<uint8_t>(0x80u >> (x & 7u));
            }
        }
        std::fwrite(row, 1, rb, f);
    }
    std::fclose(f);
    return true;
}

SimMemBackend gSimFlash;
gfx::StaticFramebuffer<400, 300> gSimFb;
vfs::MountTable gSimVfs;
#if defined(INKSLIP_INKAPP_GET)
std::optional<net::SimInkappGet> gSimGet; // Must outlive the runtime's active Files workspace.
#endif
runtime::AppRuntime gSimRuntime;
gfx::EmergencyFont gSimFont;

gfx::FontRenderer makeSimFont() {
    const gfx::IFontSource* ui = gSimRuntime.uiFontSource();
    return gfx::FontRenderer(ui ? ui : static_cast<const gfx::IFontSource*>(&gSimFont), &gSimFont);
}

}  // namespace

int main(int argc, char** argv) {
    uint16_t vpW = 296, vpH = 128;
    const char* script = "";
    const char* outPbm = "sim_preview.pbm";
    const char* rssPath = nullptr;
    const char* programPath = nullptr;
    const char* assetPath = nullptr;
#if defined(INKSLIP_INKAPP_GET)
    const char* getOrigin = nullptr;
#endif
    const char* imagePath = nullptr;
    const char* previewPath = nullptr;
    bool live = false;
    uint8_t liveScale = 0u;
    uint8_t liveFps = 30u;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0) {
            std::printf("Usage: native_sim [--viewport WxH] [--inkapp file [--inkapp-asset file]] [--script actions] [--out file.pbm]\n"
                        "       native_sim --live [--scale N] [--fps N] [--script actions]\n");
#if defined(INKSLIP_INKAPP_GET)
            std::printf("       --live --inkapp file --inkapp-get ORIGIN (requires interactive approval)\n");
#endif
            std::printf("Live keys: arrows/WASD move, Enter/Space confirm, Esc/B back, H home, Q quit\n");
            return 0;
        } else if (std::strcmp(argv[i], "--live") == 0) {
            live = true;
        } else if (std::strcmp(argv[i], "--viewport") == 0 && i + 1 < argc) {
            unsigned w = 0, h = 0;
            if (std::sscanf(argv[++i], "%ux%u", &w, &h) == 2 && w >= 128 && w <= 400 && h >= 128 && h <= 300) {
                vpW = static_cast<uint16_t>(w);
                vpH = static_cast<uint16_t>(h);
            }
        } else if (std::strcmp(argv[i], "--script") == 0 && i + 1 < argc) {
            script = argv[++i];
        } else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            outPbm = argv[++i];
        } else if (std::strcmp(argv[i], "--inkapp") == 0) {
            if (programPath || i + 1 >= argc) return 2;
            programPath = argv[++i];
        } else if (std::strcmp(argv[i], "--inkapp-asset") == 0) {
            if (assetPath || i + 1 >= argc) return 2;
            assetPath = argv[++i];
#if defined(INKSLIP_INKAPP_GET)
        } else if (std::strcmp(argv[i], "--inkapp-get") == 0) {
            if (getOrigin || i + 1 >= argc) return 2;
            getOrigin = argv[++i];
#endif
        } else if (std::strcmp(argv[i], "--rss") == 0) {
            if (rssPath || i + 1 >= argc) return 2;
            rssPath = argv[++i];
        } else if (std::strcmp(argv[i], "--bmp") == 0 || std::strcmp(argv[i], "--jpeg") == 0) {
            if (imagePath || i + 1 >= argc) return 2;
            previewPath = std::strcmp(argv[i], "--bmp") == 0 ? "/books/preview.bmp" : "/books/preview.jpg";
            imagePath = argv[++i];
        } else if (std::strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            const unsigned scale = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
            if (scale >= 1u && scale <= 8u) liveScale = static_cast<uint8_t>(scale);
        } else if (std::strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
            const unsigned fps = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
            if (fps >= 1u && fps <= 120u) liveFps = static_cast<uint8_t>(fps);
        }
    }

    gSimVfs.mount("/", &gSimFlash, false);
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> image(
        imagePath ? std::fopen(imagePath, "rb") : nullptr, &std::fclose);
    if (imagePath && !gSimFlash.seedFile(previewPath, image.get())) {
        std::fprintf(stderr, "Cannot read image input %s\n", imagePath);
        return 2;
    }
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> rssFile(
        rssPath ? std::fopen(rssPath, "rb") : nullptr, &std::fclose);
    if (rssPath) {
        char path[24];
        services::rssCachePath(0, path);
        if (!gSimFlash.seedFile(path, rssFile.get())) return 2;
        char url[services::RssConfig::kMaxUrl + 1];
        const size_t n = gSimVfs.readAt(path, 0, reinterpret_cast<uint8_t*>(url), sizeof(url));
        if (!std::memchr(url, 0, n)) return 2;
        services::RssConfig cfg{};
        std::strcpy(cfg.relay, "http://relay.invalid/");
        std::snprintf(cfg.feeds, sizeof(cfg.feeds), "InkSlip Daily|%s", url);
        if (!cfg.save(gSimVfs)) return 2;
    }
    const char* demoBook =
        "Chapter 1 Welcome\n"
        "InkSlip v2 runs the exact same AppRuntime on ESP8266, ESP32, and native_sim.\n"
        "Every Screen and UIKit widget adapts cleanly to 296x128 and 400x300 viewports.\n"
        "Chapter 2 Zero-Heap Design\n"
        "Single-frame Canvas, 4-layer Compositor, and WorkArena keep RAM predictable.\n";
    gSimVfs.writeAll("/books/welcome.txt",
                     reinterpret_cast<const uint8_t*>(demoBook), std::strlen(demoBook));

    auto wsnap = services::WeatherSnapshot::empty();
    wsnap.updatedUtcSec = telemetry::DateTime{2026, 12, 21, 13, 15, 0}.seconds();
    wsnap.tempTenths = 225;
    wsnap.minTenths = 170;
    wsnap.maxTenths = 250;
    wsnap.humidityPct = 55;
    wsnap.windScale = 3;
    wsnap.condCode = static_cast<uint8_t>(services::WeatherCondCode::kClear);
    wsnap.forecastCount = 3;
    std::snprintf(wsnap.city, sizeof(wsnap.city), "Shanghai");
    std::snprintf(wsnap.condition, sizeof(wsnap.condition), "Clear");
    wsnap.dayLabelSlots[0] = static_cast<uint8_t>(services::WeatherDaySlot::kToday);
    wsnap.dayCondCodes[0] = static_cast<uint8_t>(services::WeatherCondCode::kClear);
    wsnap.dayPopPct[0] = 0;
    wsnap.days[0].lowC = 17;
    wsnap.days[0].highC = 25;
    wsnap.dayLabelSlots[1] = static_cast<uint8_t>(services::WeatherDaySlot::kTomorrow);
    wsnap.dayCondCodes[1] = static_cast<uint8_t>(services::WeatherCondCode::kCloudy);
    wsnap.dayPopPct[1] = 20;
    wsnap.days[1].lowC = 16;
    wsnap.days[1].highC = 24;
    wsnap.dayLabelSlots[2] = static_cast<uint8_t>(services::WeatherDaySlot::kDay3);
    wsnap.dayCondCodes[2] = static_cast<uint8_t>(services::WeatherCondCode::kRain);
    wsnap.dayPopPct[2] = 80;
    wsnap.days[2].lowC = 15;
    wsnap.days[2].highC = 22;
    vfs::VfsRecordStore weatherRec(gSimVfs, vfs::kWeatherStatePath);
    services::WeatherStore::save(weatherRec, wsnap);

    runtime::RuntimeHooks hooks;
#if defined(INKSLIP_INKAPP_GET)
    if (getOrigin) {
        auto& get = gSimGet.emplace(getOrigin);
        if (!programPath || !live || *script || vpW < 296 || !get.available()) {
            std::fprintf(stderr, "GET requires --live --inkapp, no script, width >= 296, a short HTTP(S) origin and async TLS libcurl\n");
            return 2;
        }
        hooks.inkappGet = &get;
    }
#endif
    gSimRuntime.init(&gSimVfs, core::kCapWifi | core::kCapRtc | core::kCapTempHumi | core::kCapSd, hooks);
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> programFile(
        programPath ? std::fopen(programPath, "rb") : nullptr, &std::fclose);
    if (assetPath && !programPath) return 2;
    std::unique_ptr<std::FILE, int (*)(std::FILE*)> assetFile(
        assetPath ? std::fopen(assetPath, "rb") : nullptr, &std::fclose);
    if (programPath) {
        static SimMemBackend card;
        // Expose only an explicitly selected file, never a host directory tree.
        if (assetPath) {
            const char* name = assetPath;
            for (const char* p = assetPath; *p; ++p) if (*p == '/' || *p == '\\') name = p + 1;
            char path[vfs::MountTable::kMaxPathLen];
            if (!vfs::joinPath("/demo.assets", name, path, sizeof(path)) || !card.mkdir("/demo.assets") ||
                !card.seedFile(path, assetFile.get())) {
                std::fprintf(stderr, "Cannot mount program asset\n");
                return 2;
            }
        }
        if (!card.seedFile("/demo.inkapp", programFile.get()) || !gSimVfs.mount("/mnt/mmcblk0p1", &card, true)) {
            std::fprintf(stderr, "Cannot mount program input %s\n", programPath);
            return 2;
        }
        // Directory mode enumerates VFS mounts without a physical partition table.
        gSimRuntime.config().fileManagerMode = static_cast<uint8_t>(services::FileManagerMode::kDirectory);
    }
    apps::registerAllApps(gSimRuntime);
    runtime::BoardInfo simBoard;
    simBoard.boardName = "native_sim";
    simBoard.mcuName = "Host CPU";
    simBoard.panelDriver = "IL3820";
    simBoard.buildTime = "Dec 26 2026 12:00";
    simBoard.flashBytes = 4u * 1024u * 1024u;
    simBoard.flashSpeedHz = 80u * 1000u * 1000u;
    simBoard.cpuFreqMhz = 160u;
    simBoard.panelWidth = static_cast<uint16_t>(vpW);
    simBoard.panelHeight = static_cast<uint16_t>(vpH);
    simBoard.panelPhysWidth = static_cast<uint16_t>(vpH);
    simBoard.panelPhysHeight = static_cast<uint16_t>(vpW);
    simBoard.hwFeatures = runtime::kHwSdSlot | runtime::kHwRtc | runtime::kHwTempHumi | runtime::kHwBatteryAdc;
    gSimRuntime.setBoardInfo(simBoard);

    auto& st = gSimRuntime.mutableState();
    st.timeValid = true;
    st.utcSeconds = telemetry::DateTime{2026, 12, 21, 13, 25, 0}.seconds();
    st.batteryValid = true;
    st.batteryPct = 86;
    st.indoorValid = true;
    st.indoorTempC = 23.4f;
    st.indoorHumiPct = 48.0f;
    st.indoorRange.observe(1u, 21.6f, 50.0f);
    st.indoorRange.observe(1u, st.indoorTempC, st.indoorHumiPct);
    gSimRuntime.config().utcOffsetMinutes = 480;

    gfx::Canvas canvas(gSimFb.bytes, vpW, vpH);
    canvas.clear(true);
    gfx::FontRenderer font = makeSimFont();
    SimPanel panel;

    uint32_t nowMs = 1000u;
    gSimRuntime.start(canvas.bounds(), nowMs);
    gSimRuntime.render(canvas, font, panel);

    // Execute scripted semantic actions (comma-separated).
    const char* p = script;
    while (p && *p) {
        const char* comma = std::strchr(p, ',');
        const size_t len = comma ? static_cast<size_t>(comma - p) : std::strlen(p);
        char tok[32]{};
        if (len > 0u && len < sizeof(tok)) {
            std::memcpy(tok, p, len);
            nowMs += 250u;
            if (std::strcmp(tok, "next") == 0) {
                gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kNext, nowMs));
            } else if (std::strcmp(tok, "prev") == 0) {
                gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kPrev, nowMs));
            } else if (std::strcmp(tok, "confirm") == 0) {
                gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, nowMs));
            } else if (std::strcmp(tok, "back") == 0) {
                gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kBack, nowMs));
            } else if (std::strcmp(tok, "home") == 0) {
                gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kHome, nowMs));
            } else if (std::strcmp(tok, "wait") == 0) {
                const unsigned limit = previewPath && vfs::hasExtensionIgnoreCase(previewPath, ".jpg")
                                           ? gfx::JpegPreview::kMaxMcus : 512u;
                for (unsigned i = 0; i < limit && gSimRuntime.tasks().hasPendingWork(); ++i) {
                    gSimRuntime.tick(++nowMs);
                }
                if (gSimRuntime.tasks().hasPendingWork()) {
                    std::fprintf(stderr, "Tasks still active after %u ticks\n", limit);
                    return 2;
                }
            } else if (std::strcmp(tok, "app:clock") == 0) {
                gSimRuntime.commands().push(core::Command::pushApp(core::AppId::kClock));
                gSimRuntime.processCommands();
            } else if (std::strcmp(tok, "app:weather") == 0) {
                gSimRuntime.commands().push(core::Command::pushApp(core::AppId::kWeather));
                gSimRuntime.processCommands();
            } else if (std::strcmp(tok, "app:transfer") == 0) {
                gSimRuntime.commands().push(core::Command::pushApp(core::AppId::kTransfer));
                gSimRuntime.processCommands();
            } else if (std::strcmp(tok, "app:settings") == 0) {
                gSimRuntime.commands().push(core::Command::pushApp(core::AppId::kSettings));
                gSimRuntime.processCommands();
            } else if (std::strcmp(tok, "settings:hw") == 0 || std::strcmp(tok, "settings:sw") == 0) {
                const int itemIndex = std::strcmp(tok, "settings:hw") == 0 ? 11 : 12;
                gSimRuntime.commands().push(core::Command::pushApp(core::AppId::kSettings));
                gSimRuntime.processCommands();
                // Group 4 -> System, item 11/12 = Hardware / Software Info.
                for (int i = 0; i < 4; ++i) {
                    nowMs += 50u;
                    gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kNext, nowMs));
                }
                nowMs += 50u;
                gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, nowMs));
                for (int i = 0; i < itemIndex; ++i) {
                    nowMs += 50u;
                    gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kNext, nowMs));
                }
                nowMs += 50u;
                gSimRuntime.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, nowMs));
                gSimRuntime.processCommands();
            }
            gSimRuntime.tick(nowMs);
            gSimRuntime.render(canvas, font, panel);
        }
        p = comma ? (comma + 1) : nullptr;
    }

    if (live) {
        const uint8_t scale = liveScale != 0u ? liveScale : (vpW <= 296u ? 4u : 2u);
#if defined(_WIN32)
        static GdiLiveSurface window;
        if (window.open(vpW, vpH, scale)) {
            runLiveLoop(window, canvas, font, panel, nowMs, liveFps);
        } else {
            TerminalLiveSurface terminal;
            if (!terminal.open(vpW, vpH, scale)) {
                std::fprintf(stderr, "Unable to open a live simulator window or terminal.\n");
                return 2;
            }
            runLiveLoop(terminal, canvas, font, panel, nowMs, liveFps);
        }
#else
        TerminalLiveSurface terminal;
        if (!terminal.open(vpW, vpH, scale)) {
            std::fprintf(stderr, "Live simulator requires an interactive terminal.\n");
            return 2;
        }
        runLiveLoop(terminal, canvas, font, panel, nowMs, liveFps);
#endif
    }

    if (outPbm && outPbm[0]) {
        (void)writePbm(outPbm, canvas);
    }

    uint32_t ink = 0;
    for (uint16_t y = 0; y < canvas.height(); ++y) {
        for (uint16_t x = 0; x < canvas.width(); ++x) {
            if (canvas.getPixel(static_cast<int16_t>(x), static_cast<int16_t>(y))) ++ink;
        }
    }
    const uint32_t frameHash = core::checksum32(canvas.data(), canvas.bufferBytes());
    const uint8_t appId = gSimRuntime.topScreen()
                              ? static_cast<uint8_t>(gSimRuntime.topScreen()->appId())
                              : 255u;

    std::printf(
        "{\"viewport\":\"%ux%u\",\"activeApp\":%u,\"flushes\":%lu,\"lastMode\":%u,"
        "\"lastDirty\":[%d,%d,%d,%d],\"inkPixels\":%lu,\"frameHash\":\"%08lx\",\"flipped\":%s}\n",
        static_cast<unsigned>(canvas.width()), static_cast<unsigned>(canvas.height()),
        static_cast<unsigned>(appId), static_cast<unsigned long>(panel.flushes),
        static_cast<unsigned>(panel.lastMode),
        static_cast<int>(panel.lastDirty.x), static_cast<int>(panel.lastDirty.y),
        static_cast<int>(panel.lastDirty.w), static_cast<int>(panel.lastDirty.h),
        static_cast<unsigned long>(ink), static_cast<unsigned long>(frameHash),
        panel.flipped ? "true" : "false");
    return 0;
}

#else
// --- Embedded Assembly Entrypoint (< 120 lines, zero business logic) ---
#include <Arduino.h>
#include "boards/board_select.h"
#include "drivers/bus_manager.h"
#include "drivers/input_driver.h"
#include "drivers/sensor_driver.h"
#include "action_backlog.h"
#include "drivers/vfs_littlefs.h"
#include "drivers/vfs_sd.h"
#include "net/transfer_server.h"
#include "net/weather_sync.h"
#include "net/rss_sync.h"
#if defined(INKSLIP_INKAPP_DEVICE)
#include "net/device_inkapp_get.h"
#ifndef INKSLIP_INKAPP_ORIGIN
#define INKSLIP_INKAPP_ORIGIN "https://example.org"
#endif
static_assert(sizeof(INKSLIP_INKAPP_ORIGIN) <= 23, "The entire GET origin must fit the permission sheet");
#endif
#if defined(INKSLIP_A7_SIM)
#include <LittleFS.h>
#include "net/a7_network.h"
#include "net/network_transport.h"
#include "wifi_history.h"
#endif
#include "panels/panel_il3820.h"
#include "platform/platform_hal.h"
#include "platform/runtime_telemetry.h"
#include "progmem.h"
#include "config_store.h"
#if defined(INKSLIP_BRINGUP) && defined(FIRMWARE_TARGET_ESP8266)
#include "platform/bringup_esp8266.h"
#endif

#if defined(FIRMWARE_TARGET_ESP8266)
#define INKSLIP_LOGF(fmt, ...) Serial.printf_P(PSTR(fmt), ##__VA_ARGS__)
#else
#define INKSLIP_LOGF(fmt, ...) Serial.printf(fmt, ##__VA_ARGS__)
#endif

namespace {

// All large buffers zero-initialized in .bss (ADR-0011).
gfx::StaticFramebuffer<board::kDisplayWidth, board::kDisplayHeight> gFb;
drivers::BusManager gBus;
drivers::VfsLittleFs gLittleFs;
vfs::MountTable gVfs;
drivers::VfsSd gSd(gBus);
drivers::SensorDriver gSensors(gBus);
drivers::InputDriver gInput(gBus);
panels::PanelIl3820 gPanel(gBus);
runtime::AppRuntime gRuntime;
#if defined(INKSLIP_INKAPP_DEVICE)
net::DeviceInkappGet gAppGet(gRuntime, INKSLIP_INKAPP_ORIGIN);
#endif
platform::RuntimeTelemetry gTelemetry;
gfx::EmergencyFont gEmergencyFont;
telemetry::Clock gClock;
telemetry::BatteryFilter gBatFilter;
telemetry::RtcDiag gLastRtcDiag{};

gfx::FontRenderer makeFont() {
    const gfx::IFontSource* ui = gRuntime.uiFontSource();
    return gfx::FontRenderer(ui ? ui : static_cast<const gfx::IFontSource*>(&gEmergencyFont),
                             &gEmergencyFont);
}

inline uint8_t batteryPercentFromVolts(float v) {
    if (v <= 3.30f) return 0u;
    if (v >= 4.15f) return 100u;
    return static_cast<uint8_t>(((v - 3.30f) * 100.0f) / (4.15f - 3.30f));
}

bool applyBatterySample(runtime::AppState& st, const services::Config& cfg, float rawVolts) {
    if (!(rawVolts > 0.5f)) return false;
    const float volts = rawVolts + static_cast<float>(cfg.batteryCalibrationMv) / 1000.0f;
    st.batteryVolts = volts;
    st.batteryPct = batteryPercentFromVolts(volts);
    st.batteryValid = true;
    return true;
}

uint32_t gLastBatMs = 0;
uint32_t gLastSensorMs = 0;
bool gTransferStartPending = false;
bool gTransferStopPending = false;
bool gSdConfigured = false;
bool gAppliedSdEnabled = true;
uint8_t gAppliedSdMaxFreq = 0u;

uint32_t sdMaxFreqHz(uint8_t choice) {
    switch (static_cast<services::SdMaxFrequency>(choice)) {
        case services::SdMaxFrequency::k1MHz: return board::kSdFreqMidHz;
        case services::SdMaxFrequency::k400kHz: return board::kSdFreqLowHz;
        case services::SdMaxFrequency::k4MHz:
        default: return board::kSdFreqHighHz;
    }
}

void applySdConfiguration() {
    const services::Config& cfg = gRuntime.config();
    if (!gSd.configure(gVfs, cfg.sdEnabled, sdMaxFreqHz(cfg.sdMaxFrequency), true)) return;
    gSdConfigured = true;
    gAppliedSdEnabled = cfg.sdEnabled;
    gAppliedSdMaxFreq = cfg.sdMaxFrequency;
    // The original font lookup precedes driver setup. Also retire the old
    // stream on disable and reopen it after re-enabling or changing frequency.
    char fontPath[sizeof(cfg.uiFontPath)];
    if (vfs::normalizePath(cfg.uiFontPath, fontPath, sizeof(fontPath)) &&
        vfs::parseSdPartitionPath(fontPath)) {
        (void)gRuntime.reloadUiFont(true, true);
    }
}
#if !defined(FIRMWARE_TARGET_ESP8266)
bool gLowPowerActive = false;
#endif

void handleEnterTransfer(void*) {
    // Defer network startup out of dispatchEvent/processCommands stack frames to loop() top level.
    gTransferStartPending = true;
    gTransferStopPending = false;
}

void handleExitTransfer(void*) {
    gTransferStartPending = false;
    gTransferStopPending = true;
}

bool syncUtcSeconds(void*, uint64_t utcSeconds) {
    const telemetry::DateTime utc = telemetry::DateTime::fromSeconds(utcSeconds);
    if (!utc.valid()) return false;
    uint8_t failStep = 0u;
    const bool rtcOk = gSensors.writeRtcUtc(utc, &failStep);
    telemetry::DateTime verified{};
    gLastRtcDiag = gSensors.readRtcDiag(verified);
    if (!rtcOk) {
        INKSLIP_LOGF("rtcWriteFail step=%u status=%u i2c=%u mk=0x%02X flg=0x%02X ctl=0x%02X\n",
                     unsigned(failStep), unsigned(gLastRtcDiag.status),
                     unsigned(gLastRtcDiag.i2cError), unsigned(gLastRtcDiag.marker),
                     unsigned(gLastRtcDiag.flags), unsigned(gLastRtcDiag.control));
    }
    gClock.sync(utc, rtcOk, platform::millisNow());
#if defined(INKSLIP_A7_SIM)
    // A7 LX106 simulator does not emulate an I2C RTC chip; accept software clock sync.
    return true;
#else
    // Keep the software clock usable, but report failed RTC persistence to the caller.
    return !board::kHasRtc || rtcOk;
#endif
}

bool screenSnapshot(void*, const uint8_t*& data, size_t& bytes, uint16_t& width, uint16_t& height) {
    gfx::Canvas canvas = gFb.makeCanvas();
    data = canvas.data();
    bytes = canvas.bufferBytes();
    width = canvas.physWidth();
    height = canvas.physHeight();
    return true;
}

core::Status prepareStandby(core::SleepReason reason, bool clearScreen) {
    // A long press can still be holding GPIO5 when it requests sleep.
    if (!gBus.waitSharedKeysReleased(1500u)) return core::Status::Fail(core::ErrorCode::kBusy);
    if (!gPanel.waitIdle(4500u)) return core::Status::Fail(core::ErrorCode::kTimeout);
    const auto& cfg = gRuntime.config();
    gPanel.setInverted(cfg.invertDisplayEnabled);
    gPanel.setFlipped(cfg.displayFlippedEnabled);
    const bool isFreeze = !clearScreen && reason != core::SleepReason::kLowBattery &&
                          cfg.standbyMode == static_cast<uint8_t>(services::StandbyMode::kFreezePage);
    const bool freezeClean = isFreeze && gRuntime.compositor().lastSubmissionWasClean();
    if (freezeClean) {
        return gPanel.hibernate();
    }
    const bool isWallpaper = !clearScreen && reason != core::SleepReason::kLowBattery &&
                             cfg.standbyMode == static_cast<uint8_t>(services::StandbyMode::kWallpaper);
    const bool wantPortrait =
        clearScreen ? false :
        isFreeze ? (gRuntime.topScreen() && gRuntime.topScreen()->wantsPortrait()) :
        isWallpaper ? false :
        (cfg.readingOrientation == static_cast<uint8_t>(services::Orientation::kPortrait));
    gfx::Canvas canvas = gFb.makeCanvas();
    canvas.setPortrait(wantPortrait);
    if (clearScreen) {
        canvas.clear(true);
    } else {
        gfx::FontRenderer font = makeFont();
        apps::renderStandbyScreen(canvas, font, cfg, gRuntime.state(), gVfs, reason);
    }
    if (!gPanel.flush(canvas.data(), canvas.physWidth(), canvas.physHeight(), wantPortrait,
                      core::RefreshMode::kFullClean, canvas.bounds())) {
        return core::Status::Fail(core::ErrorCode::kIoError);
    }
    return gPanel.hibernate();  // Includes bounded completion of both RAM writes.
}

core::Status handleSleep(void*, core::SleepReason reason, bool clearScreen) {
    gLittleFs.finishReads();
    gTransferStartPending = false;
    gTransferStopPending = false;
#if defined(INKSLIP_INKAPP_DEVICE)
    gAppGet.stop();
#endif
    net::abortWeatherSync(gRuntime);
    net::stopRssSync();
    net::stopTransfer();
    gSd.setReadOnly(true);
    auto status = prepareStandby(reason, clearScreen);
    if (!status.ok() && reason == core::SleepReason::kLowBattery) {
        (void)gPanel.hibernate();  // Last bounded attempt before emergency sleep.
    }
    if ((status.ok() || reason == core::SleepReason::kLowBattery) && !gSd.end()) {
        status = core::Status::Fail(core::ErrorCode::kBusy);
    }
    if (!status.ok()) {
        Serial.println(F("standby failed"));
        if (reason != core::SleepReason::kLowBattery) return status;
        gRuntime.recordError(status);
    }
    gBus.stopSpi();
    gTelemetry.report(gRuntime, gPanel, gSd, millis(), true);
    Serial.flush();
    platform::deepSleepForever();
    return core::Status::Ok();
}

void handleReboot(void*) { platform::reboot(); }

void handleConfigChanged(void*) {
    gInput.setRightKeyMode(gRuntime.config().rightKeyPin);
}

}  // namespace

void setup() {
    platform::earlyInit();
    platform::initSerial(board::kSerialTxOnly ? 74880u : 115200u, board::kSerialTxOnly);
#if defined(FIRMWARE_TARGET_ESP8266)
    Serial.printf_P(PSTR("InkSlip reset=%s flashHz=%u mode=%u sketch=%u ota=%u\n"),
                    services::resetReasonTag(static_cast<services::ResetReason>(platform::resetReasonCode())),
                    ESP.getFlashChipSpeed(), ESP.getFlashChipMode(), ESP.getSketchSize(), ESP.getFreeSketchSpace());
#endif
    gBus.init(0u);

#if defined(INKSLIP_A7_SIM)
    if (net::a7::network().freshFlash) LittleFS.format();
#endif
    if (gLittleFs.begin()) gVfs.mount("/", &gLittleFs, false);

    runtime::RuntimeHooks hooks{};
    hooks.microsNow = []() -> uint32_t { return micros(); };
    hooks.onSleep = handleSleep;
#if defined(INKSLIP_INKAPP_DEVICE)
    hooks.inkappGet = &gAppGet;
#endif
    hooks.onEnterTransfer = handleEnterTransfer;
    hooks.onExitTransfer = handleExitTransfer;
    hooks.onSyncUtcSeconds = syncUtcSeconds;
    hooks.onScreenSnapshot = screenSnapshot;
    hooks.onReboot = handleReboot;
    hooks.onConfigChanged = handleConfigChanged;
    hooks.onRequestTimeSync = [](void*, bool manual) { net::requestTimeSync(manual); };
    hooks.onRequestWeatherSync = [](void*, bool manual) { net::requestWeatherSync(manual); };
    hooks.onSampleDiagnostics = [](void*, services::DiagnosticsSnapshot& out, bool probeHardware) {
        out.sdMountHz = gSd.mountHz();
        out.panelBusyMs = gPanel.busyMs();
        const uint32_t to = gPanel.timeouts();
        out.panelTimeouts = static_cast<uint16_t>(to > 65535u ? 65535u : to);
        out.rightKeyPin = gInput.lockedRightPin();
        out.keyDownMask = gInput.keyDownMask();
        out.diagFlags = gPanel.isBusy() ? services::kDiagPanelBusy : 0u;
        if (probeHardware && !gPanel.isBusy()) {
            telemetry::DateTime rtcDt{};
            gLastRtcDiag = gSensors.readRtcDiag(rtcDt);
            out.diagFlags |= services::kDiagRtcLive;
            float t = 0.0f, h = 0.0f;
            if (gSensors.readIndoor(t, h)) {
                out.probeTempTenths = static_cast<int16_t>(t * 10.0f + (t >= 0.0f ? 0.5f : -0.5f));
                out.probeHumiPct = static_cast<uint8_t>(h < 0.0f ? 0.0f : (h > 100.0f ? 100.0f : h + 0.5f));
                out.diagFlags |= services::kDiagShtOk;
            }
            float v = 0.0f;
            if (gSensors.readBatteryVolts(v)) {
                out.probeBatMv = static_cast<uint16_t>(v * 1000.0f + 0.5f);
                out.diagFlags |= services::kDiagAdcOk;
            }
        }
        out.rtcStatus = static_cast<uint8_t>(gLastRtcDiag.status);
        out.rtcI2cErr = gLastRtcDiag.i2cError;
        out.rtcMarker = gLastRtcDiag.marker;
        out.rtcFlags = gLastRtcDiag.flags;
        out.rtcControl = gLastRtcDiag.control;
    };
#if defined(INKSLIP_A7_SIM)
    hooks.onConnectWifi = [](void*) {
        const auto& cfg = gRuntime.config();
        if (cfg.wifiSsid[0] == '\0') return;
        net::startStation(cfg.wifiSsid, cfg.wifiPassword);
        auto& st = gRuntime.mutableState();
        st.wifiConnected = (net::radio.status() == WL_CONNECTED);
        st.wifiConnecting = !st.wifiConnected;
        st.wifiRssi = static_cast<int8_t>(net::radio.RSSI(0));
        std::snprintf(st.wifiIp, sizeof(st.wifiIp), "127.0.0.1");
    };
    hooks.onDisconnectWifi = [](void*) {
        net::radio.disconnect(true);
        auto& st = gRuntime.mutableState();
        st.wifiConnected = false;
        st.wifiConnecting = false;
        st.wifiRssi = 0;
        st.wifiIp[0] = '\0';
    };
#endif

    gRuntime.init(&gVfs, board::kBoardCaps, hooks);
    gRuntime.setTelemetry(&gTelemetry);
    gRuntime.setSdStorage(&gSd);
    runtime::BoardInfo boardInfo;
    platform::fillBoardInfo(boardInfo);
    gRuntime.setBoardInfo(boardInfo);
    applySdConfiguration();
    const bool fresh = gLittleFs.isMounted() && !gVfs.exists(vfs::kConfigPath) &&
                       !gVfs.exists(vfs::kConfigBackupPath);
    const bool configOk = fresh ? services::ConfigStore::save(gVfs, gRuntime.config())
                                : gRuntime.loadedConfig();
#if defined(INKSLIP_A7_SIM)
    {
        auto& cfg = gRuntime.config();
        if (cfg.wifiSsid[0] == '\0') {
            std::snprintf(cfg.wifiSsid, sizeof(cfg.wifiSsid), "InkSlip-Sim");
            cfg.wifiPassword[0] = '\0';
            cfg.wifiAutoConnectEnabled = true;
            if (gLittleFs.isMounted()) {
                services::WifiHistory history;
                (void)history.remember(gVfs, cfg.wifiSsid, cfg.wifiPassword);
                (void)services::ConfigStore::save(gVfs, cfg);
            }
        }
        if (cfg.wifiAutoConnectEnabled && cfg.wifiSsid[0] != '\0') {
            net::startStation(cfg.wifiSsid, cfg.wifiPassword);
            auto& st = gRuntime.mutableState();
            st.wifiConnected = (net::radio.status() == WL_CONNECTED);
            st.wifiConnecting = !st.wifiConnected;
            st.wifiRssi = static_cast<int8_t>(net::radio.RSSI(0));
            std::snprintf(st.wifiIp, sizeof(st.wifiIp), "127.0.0.1");
        }
    }
#endif
    INKSLIP_LOGF("fs=%u new=%u config=%u sd=%u parts=%u sdHz=%u fontBytes=%u\n",
                 gLittleFs.isMounted(), fresh, configOk, gSd.anyMounted(),
                 unsigned(gSd.partitionCount()), unsigned(gSd.mountHz()),
                 unsigned(gVfs.stat(vfs::kSystemDefaultFont).size));
    gTelemetry.report(gRuntime, gPanel, gSd, millis(), true);
    gRuntime.setResetReason(static_cast<services::ResetReason>(platform::resetReasonCode()));
    apps::registerAllApps(gRuntime);
    gInput.setRightKeyMode(gRuntime.config().rightKeyPin);

    telemetry::DateTime rtcUtc{};
    const uint32_t nowMs = platform::millisNow();
    gLastRtcDiag = gSensors.readRtcDiag(rtcUtc);
    if (gLastRtcDiag.status == telemetry::RtcStatus::Ok) {
        gClock.sync(rtcUtc, true, nowMs);
    }

    const bool panelOk = gPanel.init();
    INKSLIP_LOGF("rtc=%u rtcStatus=%u i2c=%u mk=0x%02X flg=0x%02X ctl=0x%02X panelInit=%u\n",
                 gClock.onRtc(), unsigned(gLastRtcDiag.status),
                 unsigned(gLastRtcDiag.i2cError), unsigned(gLastRtcDiag.marker),
                 unsigned(gLastRtcDiag.flags), unsigned(gLastRtcDiag.control), panelOk);

    // Populate all status sources before the first draw so e-ink renders the
    // complete SystemBar/ReaderStatusBar once instead of revealing items across
    // later refreshes as clock ticks and battery samples arrive.
    {
        auto& st = gRuntime.mutableState();
        gClock.advance(nowMs);
        st.timeValid = gClock.valid();
        st.rtcBacked = gClock.onRtc();
        if (st.timeValid) st.utcSeconds = gClock.utcSeconds();
        float bootBattery = 0.0f;
        if (gSensors.readBatteryVolts(bootBattery) &&
            applyBatterySample(st, gRuntime.config(), bootBattery)) {
            // Seed the averaging filter with the displayed sample so the next
            // published value needs two scheduled samples instead of three.
            float discarded = 0.0f;
            (void)gBatFilter.add(bootBattery, discarded);
        }
        float bootTemp = 0.0f, bootHumi = 0.0f;
        const bool bootIndoorOk = gSensors.readIndoor(bootTemp, bootHumi);
        gRuntime.recordIndoorReading(bootIndoorOk, bootTemp, bootHumi);
    }

    gfx::Canvas canvas = gFb.makeCanvas();
    canvas.clear(true);
    gRuntime.start(canvas.bounds(), nowMs);
#if defined(INKSLIP_A7_SIM)
    if (net::a7::network().startTransfer) {
        gRuntime.commands().push(core::Command::simple(core::CommandType::kEnterTransfer));
        gRuntime.processCommands();
    }
#endif
    if (!configOk) {
        char cfgMsg[28];
        INKSLIP_PGM_STRNCPY(cfgMsg, INKSLIP_PSTR("Check LittleFS / config"), sizeof(cfgMsg) - 1u);
        cfgMsg[sizeof(cfgMsg) - 1u] = '\0';
        gRuntime.compositor().showToast(cfgMsg, nowMs, 4000u);
    }
    gfx::FontRenderer font = makeFont();
    gRuntime.render(canvas, font, gPanel);
    gLittleFs.finishReads();
    gSd.finishReads();
    gTelemetry.report(gRuntime, gPanel, gSd, millis(), true);
}

void loop() {
    const uint32_t nowMs = platform::millisNow();
#if defined(INKSLIP_BRINGUP) && defined(FIRMWARE_TARGET_ESP8266)
    platform::runBringupStep(gRuntime, gVfs, gSd, nowMs);
#endif
    static input::ActionBacklog gActionBacklog{};
    bool keyDown = false;
    bool isRepeat = false;
    uint32_t dropped = 0u;
    const uint32_t screenGen = gRuntime.activeScreenGeneration();
    const core::Action polled = gInput.poll(nowMs, keyDown, isRepeat);
    if (polled != core::Action::kNone) {
        (void)gActionBacklog.push(polled, nowMs, isRepeat, screenGen, dropped);
    }
    if (!keyDown) {
        gActionBacklog.cancelRepeats();
    }
    core::Action act = core::Action::kNone;
    while (true) {
        const core::Action ready = gActionBacklog.popReady(nowMs, gRuntime.activeScreenGeneration(), dropped);
        if (ready == core::Action::kNone) break;
        act = ready;
        INKSLIP_LOGF("action=%u rightPin=%u\n", unsigned(ready), gBus.rightKeyPin());
        gRuntime.dispatchEvent(core::Event::makeAction(ready, nowMs));
    }
    if (dropped > 0u) {
        gRuntime.recordStaleEventDropped(dropped);
    }

    auto& st = gRuntime.mutableState();
    gClock.advance(nowMs);
    st.timeValid = gClock.valid();
    st.rtcBacked = gClock.onRtc();
    if (st.timeValid) st.utcSeconds = gClock.utcSeconds();

    if (gTransferStopPending) {
        gTransferStopPending = false;
        net::stopTransfer();
    } else if (gTransferStartPending) {
        gTransferStartPending = false;
#if defined(INKSLIP_INKAPP_DEVICE)
        gAppGet.stop();
#endif
        net::abortWeatherSync(gRuntime);
        net::stopRssSync();
        (void)net::startTransfer(gRuntime, nowMs);  // failure toasts and queues kExitTransfer
    }
    gSd.retryPendingAbort();
    net::tickTransfer(nowMs);
    // Files and RSS never share WorkArena. Retire any stale RSS link before
    // starting a foreground app; an active weather sync retains priority.
    bool appBusy = false;
#if defined(INKSLIP_INKAPP_DEVICE)
    appBusy = gAppGet.active();
    if (appBusy) {
        net::stopRssSync();
        gAppGet.tick(nowMs);
    }
#endif
    bool rssBusy = false;
    if (!appBusy && !net::transferActive() && !net::weatherSyncActive()) {
        gRuntime.tickBootRssUpdate(nowMs);
        rssBusy = net::tickRssSync(gRuntime.arena(), gVfs, gRuntime.config(), nowMs);
    }
    if (!rssBusy && (!appBusy || net::weatherSyncActive())) net::tickWeatherSync(gRuntime, nowMs);
#if defined(INKSLIP_A7_SIM)
    if (!net::transferActive()) {
        const bool connected = (net::radio.status() == WL_CONNECTED);
        if (st.wifiConnected != connected) {
            st.wifiConnected = connected;
            st.wifiConnecting = false;
            st.wifiRssi = connected ? static_cast<int8_t>(net::radio.RSSI(0)) : 0;
            if (connected) std::snprintf(st.wifiIp, sizeof(st.wifiIp), "127.0.0.1");
            else st.wifiIp[0] = '\0';
        }
    }
#endif
    if (!gTransferStartPending && !gTransferStopPending && !net::transferActive()) {
        const services::Config& cfg = gRuntime.config();
        if (!gSdConfigured || gAppliedSdEnabled != cfg.sdEnabled ||
            gAppliedSdMaxFreq != cfg.sdMaxFrequency) {
            applySdConfiguration();
        }
    }

    const bool panelBusy = gPanel.isBusy();
    const services::IdlePowerPlan plan = gRuntime.computePowerPlan(nowMs, keyDown || panelBusy);
    if (!panelBusy && nowMs - gLastBatMs >= plan.batteryIntervalMs) {
        gLastBatMs = nowMs;
        float rawV = 0.0f, avgV = 0.0f;
        if (gSensors.readBatteryVolts(rawV) && gBatFilter.add(rawV, avgV) &&
            applyBatterySample(st, gRuntime.config(), avgV)) {
            if (st.batteryVolts < board::kBatteryLowSleepVolt) {
                gRuntime.commands().push(core::Command::sleep(core::SleepReason::kLowBattery));
                gRuntime.processCommands();
            }
        }
    }
    static bool prevNeedIndoor = false;
    const bool needIndoor = gRuntime.topScreen() && gRuntime.topScreen()->wantsIndoorSensor();
    const bool enteredIndoor = needIndoor && !prevNeedIndoor;
    prevNeedIndoor = needIndoor;
    if (!panelBusy && needIndoor &&
        ((enteredIndoor && nowMs - gLastSensorMs >= 30000u) ||
         nowMs - gLastSensorMs >= plan.sensorIntervalMs)) {
        gLastSensorMs = nowMs;
        float t = 0.0f, h = 0.0f;
        const bool ok = gSensors.readIndoor(t, h);
        gRuntime.recordIndoorReading(ok, t, h);
    }

    gRuntime.tick(nowMs);
    gfx::Canvas canvas = gFb.makeCanvas();
    gfx::FontRenderer font = makeFont();
    // A failed BUSY wait must not trigger back-to-back reset/refresh cycles.
    static uint32_t failedAt = 0;
    static bool retryPending = false;
    core::RefreshMode refresh = core::RefreshMode::kNone;
    const bool wasBusy = gPanel.isBusy();
    if (!keyDown && (!retryPending || nowMs - failedAt >= 5000u)) {
        const auto failures = gRuntime.compositor().flushFailureCount();
        refresh = gRuntime.render(canvas, font, gPanel);
        retryPending = failures != gRuntime.compositor().flushFailureCount();
        if (retryPending) failedAt = millis();
    }
    if (!keyDown && !gPanel.isBusy()) {
        gPanel.tickIdle(nowMs, plan.cpuLowPower);
    }
    const bool busyDone = wasBusy && !gPanel.isBusy();
    const bool changed = refresh != core::RefreshMode::kNone || act != core::Action::kNone || busyDone;
#if defined(INKSLIP_BRINGUP) && defined(FIRMWARE_TARGET_ESP8266)
    if (changed && gRuntime.currentPhase() == core::RuntimePhase::kReading) {
        auto* reader = static_cast<apps::ReaderScreen*>(gRuntime.topScreen());
        Serial.printf_P(PSTR("offset=%u readError=%u ext=%u\n"), reader->currentOffset(),
                        reader->hasReadError(), gRuntime.arena().reader()->externalFont.isOpen());
    }
#endif
    gLittleFs.finishReads();
    gSd.finishReads();
    const bool stillBusy = gPanel.isBusy() || net::weatherSyncActive() || rssBusy;
#if defined(FIRMWARE_TARGET_ESP8266)
    // Core 3.1.2 restores F_CPU before every loop(). Slow only the idle wait,
    // after all timing-sensitive SPI, I2C, panel and filesystem work is done.
    if (plan.cpuLowPower && !stillBusy) platform::setCpuLowPower(true);
#else
    const bool wantLowPower = plan.cpuLowPower && !stillBusy;
    if (wantLowPower != gLowPowerActive) {
        gLowPowerActive = wantLowPower;
        platform::setCpuLowPower(gLowPowerActive);
    }
#endif
    gTelemetry.report(gRuntime, gPanel, gSd, nowMs, changed);
    // Yield to the SDK between bounded Reader slices without spending the
    // full key-poll interval asleep. Preserve panel, radio and idle timing.
    const bool indexing = !stillBusy && !keyDown && gRuntime.arena().reader() &&
                          gRuntime.tasks().hasPendingWork();
    platform::delayMs(indexing ? 1u : stillBusy ? 10u : plan.pollDelayMs);
}
#endif
