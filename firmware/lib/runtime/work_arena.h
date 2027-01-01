#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include "image_preview.h"
#include "rss_workspace.h"
#include "sd_program.h"
#include "inkapp_program.h"
#include "inkapp_host.h"
#include "utf8.h"
#include "book_state.h"
#include "chapter_scanner.h"
#include "document.h"
#include "interfaces.h"
#include "memo_slip.h"
#include "page_index.h"
#include "status.h"
#include "stream_rfnt_font.h"
#include "types.h"
#include "weather_cache.h"
#include "wifi_history.h"
#include "config_generated.h"

namespace runtime {

// Mode-scoped mutually exclusive static workspaces (ADR-0012, ADR-0014).
// High-RAM subsystems share one static .bss region instead of staying permanently resident.
// A chain of actual page turns, independent of the full-book scan. The
// newest entry is valid only at its matching destination byte offset.
struct ReaderHistory {
    static constexpr uint8_t kCapacity = 32;
    uint32_t starts[kCapacity]{};
    uint32_t end = 0;
    uint8_t head = 0;
    uint8_t count = 0;

    void clear() { count = head = 0; }
    bool available(uint32_t offset) const { return count && end == offset; }
    void push(uint32_t start, uint32_t next) {
        if (start != end) clear();
        starts[head] = start;
        head = (head + 1u) % kCapacity;
        if (count < kCapacity) ++count;
        end = next;
    }
    uint32_t pop() {
        head = (head + kCapacity - 1u) % kCapacity;
        --count;
        return end = starts[head];
    }
};

static_assert(sizeof(services::Config::readingFontPath) <= vfs::FontReadStream::kPathBytes);
static_assert(sizeof(services::Config::uiFontPath) <= vfs::FontReadStream::kPathBytes);

struct ReaderWorkspace {
    ReaderHistory history;
    reader::TxtDocument doc;
    reader::BookState state;
    reader::PageIndex pageIndex;
    reader::ChapterScanner chapters;
    gfx::StreamRfntFont externalFont;
    vfs::FontReadStream fontStream;
    uint32_t fontId = 0;
    char lineUtf8[reader::TextPaginator::kMaxLineBytes + 1]{};
};

struct FilesWorkspace {
    static constexpr size_t kMaxEntries = 48;
    // 48 full legacy names plus 256 bytes for longer names. The preview
    // decoder must stay alive alongside the entire browsable directory.
    static constexpr size_t kNamePoolBytes = 3328;
    core::DirEntryList<kMaxEntries, kNamePoolBytes> entries{};
    size_t count = 0;
    uint32_t imageCompletedMs = 0u;
    uint8_t pendingImage = 0u;  // Directory index + 1, or zero when saved.
    bool saveImageWhenIdle = false;
    bool programActive = false;
    bool programV2 = false; // Also identifies the most recent load diagnostic.
    char currentDir[vfs::MountTable::kMaxPathLen]{};
    char storageText[36]{};  // Internal capacity at the simple root, partition title inside an SD root.
    vfs::VfsReadStream previewStream;
    struct AppRun {
        explicit AppRun(uint32_t id) : host(id) {}
        inkapp::ForegroundHost host; // Construct first: app closes its host during destruction.
        inkapp::Program app;
        uint32_t awakeSince = 0;
        bool keepAwake = false;
        uint8_t prompts = 0;
        uint32_t promptGrant() const { return prompts & -prompts; }
        bool promptRequired() const { return (app.required() & promptGrant()) != 0; }
    };
    union {
        gfx::ImagePreview preview;
        SdProgram program;
        AppRun run;
    };
    static_assert(sizeof(SdProgram) <= sizeof(gfx::ImagePreview) && sizeof(AppRun) <= sizeof(gfx::ImagePreview),
                  "Program must fit the decoder slot");

    FilesWorkspace() : preview() {}
    ~FilesWorkspace() {
        if (!programActive) preview.~ImagePreview();
        else if (programV2) run.~AppRun();
        else program.~SdProgram();
    }
    bool previewActive() const { return !programActive && (previewStream.isOpen() || preview.ready()); }

    core::Status openProgram(vfs::MountTable& fs, const char* path, uint32_t sessionId,
                             inkapp::IHttpGet* get = nullptr) {
        if (programActive || previewActive()) return core::Status::Fail(core::ErrorCode::kBusy);
        programV2 = false;
        if (!previewStream.open(fs, path)) return core::Status::Fail(core::ErrorCode::kIoError);
        uint8_t prefix[4]{};
        const auto size = previewStream.size();
        if (!previewStream.readExact(0, prefix, size < sizeof(prefix) ? size : sizeof(prefix))) {
            previewStream.close();
            return core::Status::Fail(core::ErrorCode::kIoError);
        }
        // Only the original literal header can enter the v1 loader. Never retry a rejected v2 as v1.
        programV2 = prefix[gfx::hasUtf8Bom(prefix, size) ? 3 : 0] != 'I';
        preview.~ImagePreview();
        programActive = true;
        core::Status status;
        if (programV2) {
            new (&run) AppRun(sessionId);
            using Host = inkapp::ForegroundHost;
            status = run.host.prepare(run.app, fs, previewStream, get);
            if (status) run.prompts = run.app.requested() &
                (Host::kTimer | Host::kPackage | run.host.networkGrant() | (run.host.hasStorage() ? Host::kData : 0));
        } else {
            new (&program) SdProgram;
            status = program.load(previewStream);
        }
        if (previewStream.isOpen()) previewStream.close(); // A bound host owns the released path.
        if (status && programV2 && !run.prompts)
            status = run.app.start();
        if (!status.ok() || (programV2 && !run.app.active() && !run.app.prepared())) closeProgram();
        return status;
    }
    void closeProgram() {
        if (!programActive) return;
        if (programV2) run.~AppRun();
        else program.~SdProgram();
        new (&preview) gfx::ImagePreview();
        programActive = false;
    }
};

struct TransferWorkspace {
    static constexpr size_t kIoBufBytes = 2048;
    static constexpr size_t kMaxFileEntries = FilesWorkspace::kMaxEntries;
    using Directory = core::DirEntryList<kMaxFileEntries, 3840>;
    struct ConfigEdit {
        services::Config stagedConfig;
        services::WifiPage originalWifiPage;
    };

    // One synchronous HTTP handler at a time. A new request ends the previous
    // scratch object's lifetime. Never retain a reference across callbacks.
    template <typename T>
    T& beginRequest() {
        static_assert(std::is_trivially_destructible_v<T>);
        static_assert(sizeof(T) <= sizeof(request_) && alignof(T) <= alignof(std::max_align_t));
        return *new (request_) T{};
    }

    alignas(std::max_align_t) uint8_t request_[sizeof(Directory)]{};
    alignas(uint32_t) uint8_t ioBuf[kIoBufBytes]{};
    reader::BookState bookState{};
    reader::BookIdentity bookIdentity{};
    vfs::VfsReadStream bookStream{};
    char apSsid[32]{};
    char apPass[16]{};
    char staSsid[33]{};
    char staIp[24]{};
    char url[48]{};
    char pairingPin[8]{};
    bool isApMode = false;
    bool staConnecting = false;
    bool active = false;
};

// Only the visible page and the staged selection live in the picker.
struct WifiWorkspace {
    services::WifiHistory history;
    services::Config staged;
    ~WifiWorkspace() {
        history.page = {};
        staged = {};
    }
};

enum class ArenaMode : uint8_t {
    kNone = 0,
    kReader = 1,
    kFiles = 2,
    kTransfer = 3,
    kRss = 4,
    kWifi = 5,
};

// Lightweight generation-checked handle preventing stale pointer dereference across
// workspace handoffs (ADR-0014). Zero heap, no reference counting.
template <typename T>
struct ArenaHandle {
    ArenaMode mode = ArenaMode::kNone;
    uint32_t generation = 0u;

    bool valid() const { return mode != ArenaMode::kNone && generation != 0u; }
    void reset() {
        mode = ArenaMode::kNone;
        generation = 0u;
    }
};

// Zero-initialized static arena (.bss-safe per ADR-0011, ADR-0012, ADR-0014).
// Enforces single active owner, explicit destructor lifetime ending, and generation checks.
class WorkArena {
public:
    static constexpr size_t kMax1 =
        sizeof(ReaderWorkspace) > sizeof(FilesWorkspace) ? sizeof(ReaderWorkspace) : sizeof(FilesWorkspace);
    static constexpr size_t kStorageBytes =
        kMax1 > sizeof(TransferWorkspace) ? kMax1 : sizeof(TransferWorkspace);
    static constexpr size_t kAlignment = alignof(std::max_align_t);

    static_assert(alignof(ReaderWorkspace) <= kAlignment, "ReaderWorkspace alignment exceeds WorkArena");
    static_assert(alignof(FilesWorkspace) <= kAlignment, "FilesWorkspace alignment exceeds WorkArena");
    static_assert(alignof(TransferWorkspace) <= kAlignment, "TransferWorkspace alignment exceeds WorkArena");

    static_assert(sizeof(RssWorkspace) <= kStorageBytes && alignof(RssWorkspace) <= kAlignment,
                  "RSS must fit without growing WorkArena");

    static_assert(sizeof(WifiWorkspace) <= kStorageBytes && alignof(WifiWorkspace) <= kAlignment,
                  "Wi-Fi selection must fit without growing WorkArena");

    ~WorkArena() { release(); }

    size_t peakBytes() const { return peakBytes_; }
    ArenaMode mode() const { return mode_; }
    bool hasOwner() const { return hasOwner_; }
    core::AppId owner() const { return owner_; }
    uint32_t generation() const { return generation_; }
    static constexpr size_t capacityBytes() { return kStorageBytes; }

    // Explicit runtime capacity & alignment check for dynamic/future workspace requests (ADR-0015).
    static core::Status checkCapacity(size_t requiredBytes, size_t requiredAlign = 1u) {
        if (requiredBytes == 0u || requiredAlign == 0u) {
            return core::Status::Fail(core::ErrorCode::kInvalidArgument);
        }
        if (requiredBytes > kStorageBytes || requiredAlign > kAlignment) {
            return core::Status::Fail(core::ErrorCode::kResourceExhausted);
        }
        return core::Status::Ok();
    }

    ReaderWorkspace* acquireReader(core::AppId owner = core::AppId::kReader,
                                   ArenaHandle<ReaderWorkspace>* outHandle = nullptr) {
        if (mode_ == ArenaMode::kReader && hasOwner_ && owner_ == owner) {
            if (outHandle) *outHandle = {ArenaMode::kReader, generation_};
            return reinterpret_cast<ReaderWorkspace*>(storage_);
        }
        release();
        auto* ws = new (storage_) ReaderWorkspace();
        mode_ = ArenaMode::kReader;
        if (sizeof(*ws) > peakBytes_) peakBytes_ = sizeof(*ws);
        owner_ = owner;
        hasOwner_ = true;
        ++generation_;
        if (generation_ == 0u) ++generation_;
        if (outHandle) *outHandle = {ArenaMode::kReader, generation_};
        return ws;
    }

    FilesWorkspace* acquireFiles(core::AppId owner = core::AppId::kFiles,
                                 ArenaHandle<FilesWorkspace>* outHandle = nullptr) {
        if (mode_ == ArenaMode::kFiles && hasOwner_ && owner_ == owner) {
            if (outHandle) *outHandle = {ArenaMode::kFiles, generation_};
            return reinterpret_cast<FilesWorkspace*>(storage_);
        }
        release();
        auto* ws = new (storage_) FilesWorkspace();
        mode_ = ArenaMode::kFiles;
        if (sizeof(*ws) > peakBytes_) peakBytes_ = sizeof(*ws);
        owner_ = owner;
        hasOwner_ = true;
        ++generation_;
        if (generation_ == 0u) ++generation_;
        if (outHandle) *outHandle = {ArenaMode::kFiles, generation_};
        return ws;
    }

    RssWorkspace* acquireRss(ArenaHandle<RssWorkspace>& handle) {
        // An incoming RssScreen must never inherit the boot download or its writer.
        if (mode_ != ArenaMode::kRss || !isValid(handle)) {
            release();
            new (storage_) RssWorkspace();
            mode_ = ArenaMode::kRss;
            owner_ = core::AppId::kRss;
            hasOwner_ = true;
            if (sizeof(RssWorkspace) > peakBytes_) peakBytes_ = sizeof(RssWorkspace);
            if (++generation_ == 0u) ++generation_;
        }
        handle = {mode_, generation_};
        return rss();
    }

    RssWorkspace* rss() {
        return mode_ == ArenaMode::kRss ? reinterpret_cast<RssWorkspace*>(storage_) : nullptr;
    }

    RssWorkspace* resolve(ArenaHandle<RssWorkspace> handle) {
        return isValid(handle) ? rss() : nullptr;
    }

    TransferWorkspace* acquireTransfer(core::AppId owner = core::AppId::kTransfer,
                                       ArenaHandle<TransferWorkspace>* outHandle = nullptr) {
        if (mode_ == ArenaMode::kTransfer && hasOwner_ && owner_ == owner) {
            if (outHandle) *outHandle = {ArenaMode::kTransfer, generation_};
            return reinterpret_cast<TransferWorkspace*>(storage_);
        }
        release();
        auto* ws = new (storage_) TransferWorkspace();
        mode_ = ArenaMode::kTransfer;
        if (sizeof(*ws) > peakBytes_) peakBytes_ = sizeof(*ws);
        owner_ = owner;
        hasOwner_ = true;
        ++generation_;
        if (generation_ == 0u) ++generation_;
        if (outHandle) *outHandle = {ArenaMode::kTransfer, generation_};
        return ws;
    }

    WifiWorkspace* acquireWifi() {
        release();
        auto* ws = new (storage_) WifiWorkspace();
        mode_ = ArenaMode::kWifi;
        if (sizeof(*ws) > peakBytes_) peakBytes_ = sizeof(*ws);
        owner_ = core::AppId::kSettings;
        hasOwner_ = true;
        if (++generation_ == 0u) ++generation_;
        return ws;
    }

    template <typename T>
    bool isValid(ArenaHandle<T> handle) const {
        return handle.valid() && mode_ == handle.mode && generation_ == handle.generation;
    }

    ReaderWorkspace* resolve(ArenaHandle<ReaderWorkspace> handle) {
        return (handle.mode == ArenaMode::kReader && isValid(handle))
                   ? reinterpret_cast<ReaderWorkspace*>(storage_)
                   : nullptr;
    }
    const ReaderWorkspace* resolve(ArenaHandle<ReaderWorkspace> handle) const {
        return (handle.mode == ArenaMode::kReader && isValid(handle))
                   ? reinterpret_cast<const ReaderWorkspace*>(storage_)
                   : nullptr;
    }

    FilesWorkspace* resolve(ArenaHandle<FilesWorkspace> handle) {
        return (handle.mode == ArenaMode::kFiles && isValid(handle))
                   ? reinterpret_cast<FilesWorkspace*>(storage_)
                   : nullptr;
    }
    const FilesWorkspace* resolve(ArenaHandle<FilesWorkspace> handle) const {
        return (handle.mode == ArenaMode::kFiles && isValid(handle))
                   ? reinterpret_cast<const FilesWorkspace*>(storage_)
                   : nullptr;
    }

    TransferWorkspace* resolve(ArenaHandle<TransferWorkspace> handle) {
        return (handle.mode == ArenaMode::kTransfer && isValid(handle))
                   ? reinterpret_cast<TransferWorkspace*>(storage_)
                   : nullptr;
    }
    const TransferWorkspace* resolve(ArenaHandle<TransferWorkspace> handle) const {
        return (handle.mode == ArenaMode::kTransfer && isValid(handle))
                   ? reinterpret_cast<const TransferWorkspace*>(storage_)
                   : nullptr;
    }

    ReaderWorkspace* reader() {
        return mode_ == ArenaMode::kReader ? reinterpret_cast<ReaderWorkspace*>(storage_) : nullptr;
    }
    FilesWorkspace* files() {
        return mode_ == ArenaMode::kFiles ? reinterpret_cast<FilesWorkspace*>(storage_) : nullptr;
    }
    TransferWorkspace* transfer() {
        return mode_ == ArenaMode::kTransfer ? reinterpret_cast<TransferWorkspace*>(storage_) : nullptr;
    }

    WifiWorkspace* wifi() {
        return mode_ == ArenaMode::kWifi ? reinterpret_cast<WifiWorkspace*>(storage_) : nullptr;
    }

    // Release only if the caller still holds the active generation (prevents stale releases).
    template <typename T>
    bool release(ArenaHandle<T>& handle) {
        if (!isValid(handle)) {
            handle.reset();
            return false;
        }
        handle.reset();
        release();
        return true;
    }

    void release() {
        if (mode_ == ArenaMode::kNone) {
            hasOwner_ = false;
            return;
        }
        switch (mode_) {
            case ArenaMode::kReader:
                reinterpret_cast<ReaderWorkspace*>(storage_)->~ReaderWorkspace();
                break;
            case ArenaMode::kFiles:
                reinterpret_cast<FilesWorkspace*>(storage_)->~FilesWorkspace();
                break;
            case ArenaMode::kRss:
                rss()->~RssWorkspace();
                break;
            case ArenaMode::kTransfer:
                reinterpret_cast<TransferWorkspace*>(storage_)->~TransferWorkspace();
                break;
            case ArenaMode::kWifi:
                reinterpret_cast<WifiWorkspace*>(storage_)->~WifiWorkspace();
                break;
            case ArenaMode::kNone:
                break;
        }
#if defined(UNIT_TEST)
        // Poison freed storage in unit tests to catch any dangling-pointer reads immediately.
        std::memset(storage_, 0xDD, sizeof(storage_));
#endif
        mode_ = ArenaMode::kNone;
        owner_ = core::AppId::kLauncher;
        hasOwner_ = false;
        ++generation_;
        if (generation_ == 0u) ++generation_;
    }

private:
    alignas(std::max_align_t) uint8_t storage_[kStorageBytes];
    size_t peakBytes_ = 0u;
    uint32_t generation_;
    ArenaMode mode_;
    core::AppId owner_;
    bool hasOwner_;
};

}  // namespace runtime
