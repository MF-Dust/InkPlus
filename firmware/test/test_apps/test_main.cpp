#include <unity.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "app_runtime.h"
#include "api_codecs.h"
#include "apps_registry.h"
#include "book_repository.h"
#include "canvas.h"
#include "config_store.h"
#include "dialogs.h"
#include "display_numerals.h"
#include "display_time.h"
#include "emergency_font.h"
#include "fhs_paths.h"
#include "files_screen.h"
#include "font_renderer.h"
#include "i18n_generated.h"
#include "icons.h"
#include "launcher_screen.h"
#include "memo_slip.h"
#include "reader_screen.h"
#include "record_store.h"
#include "sd_program.h"
#include "system_bar.h"
#include "utility_screens_internal.h"
#include "widgets.h"
#include "../fixtures/jpeg_sample.h"

namespace {

class SimBackend : public core::IVfsBackend {
public:
    static constexpr size_t kMaxNodes = 16;
    static constexpr size_t kMaxBytes = 4096;

    bool readOnly = false;
    bool failSaveWrite = false;
    unsigned saveWrites = 0;
    bool isMounted() const override { return true; }
    bool isReadOnly() const override { return readOnly; }
    core::VfsStat stat(const char* p) const override {
        if (std::strcmp(p, "/") == 0) return {0u, true, true, readOnly};
        const int i = find(p);
        return i < 0 ? core::VfsStat{} : core::VfsStat{nodes_[i].size, true, nodes_[i].isDir, readOnly};
    }
    size_t readAt(const char* p, uint32_t off, uint8_t* dst, size_t len) const override {
        ++readCalls;
        const int i = find(p);
        if (i < 0 || nodes_[i].isDir || off >= nodes_[i].size) return 0u;
        const size_t avail = nodes_[i].size - off;
        const size_t n = len < avail ? len : avail;
        std::memcpy(dst, nodes_[i].data + off, n);
        return n;
    }
    bool writeAll(const char* p, const uint8_t* d, size_t n) override {
        if (n > kMaxBytes) return false;
        if (std::strstr(p, ".sav")) {
            ++saveWrites;
            if (failSaveWrite || readOnly) return false;
        }
        if (std::strstr(p, ".state")) {
            ++bookWrites;
            if (failBookWrite) return false;
        }
        int i = find(p);
        if (i < 0) {
            i = alloc();
            if (i < 0) return false;
            std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", p);
        }
        nodes_[i].used = true;
        nodes_[i].isDir = false;
        nodes_[i].size = static_cast<uint32_t>(n);
        if (n > 0u) std::memcpy(nodes_[i].data, d, n);
        return true;
    }
    bool writeNew(const char* p, const uint8_t* data, size_t len) override {
        return find(p) < 0 && writeAll(p, data, len);
    }
    core::IStreamWriter* openWriteStream(const char* p) override {
        if (std::strstr(p, ".ridx")) ++indexWrites;
        if (failIndexWrite && std::strstr(p, ".ridx")) {
            ++failedIndexWrites;
            return nullptr;
        }
        w_.begin(this, p);
        return &w_;
    }
    bool mkdir(const char* p) override {
        if (find(p) >= 0) return true;
        const int i = alloc();
        if (i < 0) return false;
        nodes_[i].used = true;
        nodes_[i].isDir = true;
        std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", p);
        return true;
    }
    bool failRemove = false;
    bool remove(const char* p) override {
        if (failRemove) return false;
        const int i = find(p);
        if (i < 0) return false;
        nodes_[i] = {};
        return true;
    }
    mutable unsigned readCalls = 0;
    unsigned bookWrites = 0;
    bool failBookWrite = false;
    bool failIndexWrite = false;
    unsigned failedIndexWrites = 0;
    unsigned indexWrites = 0;
    bool failRename = false;
    bool rename(const char* a, const char* b) override {
        if (failRename) return false;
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
    uint64_t overrideTotalBytes = 0u;
    uint64_t overrideUsedBytes = 0u;
    mutable unsigned storageStatsCalls = 0;
    core::StorageStats storageStats() const override {
        ++storageStatsCalls;
        if (overrideTotalBytes > 0u) return {overrideTotalBytes, overrideUsedBytes, true, false};
        return {kMaxNodes * kMaxBytes, 0u, true, false};
    }

private:
    struct Node {
        bool used = false;
        bool isDir = false;
        uint32_t size = 0;
        char path[vfs::MountTable::kMaxPathLen]{};
        uint8_t data[kMaxBytes]{};
    };
    class Writer final : public core::IStreamWriter {
    public:
        void begin(SimBackend* o, const char* p) {
            TEST_ASSERT_FALSE_MESSAGE(active_, "LittleFS already has a streaming writer");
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
        SimBackend* o_ = nullptr;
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

class FakeSdStorage final : public core::ISdStorage {
public:
    core::SdTableState state = core::SdTableState::kReady;
    core::PartitionInfo parts[4]{};
    uint8_t count = 0u;
    core::SdTableState tableState() const override { return state; }
    uint8_t partitionCount() const override { return count; }
    bool partitionAt(uint8_t index, core::PartitionInfo& out) const override {
        if (index >= count) return false;
        out = parts[index];
        return true;
    }
    bool anyMounted() const override {
        if (state != core::SdTableState::kReady) return false;
        for (uint8_t i = 0; i < count; ++i) {
            if (parts[i].state == core::PartitionState::kMounted) return true;
        }
        return false;
    }
    void refresh() override {
        ++refreshCalls;
        if (state == core::SdTableState::kUnprobed) state = core::SdTableState::kReady;
    }
    uint32_t refreshCalls = 0u;
    void refreshStorageStats() override { ++refreshStorageStatsCalls; }
    uint32_t refreshStorageStatsCalls = 0u;
    SimBackend* boundBackend = nullptr;
    void setReadOnly(bool ro) override {
        for (uint8_t i = 0; i < count; ++i) parts[i].readOnly = ro;
        if (boundBackend) boundBackend->readOnly = ro;
    }
};

class NullPanel final : public core::IPanel {
public:
    bool init() override { return true; }
    bool isBusy() const override { return busy; }
    bool pollComplete() override { return !busy; }
    bool flush(const uint8_t*, uint16_t, uint16_t, bool, core::RefreshMode mode, core::Rect dirty) override {
        ++flushes;
        lastMode = mode;
        lastDirty = dirty;
        return true;
    }
    void setInverted(bool) override {}
    void powerOff() override {}
    core::Status hibernate() override { return core::Status::Ok(); }
    bool busy = false;
    uint32_t flushes = 0;
    core::RefreshMode lastMode = core::RefreshMode::kNone;
    core::Rect lastDirty{};
};

size_t buildTestRfnt(uint8_t* out, size_t cap) {
    gfx::RfntHeader hdr{};
    std::memcpy(hdr.magic, "RFNT", 4);
    hdr.version = 1;
    hdr.pixelSize = 16;
    hdr.lineHeight = 18;
    hdr.ascent = 14;
    hdr.glyphCount = 2;
    const uint32_t baseOff = sizeof(gfx::RfntHeader) + 2u * sizeof(gfx::RfntGlyphEntry);
    const uint8_t bmpA[8] = {0x18, 0x24, 0x42, 0x7E, 0x42, 0x42, 0x42, 0x00};
    const uint8_t bmpHan[32] = {
        0xFF, 0xFF, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01,
        0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01,
        0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01,
        0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0xFF, 0xFF,
    };
    gfx::RfntGlyphEntry entries[2]{};
    entries[0] = {0x41u, baseOff, 8, 8, 8, 2};
    entries[1] = {0x9FA0u, baseOff + 8u, 16, 16, 16, 0};
    const size_t total = baseOff + 8u + sizeof(bmpHan);
    if (total > cap) return 0u;
    std::memcpy(out, &hdr, sizeof(hdr));
    std::memcpy(out + sizeof(hdr), entries, sizeof(entries));
    std::memcpy(out + baseOff, bmpA, 8u);
    std::memcpy(out + baseOff + 8u, bmpHan, sizeof(bmpHan));
    return total;
}

}  // namespace

void setUp() {}
void tearDown() {}

namespace {
constexpr char kFeed[] = "https://example.invalid/feed";

// A7RSS1 test packet. Using short lines makes page offsets predictable even
// without a full CJK font, and exercises line endings and multi-byte splits.
size_t makeRssPacket(char (&data)[4096], unsigned count = 2) {
    size_t offset = (count + 1) * 80;
    for (unsigned i = 0; i < count; ++i) {
        const size_t start = offset;
        for (unsigned line = 0; line < (i ? 1u : 92u); ++line) {
            offset += std::snprintf(data + offset, sizeof(data) - offset, "%02u  InkSlip  阅读\r\n", line);
        }
        char row[81];
        const int n = std::snprintf(row, sizeof(row), "%06u %05u 12-25 %-60s\n", unsigned(start),
                                    unsigned(offset - start), i ? "Second" : "First");
        TEST_ASSERT_EQUAL_INT(80, n);
        std::memcpy(data + 80 * (i + 1), row, 80);
    }
    char header[81];
    std::snprintf(header, sizeof(header), "A7RSS1 %02u %06u %-62s\n", count, unsigned(offset), "Daily");
    TEST_ASSERT_LESS_THAN_UINT(sizeof(data), offset);
    std::memcpy(data, header, 80);
    return offset;
}

bool publish(vfs::MountTable& fs, const char* bytes, size_t n,
             const char* id = nullptr, uint8_t bank = 0) {
    services::RssUpdate update;
    char rows[sizeof(services::RssIndex::rows)];
    if (!update.begin(fs, kFeed, id, bank) ||
        !update.append(reinterpret_cast<const uint8_t*>(bytes), n) ||
        !update.finish(kFeed, rows, sizeof(rows))) return false;
    char scratch[23];
    for (unsigned i = 0; i < 512; ++i) {
        const auto result = update.verifyStep(0, scratch, sizeof(scratch));
        if (result != services::RssUpdate::Result::kPending)
            return result == services::RssUpdate::Result::kPublished;
    }
    return false;
}

void seedRss(vfs::MountTable& fs) {
    services::RssConfig cfg{};
    std::strcpy(cfg.relay, "http://relay.invalid/");
    std::snprintf(cfg.feeds, sizeof(cfg.feeds), "Daily|%s|More|https://example.invalid/other", kFeed);
    TEST_ASSERT_TRUE(cfg.save(fs));
    char packet[4096];
    const auto n = makeRssPacket(packet);
    TEST_ASSERT_TRUE(publish(fs, packet, n));
}

template <uint16_t W, uint16_t H>
void checkRssReading(uint8_t locale, services::FileManagerMode mode) {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash, false));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    rt.config().locale = locale;
    rt.config().fileManagerMode = static_cast<uint8_t>(mode);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<W, H> fb, reference;
    auto canvas = fb.makeCanvas();
    auto full = reference.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 100;
    rt.start(canvas.bounds(), now);
    auto check = [&]() {
        rt.tick(++now);
        rt.render(canvas, font, panel);
        rt.compositor().invalidateFull(false);
        rt.render(full, font, panel);
        TEST_ASSERT_EQUAL_MEMORY(full.data(), canvas.data(), canvas.bufferBytes());
        return core::checksum32(canvas.data(), canvas.bufferBytes());
    };
    using core::Action;
    auto act = [&](Action a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        return check();
    };
    check();
    act(Action::kConfirm);
    const auto root = act(Action::kPrev);
    const auto empty = act(Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.arena().rss());
    TEST_ASSERT_EQUAL_UINT(0, rt.arena().rss()->count);
    TEST_ASSERT_EQUAL_UINT32(root, act(Action::kBack));
    seedRss(fs);
    const auto feeds = act(Action::kConfirm);
    TEST_ASSERT_NOT_EQUAL(empty, feeds);
    TEST_ASSERT_NOT_EQUAL(feeds, act(Action::kNext));
    TEST_ASSERT_EQUAL_UINT32(feeds, act(Action::kPrev));
    const auto list = act(Action::kConfirm);
    auto& ws = *rt.arena().rss();
    TEST_ASSERT_EQUAL_UINT(2, ws.index.count);
    TEST_ASSERT_EQUAL_STRING("First", ws.index.title(0));
    TEST_ASSERT_EQUAL_STRING("12-25", ws.index.date(0));
    TEST_ASSERT_EQUAL_UINT(1, ws.list.selected());
    const auto first = act(Action::kConfirm);
    TEST_ASSERT_TRUE(ws.reading);
    TEST_ASSERT_FALSE(ws.font.isOpen());
    TEST_ASSERT_GREATER_THAN_UINT(0, ws.page.lineCount);
    TEST_ASSERT_NOT_EQUAL(list, first);
    const auto firstTip = act(Action::kPrev);
    TEST_ASSERT_NOT_EQUAL(first, firstTip);  // First-page Toast feedback.
    now += 3000;
    TEST_ASSERT_EQUAL_UINT32(first, check());
    const auto second = act(Action::kNext);
    TEST_ASSERT_NOT_EQUAL(first, second);
    TEST_ASSERT_EQUAL_UINT32(first, act(Action::kPrev));
    uikit::ConfirmDialog dialog(99, "RSS", "Test");
    rt.compositor().setOverlay(&dialog);
    TEST_ASSERT_NOT_EQUAL(first, check());
    TEST_ASSERT_EQUAL_UINT32(first, act(Action::kBack));
    rt.compositor().showToast("Test", now, 5);
    TEST_ASSERT_NOT_EQUAL(first, check());
    now += 10;
    TEST_ASSERT_EQUAL_UINT32(first, check());
    TEST_ASSERT_EQUAL_UINT32(list, act(Action::kBack));
    act(Action::kConfirm);
    for (unsigned i = 0; i < 60 && ws.list.selected() == 1; ++i) act(Action::kNext);
    now += 3000;
    check();
    TEST_ASSERT_TRUE(ws.reading);
    TEST_ASSERT_EQUAL_UINT(2, ws.list.selected());
    TEST_ASSERT_EQUAL_UINT(ws.index.offsets[2], ws.next);
    act(Action::kNext);
    now += 3000;
    const auto selected2 = check();
    TEST_ASSERT_FALSE(ws.reading);
    TEST_ASSERT_EQUAL_UINT32(list, act(Action::kPrev));
    TEST_ASSERT_NOT_EQUAL(first, selected2);
    act(Action::kConfirm);
    act(Action::kConfirm);
    now += 3000;
    check();
    TEST_ASSERT_EQUAL_UINT32(selected2, act(Action::kBack));
    TEST_ASSERT_EQUAL_UINT32(feeds, act(Action::kBack));
    act(Action::kNext);
    const auto offline = act(Action::kConfirm);
    TEST_ASSERT_TRUE(ws.offline);
    TEST_ASSERT_EQUAL_UINT(0, ws.index.count);
    TEST_ASSERT_NOT_EQUAL(empty, offline);
    act(Action::kBack);
    TEST_ASSERT_EQUAL_UINT32(feeds, act(Action::kPrev));
    std::strcpy(rt.config().wifiSsid, "sim");
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(ws.phase == runtime::RssPhase::kRequested);
    TEST_ASSERT_EQUAL_UINT32(list, act(Action::kBack));
    act(Action::kPrev);
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(ws.phase == runtime::RssPhase::kRequested);
    ws.phase = runtime::RssPhase::kWaiting;
    check();
    ws.phase = runtime::RssPhase::kDownloading;
    TEST_ASSERT_TRUE(ws.update.begin(fs, kFeed));
    const auto zero = check();
    TEST_ASSERT_TRUE(ws.update.append(reinterpret_cast<const uint8_t*>("bad"), 3));
    TEST_ASSERT_NOT_EQUAL(zero, check());
    TEST_ASSERT_EQUAL_UINT(1u, ws.shownKb);
    TEST_ASSERT_EQUAL_UINT32(list, act(Action::kBack));
    TEST_ASSERT_FALSE(fs.exists(vfs::kRssTempPath));
    TEST_ASSERT_EQUAL_UINT32(first, act(Action::kConfirm));
    TEST_ASSERT_EQUAL_STRING("", rt.config().lastBookPath);
    TEST_ASSERT_EQUAL_UINT(0, rt.config().lastBookOffset);
    const auto gen = rt.arena().generation();
    rt.commands().push(core::Command::simple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    check();
    TEST_ASSERT_NULL(rt.arena().rss());
    TEST_ASSERT_NOT_NULL(rt.arena().transfer());
    rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer));
    rt.processCommands();
    TEST_ASSERT_NOT_EQUAL(feeds, check());  // Entry refresh is visible in the feed list.
    TEST_ASSERT_TRUE(rt.arena().rss()->phase == runtime::RssPhase::kRequested);
    rt.arena().rss()->phase = runtime::RssPhase::kSuccess;
    TEST_ASSERT_EQUAL_UINT32(feeds, check());
    TEST_ASSERT_NOT_EQUAL(gen, rt.arena().generation());
    TEST_ASSERT_EQUAL_UINT32(list, act(Action::kConfirm));
    TEST_ASSERT_EQUAL_UINT32(feeds, act(Action::kBack));
    TEST_ASSERT_EQUAL_UINT32(root, act(Action::kBack));

    // Open the cached list during the initial automatic request and read
    // while a different packet is being verified. Its offsets are private.
    act(Action::kConfirm);
    auto& active = *rt.arena().rss();
    const auto pending = act(Action::kConfirm);
    TEST_ASSERT_NOT_EQUAL(list, pending);
    TEST_ASSERT_EQUAL_UINT(1, active.list.selected());
    TEST_ASSERT_TRUE(active.update.begin(fs, kFeed));
    char packet[4096];
    auto length = makeRssPacket(packet, 1);
    TEST_ASSERT_TRUE(active.update.append(reinterpret_cast<uint8_t*>(packet), length));
    auto& scratch = active.window.bytes;
    TEST_ASSERT_TRUE(active.update.finish(kFeed, scratch, sizeof(scratch)));
    active.phase = runtime::RssPhase::kChecking;
    act(Action::kNext);
    TEST_ASSERT_EQUAL_UINT(2, active.list.selected());
    TEST_ASSERT_EQUAL_STRING("Second", active.index.title(1));
    uint8_t bundled[256]{};
    const size_t bundledLen = buildTestRfnt(bundled, sizeof(bundled));
    TEST_ASSERT_TRUE(fs.mkdir("/usr/fonts"));
    TEST_ASSERT_TRUE(fs.writeAll(vfs::kSystemReadingFont, bundled, bundledLen));
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(active.reading);
    TEST_ASSERT_TRUE(active.font.isOpen());
    TEST_ASSERT_EQUAL_UINT8(16u, active.font.pixelSize());
    TEST_ASSERT_TRUE(active.phase == runtime::RssPhase::kIdle);
    TEST_ASSERT_FALSE(fs.exists(vfs::kRssTempPath));
    TEST_ASSERT_EQUAL_UINT32(selected2, act(Action::kBack));
    TEST_ASSERT_EQUAL_UINT32(feeds, act(Action::kBack));
    TEST_ASSERT_EQUAL_UINT32(list, act(Action::kConfirm));  // No automatic retry.

    // A retry can fail without taking focus or covering the cached titles.
    act(Action::kPrev);
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(active.update.begin(fs, kFeed));
    active.phase = runtime::RssPhase::kDownloading;
    act(Action::kNext);
    act(Action::kNext);
    active.phase = runtime::RssPhase::kFailed;
    const auto failed = check();
    TEST_ASSERT_NOT_EQUAL(selected2, failed);
    TEST_ASSERT_EQUAL_UINT(2, active.list.selected());
    TEST_ASSERT_FALSE(active.update.writing());
    TEST_ASSERT_FALSE(fs.exists(vfs::kRssTempPath));
    act(Action::kNext);
    act(Action::kConfirm);
    act(Action::kNext);
    act(Action::kNext);
    length = makeRssPacket(packet);
    std::memcpy(packet + 80 + 19, "Second", 6);
    std::memcpy(packet + 160 + 19, "First ", 6);
    TEST_ASSERT_TRUE(publish(fs, packet, length));
    active.phase = runtime::RssPhase::kSuccess;
    act(Action::kConfirm);  // Queued against the previous packet.
    TEST_ASSERT_FALSE(active.reading);
    TEST_ASSERT_EQUAL_UINT(1, active.list.selected());
    TEST_ASSERT_EQUAL_STRING("Second", active.index.title(0));
    TEST_ASSERT_EQUAL_UINT32(feeds, act(Action::kBack));
    TEST_ASSERT_EQUAL_UINT32(root, act(Action::kBack));

    // Failure in the background remains visible and offers an explicit retry.
    act(Action::kConfirm);
    rt.arena().rss()->phase = runtime::RssPhase::kFailed;
    TEST_ASSERT_NOT_EQUAL(feeds, check());
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(rt.arena().rss()->phase == runtime::RssPhase::kIdle);
    act(Action::kBack);
    act(Action::kBack);
    act(Action::kConfirm);
    act(Action::kNext);
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(rt.arena().rss()->phase == runtime::RssPhase::kRequested);
    TEST_ASSERT_EQUAL_UINT(1, rt.arena().rss()->slot);
    TEST_ASSERT_EQUAL_UINT(0, rt.arena().rss()->index.count);
    rt.arena().rss()->phase = runtime::RssPhase::kFailed;
    TEST_ASSERT_NOT_EQUAL(offline, check());
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(rt.arena().rss()->phase == runtime::RssPhase::kRequested);
    TEST_ASSERT_TRUE(rt.arena().rss()->update.begin(fs, kFeed));
    act(Action::kHome);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    TEST_ASSERT_FALSE(fs.exists(vfs::kRssTempPath));

    // A7RSS2 directory and two articles deliberately share their display metadata.
    const auto header = [](unsigned count, unsigned size) {
        char line[81];
        std::snprintf(line, sizeof(line), "A7RSS2 %02u %06u %62s\n", count, size, "");
        return std::string(line);
    };
    const auto row = [](const char* id) {
        return std::string(id) + " 12-25 News" + std::string(56, ' ') + "\n";
    };
    const auto one = row("article-0001"), two = row("article-0002");
    const auto directory = header(2, 240) + one + two;
    const auto body = header(1, 166) + one + "Hello\n";
    const auto other = header(1, 166) + two + "World\n";
    TEST_ASSERT_TRUE(publish(fs, directory.data(), directory.size()));
    const auto duplicate = header(2, 240) + one + one;
    TEST_ASSERT_FALSE(publish(fs, duplicate.data(), duplicate.size()));
    TEST_ASSERT_FALSE(publish(fs, body.data(), body.size()));
    TEST_ASSERT_FALSE(publish(fs, directory.data(), directory.size(), "article-0001", 1));
    TEST_ASSERT_FALSE(publish(fs, other.data(), other.size(), "article-0001", 1));

    auto enter = [&]() {
        rt.commands().push(core::Command::pushApp(core::AppId::kRss));
        rt.processCommands();
        check();
        act(Action::kConfirm);
        TEST_ASSERT_TRUE(rt.arena().rss()->index.onDemand());
    };
    enter();
    auto& lazy = *rt.arena().rss();
    TEST_ASSERT_NULL(lazy.requestedId());
    act(Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("article-0001", lazy.requestedId());
    TEST_ASSERT_TRUE(lazy.update.begin(fs, kFeed, lazy.requestedId(), lazy.fetchingBank));
    lazy.phase = runtime::RssPhase::kDownloading;
    act(Action::kNext);
    TEST_ASSERT_EQUAL_UINT(1, lazy.list.selected());
    const auto titles = act(Action::kBack);
    TEST_ASSERT_EQUAL_UINT(0, lazy.fetchingBank);
    TEST_ASSERT_FALSE(fs.exists(vfs::kRssTempPath));
    act(Action::kConfirm);
    lazy.phase = runtime::RssPhase::kFailed;
    check();
    now += 3000;
    TEST_ASSERT_EQUAL_UINT32(titles, check());

    auto deliver = [&](const std::string& data) {
        TEST_ASSERT_TRUE(lazy.phase == runtime::RssPhase::kRequested);
        TEST_ASSERT_TRUE(publish(fs, data.data(), data.size(), lazy.requestedId(), lazy.fetchingBank));
        lazy.phase = runtime::RssPhase::kSuccess;
        check();
        TEST_ASSERT_TRUE(lazy.reading);
        TEST_ASSERT_EQUAL_UINT(6, lazy.article.end - lazy.article.start);
        TEST_ASSERT_EQUAL_MEMORY(data.data() + 160, lazy.window.bytes, 6);
    };
    act(Action::kConfirm);
    deliver(body);
    act(Action::kNext);
    TEST_ASSERT_EQUAL_STRING("article-0002", lazy.requestedId());
    deliver(other);
    act(Action::kBack);
    act(Action::kNext);
    act(Action::kConfirm);
    act(Action::kPrev);  // Focus article 2 while the directory is refreshing.
    const auto reversed = header(2, 240) + two + one;
    TEST_ASSERT_TRUE(publish(fs, reversed.data(), reversed.size()));
    lazy.phase = runtime::RssPhase::kSuccess;
    check();
    TEST_ASSERT_EQUAL_UINT(1, lazy.list.selected());
    act(Action::kHome);

    // Both exact IDs still open after an offline restart and a reorder.
    rt.config().wifiSsid[0] = 0;
    enter();
    for (const auto* expected : {"World\n", "Hello\n"}) {
        act(Action::kConfirm);
        const auto& cached = *rt.arena().rss();
        TEST_ASSERT_TRUE(cached.reading && cached.phase == runtime::RssPhase::kIdle);
        TEST_ASSERT_EQUAL_MEMORY(expected, cached.window.bytes, 6);
        act(Action::kBack);
        act(Action::kNext);
    }
    act(Action::kHome);
}
}  // namespace

void test_rss_offline_reading_navigation_and_redraw() {
    checkRssReading<296, 128>(0, services::FileManagerMode::kSimple);
    checkRssReading<400, 300>(1, services::FileManagerMode::kDirectory);
}

void test_boot_rss_visits_each_feed_once_and_yields_to_foreground() {
    using runtime::RssPhase;
    using core::AppId;
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    seedRss(fs);
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    apps::registerAllApps(rt);
    rt.start({0, 0, 296, 128}, 100);
    rt.tickBootRssUpdate(2100);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());  // No Wi-Fi selection.
    std::strcpy(rt.config().wifiSsid, "sim");
    auto command = [&](core::Command cmd) {
        TEST_ASSERT_TRUE(rt.commands().push(cmd));
        rt.processCommands();
    };
    command(core::Command::pushApp(AppId::kFiles));
    rt.tickBootRssUpdate(2200);
    TEST_ASSERT_NOT_NULL(rt.arena().files());
    command(core::Command::simple(core::CommandType::kGoHome));
    rt.tickBootRssUpdate(2300);
    auto* ws = rt.arena().rss();
    TEST_ASSERT_NOT_NULL(ws);
    TEST_ASSERT_EQUAL_UINT(2, ws->count);
    TEST_ASSERT_EQUAL_UINT(0, ws->slot);
    TEST_ASSERT_TRUE(ws->phase == RssPhase::kRequested);
    ws->phase = RssPhase::kFailed;
    rt.tickBootRssUpdate(2400);
    TEST_ASSERT_EQUAL_UINT(1, ws->slot);
    TEST_ASSERT_TRUE(ws->phase == RssPhase::kRequested);

    uint32_t now = 2500;
    for (const auto app : {AppId::kReader, AppId::kFiles, AppId::kTransfer}) {
        ws->phase = RssPhase::kDownloading;
        TEST_ASSERT_TRUE(ws->update.begin(fs, ws->feeds[1].url));
        const auto generation = rt.arena().generation();
        command(core::Command::pushApp(app));
        TEST_ASSERT_TRUE(rt.arena().owner() == app);
        TEST_ASSERT_TRUE(rt.arena().generation() != generation);
        TEST_ASSERT_TRUE(services::ConfigStore::save(fs, rt.config()));  // Writer released.
        rt.tickBootRssUpdate(++now);
        TEST_ASSERT_TRUE(rt.arena().owner() == app);
        command(core::Command::simple(core::CommandType::kGoHome));
        rt.tickBootRssUpdate(++now);
        TEST_ASSERT_FALSE(rt.arena().hasOwner());
        now += 5000;
        rt.tickBootRssUpdate(now);
        ws = rt.arena().rss();
        TEST_ASSERT_NOT_NULL(ws);
        TEST_ASSERT_EQUAL_UINT(1, ws->slot);
        TEST_ASSERT_TRUE(ws->phase == RssPhase::kRequested);
    }

    // Publish the second feed through the same writer and validator used on device.
    char packet[4096];
    const auto size = makeRssPacket(packet, 1);
    const auto* url = ws->feeds[ws->slot].url;
    TEST_ASSERT_TRUE(ws->update.begin(fs, url));
    TEST_ASSERT_TRUE(ws->update.append(reinterpret_cast<const uint8_t*>(packet), size));
    TEST_ASSERT_TRUE(ws->update.finish(url, ws->window.bytes, sizeof(ws->window.bytes)));
    ws->phase = RssPhase::kChecking;
    for (int i = 0; i < 10 && ws->phase == RssPhase::kChecking; ++i) {
        rt.tickBootRssUpdate(++now);
        TEST_ASSERT_EQUAL_PTR(ws, rt.arena().rss());
        auto result = ws->update.verifyStep(ws->slot, ws->window.bytes, 512);
        if (result == services::RssUpdate::Result::kPublished) ws->phase = RssPhase::kSuccess;
    }
    TEST_ASSERT_TRUE(ws->phase == RssPhase::kSuccess);
    rt.tickBootRssUpdate(++now);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    rt.tickBootRssUpdate(UINT32_MAX);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    services::RssIndex index{};
    char path[24];
    services::rssCachePath(1, path);
    TEST_ASSERT_TRUE(index.open(fs, path, "https://example.invalid/other"));
    TEST_ASSERT_EQUAL_UINT(1, index.count);
    services::rssCachePath(0, path);
    TEST_ASSERT_TRUE(index.open(fs, path, kFeed));
    TEST_ASSERT_EQUAL_UINT(2, index.count);
}

void test_boot_rss_releases_writer_for_visible_rss_config_and_sleep() {
    for (const auto action : {core::CommandType::kPushApp, core::CommandType::kSaveConfig,
                              core::CommandType::kSleep}) {
        SimBackend flash;
        vfs::MountTable fs;
        TEST_ASSERT_TRUE(fs.mount("/", &flash));
        seedRss(fs);
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapWifi);
        apps::registerAllApps(rt);
        std::strcpy(rt.config().wifiSsid, "sim");
        rt.config().startupScreen = static_cast<uint8_t>(services::StartupScreen::kLast);
        rt.start({0, 0, 296, 128}, UINT32_MAX - 999u);
        rt.commands().push(core::Command::pushApp(core::AppId::kClock));
        rt.processCommands();
        rt.tickBootRssUpdate(999);
        TEST_ASSERT_FALSE(rt.arena().hasOwner());
        rt.tickBootRssUpdate(1000);
        auto* ws = rt.arena().rss();
        TEST_ASSERT_NOT_NULL(ws);
        ws->phase = runtime::RssPhase::kSuccess;
        rt.tickBootRssUpdate(1100);
        TEST_ASSERT_EQUAL_UINT(1, ws->slot);
        const auto gen = rt.arena().generation();
        ws->phase = runtime::RssPhase::kDownloading;
        TEST_ASSERT_TRUE(ws->update.begin(fs, ws->feeds[1].url));
        if (action == core::CommandType::kSleep) {
            TEST_ASSERT_TRUE(rt.prepareForSleep(core::SleepReason::kManual));
            TEST_ASSERT_FALSE(rt.arena().hasOwner());
            services::Config loaded{};
            TEST_ASSERT_TRUE(services::ConfigStore::load(fs, loaded));
            TEST_ASSERT_EQUAL_UINT(static_cast<uint8_t>(core::AppId::kClock), loaded.lastApp);
        } else if (action == core::CommandType::kSaveConfig) {
            rt.commands().push(core::Command::simple(action));
            rt.processCommands();
            TEST_ASSERT_TRUE(rt.lastError().ok());
            TEST_ASSERT_FALSE(rt.arena().hasOwner());
            rt.tickBootRssUpdate(1200);
            TEST_ASSERT_FALSE(rt.arena().hasOwner());
            rt.tickBootRssUpdate(6199);
            TEST_ASSERT_FALSE(rt.arena().hasOwner());
            rt.tickBootRssUpdate(6200);
            auto* retry = rt.arena().rss();
            TEST_ASSERT_NOT_NULL(retry);
            TEST_ASSERT_EQUAL_UINT(1, retry->slot);
            TEST_ASSERT_TRUE(retry->phase == runtime::RssPhase::kRequested);
        } else {
            rt.commands().push(core::Command::pushApp(core::AppId::kRss));
            rt.processCommands();
            rt.tickBootRssUpdate(1200);
            TEST_ASSERT_TRUE(rt.arena().generation() != gen);
            auto* visible = rt.arena().rss();
            TEST_ASSERT_NOT_NULL(visible);
            TEST_ASSERT_EQUAL_UINT(0, visible->slot);
            TEST_ASSERT_TRUE(visible->phase == runtime::RssPhase::kRequested);
            TEST_ASSERT_FALSE(visible->update.writing());
            TEST_ASSERT_TRUE(visible->update.begin(fs, kFeed));
            rt.commands().push(core::Command::simple(core::CommandType::kGoHome));
            rt.processCommands();
            rt.tickBootRssUpdate(15000);
            TEST_ASSERT_FALSE(rt.arena().hasOwner());
        }
        TEST_ASSERT_FALSE(fs.exists(vfs::kRssTempPath));
    }
}

void test_boot_rss_foreground_visit_ends_pass_even_when_radio_is_busy() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    seedRss(fs);
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    apps::registerAllApps(rt);
    std::strcpy(rt.config().wifiSsid, "sim");
    rt.start({0, 0, 296, 128}, 0);

    // The platform skips tickBootRssUpdate while another service owns the radio.
    rt.commands().pushApp(core::AppId::kRss);
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.arena().rss());
    TEST_ASSERT_TRUE(rt.arena().rss()->phase == runtime::RssPhase::kRequested);
    rt.commands().pushSimple(core::CommandType::kGoHome);
    rt.processCommands();
    rt.tickBootRssUpdate(10000);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
}

void test_rss_download_shares_writer_with_deferred_last_app_and_sleep() {
    for (bool sleepDuringDownload : {false, true}) {
        SimBackend flash;
        vfs::MountTable fs;
        TEST_ASSERT_TRUE(fs.mount("/", &flash, false));
        seedRss(fs);
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapWifi);
        apps::registerAllApps(rt);
        rt.config().startupScreen = static_cast<uint8_t>(services::StartupScreen::kLast);
        std::strcpy(rt.config().wifiSsid, "sim");
        rt.start({0, 0, 296, 128}, 100);
        using core::Action;
        for (auto action : {Action::kConfirm, Action::kPrev, Action::kConfirm, Action::kConfirm}) {
            rt.dispatchEvent(core::Event::makeAction(action, 200));
        }
        auto* ws = rt.arena().rss();
        TEST_ASSERT_NOT_NULL(ws);
        TEST_ASSERT_TRUE(ws->phase == runtime::RssPhase::kRequested);
        ws->phase = runtime::RssPhase::kDownloading;
        TEST_ASSERT_TRUE(ws->update.begin(fs, kFeed));
        char packet[4096];
        const auto n = makeRssPacket(packet, 1);
        const auto* data = reinterpret_cast<const uint8_t*>(packet);
        TEST_ASSERT_TRUE(ws->update.append(data, 80));
        if (sleepDuringDownload) {
            flash.failRename = true;
            TEST_ASSERT_FALSE(rt.prepareForSleep(core::SleepReason::kManual));
            TEST_ASSERT_FALSE(rt.sleepRequested());
            TEST_ASSERT_TRUE(ws->phase == runtime::RssPhase::kIdle);
            TEST_ASSERT_EQUAL_UINT(2, ws->index.count);
            flash.failRename = false;
            TEST_ASSERT_TRUE(rt.prepareForSleep(core::SleepReason::kManual));
        } else {
            rt.tick(5200);  // Files has been pending for five seconds.
            TEST_ASSERT_EQUAL_UINT(0, rt.config().lastApp);
            TEST_ASSERT_TRUE(ws->update.append(data + 80, n - 80));
            TEST_ASSERT_TRUE(ws->update.finish(kFeed, ws->window.bytes, sizeof(ws->window.bytes)));
            TEST_ASSERT_EQUAL_UINT(2, ws->index.count);  // The visible list is still the old packet.
            ws->phase = runtime::RssPhase::kChecking;
            rt.tick(5300);
            TEST_ASSERT_TRUE(ws->update.verifyStep(0, packet, sizeof(packet)) ==
                             services::RssUpdate::Result::kPublished);
            ws->phase = runtime::RssPhase::kSuccess;
            rt.tick(5400);
            TEST_ASSERT_EQUAL_UINT(1, ws->index.count);
        }
        TEST_ASSERT_FALSE(fs.exists(vfs::kRssTempPath));
        services::Config loaded{};
        TEST_ASSERT_TRUE(services::ConfigStore::load(fs, loaded));
        TEST_ASSERT_EQUAL_UINT(static_cast<uint8_t>(core::AppId::kFiles), loaded.lastApp);
    }
}

void test_rss_update_validation_preserves_previous_feed() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash, false));
    seedRss(fs);
    char path[24], packet[4096];
    services::rssCachePath(0, path);
    services::RssIndex index{};
    TEST_ASSERT_FALSE(index.open(fs, path, "https://example.invalid/changed"));
    TEST_ASSERT_FALSE(vfs::isUserVisiblePath(path));
    TEST_ASSERT_FALSE(vfs::isUserVisiblePath(vfs::kRssStatePath));
    const auto n = makeRssPacket(packet);
    uint8_t original[4096], current[4096];
    const size_t size = fs.readAt(path, 0, original, sizeof(original));
    auto unchanged = [&]() {
        TEST_ASSERT_FALSE(fs.exists(vfs::kRssTempPath));
        TEST_ASSERT_EQUAL_UINT(size, fs.readAt(path, 0, current, sizeof(current)));
        TEST_ASSERT_EQUAL_MEMORY(original, current, size);
    };
    TEST_ASSERT_FALSE(publish(fs, packet, n - 1));
    for (int pos : {0, 7, 10, 79, 80, 87, 99, 159, 160, 240, int(n - 1)}) {
        const char saved = packet[pos];
        packet[pos] = static_cast<char>(0xff);
        TEST_ASSERT_FALSE(publish(fs, packet, n));
        packet[pos] = saved;
        unchanged();
    }
    services::RssUpdate update;
    TEST_ASSERT_TRUE(update.begin(fs, kFeed));
    TEST_ASSERT_TRUE(update.append(reinterpret_cast<const uint8_t*>(packet), n));
    char small[80];
    TEST_ASSERT_FALSE(update.finish(kFeed, small, sizeof(small)));
    unchanged();
    TEST_ASSERT_TRUE(update.begin(fs, kFeed));
    TEST_ASSERT_FALSE(update.append(original, sizeof(original))); // Full storage
    unchanged();
    flash.failRename = true;
    TEST_ASSERT_FALSE(publish(fs, packet, n));
    flash.failRename = false;
    unchanged();
    const size_t zero = makeRssPacket(packet, 0);
    TEST_ASSERT_FALSE(publish(fs, packet, zero));
    unchanged();
    const size_t maxItems = makeRssPacket(packet, 20);
    TEST_ASSERT_TRUE(publish(fs, packet, maxItems));
    TEST_ASSERT_TRUE(index.open(fs, path, kFeed));
    TEST_ASSERT_EQUAL_UINT(20, index.count);
}

void test_rss_config_validation_backup_and_write_only_key() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash, false));
    services::RssConfig cfg{};
    TEST_ASSERT_TRUE(services::parseRssJson(
        R"({"relay":"http://example.invalid/","feeds":"Test|https://example.invalid/feed","key":"sample"})", cfg));
    TEST_ASSERT_TRUE(cfg.save(fs));
    TEST_ASSERT_TRUE(services::parseRssJson(
        R"({"relay":"http://example.invalid/","feeds":"Daily|https://example.invalid/feed","key":""})", cfg));
    TEST_ASSERT_EQUAL_STRING("sample", cfg.key);
    TEST_ASSERT_TRUE(cfg.save(fs));
    services::ChunkedJsonWriter<128> json;
    char result[128]{};
    json.begin([](void* out, const char* data, size_t n) {
        if (n >= 128) return false;
        std::memcpy(out, data, n);
        return true;
    }, result);
    services::writeRssJson(cfg, json);
    TEST_ASSERT_TRUE(json.finish());
    TEST_ASSERT_EQUAL_STRING(R"({"relay":"http://example.invalid/","feeds":"Daily|https://example.invalid/feed"})", result);
    TEST_ASSERT_TRUE(services::parseRssJson(
        R"({"relay":"http://new.invalid/","feeds":"New|https://example.invalid/"})", cfg));
    TEST_ASSERT_EQUAL_STRING("", cfg.key);
    TEST_ASSERT_FALSE(services::parseRssJson(R"({"relay":"http://bad/?","feeds":"x|http://a"})", cfg));
    TEST_ASSERT_FALSE(services::parseRssJson(R"({"relay":"http://ok/","feeds":"x|file:///path"})", cfg));
    TEST_ASSERT_FALSE(services::parseRssJson(R"({"relay":"http://ok/","feeds":"x|http://a","key":"a\nb"})", cfg));
    TEST_ASSERT_FALSE(services::parseRssJson(R"({"relay":"","relay":"","feeds":""})", cfg));
    TEST_ASSERT_TRUE(fs.writeAll(vfs::kRssStatePath, reinterpret_cast<const uint8_t*>("bad"), 3));
    TEST_ASSERT_TRUE(cfg.load(fs));
    TEST_ASSERT_EQUAL_STRING("Test|https://example.invalid/feed", cfg.feeds);
}

void test_all_8_apps_navigation_and_standby_on_dual_viewports() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    const char* sampleBook =
        "Chapter 1 Beginning\n"
        "InkSlip v2 renders cleanly on both 296x128 and 400x300 viewports with zero heap.\n"
        "Each app module is registered in AppRegistry and driven exclusively by semantic Actions.\n";
    TEST_ASSERT_TRUE(vfs.writeAll("/books/hello.txt",
                                  reinterpret_cast<const uint8_t*>(sampleBook),
                                  std::strlen(sampleBook)));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi | core::kCapRtc | core::kCapTempHumi);
    apps::registerAllApps(rt);
    TEST_ASSERT_EQUAL_UINT(8u, rt.registry().count());

    static gfx::StaticFramebuffer<400, 300> fb42;
    gfx::Canvas c42 = fb42.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;

    rt.start(c42.bounds(), 1000u);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kLauncher),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
    rt.render(c42, font, panel);
    TEST_ASSERT_GREATER_THAN_UINT32(0u, panel.flushes);

    // Confirm on first tile (Files) -> Internal Storage -> /books -> open hello.txt -> ReaderScreen
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1100u));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kFiles),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1150u));  // enter Internal Storage
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1200u));  // enter /books
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1300u));  // open ActionSheet on hello.txt
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1350u));  // confirm item 0 (Open)
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kReader),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
    rt.render(c42, font, panel);

    // Home -> cycle through Clock, Weather, Transfer, Settings cleanly
    rt.dispatchEvent(core::Event::makeAction(core::Action::kHome, 1400u));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kLauncher),
                            static_cast<uint8_t>(rt.topScreen()->appId()));

    const core::AppId visitIds[] = {
        core::AppId::kClock, core::AppId::kWeather, core::AppId::kTransfer, core::AppId::kSettings
    };
    for (core::AppId id : visitIds) {
        rt.commands().push(core::Command::pushApp(id));
        rt.processCommands();
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(id), static_cast<uint8_t>(rt.topScreen()->appId()));
        rt.render(c42, font, panel);
        rt.dispatchEvent(core::Event::makeAction(core::Action::kBack, 1600u));
    }

    // StandbyScreen MemoSlip rendering on 296x128 viewport
    vfs::VfsRecordStore memoRec(vfs, vfs::kMemoSlipStatePath);
    services::MemoSlip slip{};
    std::snprintf(slip.title, sizeof(slip.title), "InkSlip");
    std::snprintf(slip.body, sizeof(slip.body), "Out for lunch");
    std::snprintf(slip.qrPayload, sizeof(slip.qrPayload), "https://inkslip.local");
    TEST_ASSERT_TRUE(services::MemoSlipStore::save(memoRec, slip));

    static gfx::StaticFramebuffer<296, 128> fb29;
    gfx::Canvas c29 = fb29.makeCanvas();
    rt.config().standbyMode = static_cast<uint8_t>(services::StandbyMode::kMemoSlip);
    apps::renderStandbyScreen(c29, font, rt.config(), rt.state(), vfs, core::SleepReason::kManual);
    int ink = 0;
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 296; ++x) {
            if (c29.getPixel(x, y)) ++ink;
        }
    }
    TEST_ASSERT_GREATER_THAN_INT(100, ink);

    // A7-compatible legacy BMP fallback remains available when the configured
    // wallpaper raw frame is absent. The source is centered in the full panel
    // and decoded without adding a second framebuffer.
    uint8_t bmp[78]{};
    bmp[0] = 'B'; bmp[1] = 'M'; bmp[2] = sizeof(bmp);
    bmp[10] = 54; bmp[14] = 40; bmp[18] = 3; bmp[22] = 2;
    bmp[26] = 1; bmp[28] = 24;
    for (unsigned i = 0; i < 6; ++i) bmp[54 + i] = 255;
    bmp[54 + 8] = bmp[54 + 9] = bmp[54 + 10] = 0;
    bmp[66] = bmp[67] = bmp[68] = 0;
    bmp[69] = bmp[70] = bmp[71] = 255;
    bmp[72] = bmp[73] = bmp[74] = 255;
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kLegacyWallpaperBmpPath, bmp, sizeof(bmp)));
    rt.config().standbyMode = static_cast<uint8_t>(services::StandbyMode::kWallpaper);
    c29.clear(true);
    apps::renderStandbyScreen(c29, font, rt.config(), rt.state(), vfs, core::SleepReason::kManual);
    TEST_ASSERT_TRUE(c29.getPixel(146, 63));
    TEST_ASSERT_TRUE(c29.getPixel(148, 64));
    TEST_ASSERT_FALSE(c29.getPixel(147, 63));
}

void test_i18n_ui_switching_and_reader_experience_features() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));

    // Create a multi-page UTF-8 book (~1600 bytes -> many pages on 296x128).
    char book[1600]{};
    size_t pos = 0;
    for (int i = 1; i <= 32 && pos + 48 < sizeof(book); ++i) {
        pos += static_cast<size_t>(std::snprintf(
            book + pos, sizeof(book) - pos,
            "Line %02d: InkSlip reading test content for pagination.\n", i));
    }
    TEST_ASSERT_TRUE(vfs.writeAll("/books/long.txt",
                                  reinterpret_cast<const uint8_t*>(book), pos));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi | core::kCapRtc | core::kCapTempHumi);
    apps::registerAllApps(rt);

    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;

    rt.start(canvas.bounds(), 1000u);

    // 1. Switch locale in SettingsScreen (default zh-CN -> en) via System group (group 4, item 0 = Language)
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    TEST_ASSERT_EQUAL_STRING("设置", rt.topScreen()->barTitle());
    rt.dispatchEvent(core::Event::makeAction(core::Action::kPrev, 1050u));     // wrap 0 -> 5 (Network)
    rt.dispatchEvent(core::Event::makeAction(core::Action::kPrev, 1065u));     // 5 -> 4 (System)
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1080u));  // enter System group
    TEST_ASSERT_EQUAL_STRING("系统与硬件", rt.topScreen()->barTitle());
    // Item 0 in System group is Language -> Confirm opens OptionPicker -> Next selects English -> Confirm saves
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1100u));
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 1200u));
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1300u));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::LocaleId::kEn), rt.config().locale);
    TEST_ASSERT_EQUAL_STRING("System & Hardware", rt.topScreen()->barTitle());
    rt.dispatchEvent(core::Event::makeAction(core::Action::kBack, 1350u));     // back to Settings root
    TEST_ASSERT_EQUAL_STRING("Settings", rt.topScreen()->barTitle());

    // 2. Open long.txt in ReaderScreen
    rt.commands().push(core::Command::openBook("/books/long.txt"));
    rt.processCommands();
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kReader),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
    auto* rdr = static_cast<apps::ReaderScreen*>(rt.topScreen());
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT32(0u, rdr->currentPage());

    // 3. ReadingRun timer + manual page turns
    rt.tick(61000u);  // +60s active reading
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 62000u));
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT32(1u, rdr->currentPage());
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(60u, rt.readingRun().activeSeconds());
    TEST_ASSERT_EQUAL_UINT32(1u, rt.readingRun().pagesTurned());
    TEST_ASSERT_EQUAL_UINT32(1u, rt.diagnosticsSnapshot().readingRunPages);

    // 4. Enable Auto Page Turn (15s) via Reader Menu -> Layout (idx 2) -> Auto Turn (idx 4, cycles Off->15s) -> Back
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 63000u));  // Menu
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 63100u));     // 1: Jump
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 63200u));     // 2: Layout
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 63400u));  // Open flat Layout view
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 63500u));     // 1: Layout Preset
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 63550u));     // 2: Orientation
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 63600u));     // 3: Status Bar
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 63650u));     // 4: Auto Turn
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 63700u));  // Cycle Off -> 15s
    rt.dispatchEvent(core::Event::makeAction(core::Action::kBack, 63800u));     // Return to body
    TEST_ASSERT_EQUAL_UINT16(15u, rt.autoTurn().intervalSeconds());
    services::Config restored{};
    TEST_ASSERT_TRUE(services::ConfigStore::load(vfs, restored));
    TEST_ASSERT_EQUAL_UINT8(15u, restored.autoTurnIntervalSeconds);

    // First tick enters auto-turn running state; tick +15s turns page automatically!
    rt.tick(64000u);
    TEST_ASSERT_TRUE(rt.autoTurn().isRunning());
    rt.tick(79000u);
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT32(2u, rdr->currentPage());
    TEST_ASSERT_EQUAL_UINT32(2u, rt.readingRun().pagesTurned());

    // Disable auto-turn so remaining tests are deterministic
    rt.autoTurn().setIntervalSeconds(0u, 80000u);

    // 5. Percentage Jump: Menu -> Jump (idx 1) -> Progress Slider (idx 0) -> Next (+5%) -> Confirm
    const uint32_t beforeJumpOff = rdr->currentOffset();
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 81000u));  // Menu
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 81100u));     // 1: Jump
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 81200u));  // Open Jump
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 81300u));  // 0: Progress Slider
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 81400u));     // +5%
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 81500u));     // +10%
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 81600u));     // +15%
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 81700u));     // +20%
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 81800u));  // Apply
    rt.render(canvas, font, panel);
    TEST_ASSERT_GREATER_THAN_UINT32(beforeJumpOff, rdr->currentOffset());

    // Catch up PageIndex to currentOffset so Page Jump can jump back to Page 1
    for (int t = 0; t < 20; ++t) {
        rt.tick(82000u + static_cast<uint32_t>(t) * 100u);
    }

    // 6. Page Number Jump: Menu -> Jump (idx 1) -> Jump to Page (idx 1) -> Prev back to P.1 -> Confirm
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 85000u));  // Menu
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 85100u));     // 1: Jump
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 85200u));  // Open Jump
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 85300u));     // 1: Page Number
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 85400u));  // Open Page Stepper
    for (int k = 0; k < 20; ++k) {
        rt.dispatchEvent(core::Event::makeAction(core::Action::kPrev, 85500u + static_cast<uint32_t>(k) * 10u));
    }
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 86000u));  // Jump to P.1
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT32(0u, rdr->currentPage());
    TEST_ASSERT_EQUAL_UINT32(0u, rdr->currentOffset());

    // 7. Manual Encoding Switch: Menu -> Layout (idx 2) -> Encoding (idx 5) -> cycle Auto->UTF-8->UTF-16LE -> Back
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 87000u));  // Menu
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 87100u));     // 1: Jump
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 87200u));     // 2: Layout
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 87400u));  // Open flat Layout view
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 87500u));     // 1: Layout Preset
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 87550u));     // 2: Orientation
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 87600u));     // 3: Status Bar
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 87650u));     // 4: Auto Turn
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 87700u));     // 5: Encoding
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 87800u));  // Auto -> UTF-8
    rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 87900u));  // UTF-8 -> UTF-16LE
    rt.dispatchEvent(core::Event::makeAction(core::Action::kBack, 88000u));     // Return to body
    rt.render(canvas, font, panel);

    // Verify BookState persisted the encoding preference
    reader::BookRepository repo(vfs);
    reader::TxtDocument checkDoc;
    reader::BookState checkState;
    TEST_ASSERT_TRUE(repo.openBook("/books/long.txt", checkDoc, checkState));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(reader::EncodingPreference::kUtf16LE),
                            static_cast<uint8_t>(checkState.preference()));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(reader::TextEncoding::kUtf16LE),
                            static_cast<uint8_t>(checkDoc.encoding()));
}

template <uint16_t W, uint16_t H>
void checkSavedWifi() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash, false));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<W, H> fb, full;
    auto canvas = fb.makeCanvas();
    auto reference = full.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 100;
    rt.start(canvas.bounds(), now);
    using A = core::Action;
    auto act = [&](A a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        rt.render(canvas, font, panel);
        rt.compositor().invalidateFull(false);
        rt.render(reference, font, panel);
        char step[32];
        std::snprintf(step, sizeof(step), "%u at %u", unsigned(W), unsigned(now));
        TEST_ASSERT_EQUAL_MEMORY_MESSAGE(reference.data(), canvas.data(), canvas.bufferBytes(), step);
    };
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    // Group 5 (Network): Status(0), Connect(1), AutoConnect(2), Saved Wi-Fi(3), Forget(4), Transfer(5).
    for (auto a : {A::kPrev, A::kConfirm, A::kNext, A::kNext, A::kNext, A::kConfirm}) act(a);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    TEST_ASSERT_NULL(rt.compositor().activeOverlay());
    rt.compositor().dismissToast();
    services::WifiHistory history;
    for (const char* name : {"One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight",
                             "TestNetwork-12345678901234567890", "TestNetwork-12345678901234567891"}) {
        TEST_ASSERT_TRUE(history.remember(fs, name, name));
    }
    std::strcpy(rt.config().wifiSsid, "One");
    std::strcpy(rt.config().wifiPassword, "One");
    rt.compositor().invalidateFull(false);
    TEST_ASSERT_TRUE(services::ConfigStore::save(fs, rt.config()));
    act(A::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    act(A::kBack);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    auto choose = [&]() {
        act(A::kConfirm);
        act(A::kPrev);
        act(A::kConfirm);
        TEST_ASSERT_EQUAL_UINT32(1, rt.arena().wifi()->history.number);
        act(A::kPrev);
        act(A::kPrev);
        act(A::kConfirm);
        TEST_ASSERT_EQUAL_UINT32(2, rt.arena().wifi()->history.number);
        act(A::kNext);
        act(A::kConfirm);  // opens action menu for the selected saved network
        TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
        act(A::kConfirm);  // "Select & connect"
        TEST_ASSERT_FALSE(rt.arena().hasOwner());
    };
    flash.failRename = true;
    choose();
    TEST_ASSERT_EQUAL_STRING("One", rt.config().wifiSsid);
    services::Config saved{};
    TEST_ASSERT_TRUE(services::ConfigStore::load(fs, saved));
    TEST_ASSERT_EQUAL_STRING("One", saved.wifiSsid);
    flash.failRename = false;
    choose();
    TEST_ASSERT_TRUE(services::ConfigStore::load(fs, saved));
    TEST_ASSERT_EQUAL_STRING("TestNetwork-12345678901234567891", saved.wifiSsid);
    TEST_ASSERT_EQUAL_STRING(saved.wifiSsid, saved.wifiPassword);
    TEST_ASSERT_EQUAL_STRING(saved.wifiSsid, rt.config().wifiSsid);
    // Forget the active saved network via the action sheet + confirm dialog.
    // Opening the picker already focuses ...91 (the active network on page 2).
    act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(2, rt.arena().wifi()->history.number);
    act(A::kConfirm);  // action sheet for ...91
    act(A::kNext);     // "Forget Wi-Fi"
    act(A::kConfirm);  // ConfirmDialog
    act(A::kBack);     // cancel forget
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    TEST_ASSERT_EQUAL_STRING("TestNetwork-12345678901234567891", rt.config().wifiSsid);
    act(A::kConfirm);
    act(A::kConfirm);
    act(A::kNext);
    act(A::kConfirm);
    act(A::kNext);     // move focus from Cancel -> Forget
    act(A::kConfirm);  // confirm forget
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    TEST_ASSERT_EQUAL_STRING("", rt.config().wifiSsid);
    TEST_ASSERT_TRUE(services::ConfigStore::load(fs, saved));
    TEST_ASSERT_EQUAL_STRING("", saved.wifiSsid);
    // Re-add ...91 so pagination assertion below matches.
    TEST_ASSERT_TRUE(history.remember(fs, "TestNetwork-12345678901234567891", "TestNetwork-12345678901234567891"));
    act(A::kConfirm);  // opens on page 0 (no active Wi-Fi)
    act(A::kPrev);     // Next page > -> page 1
    act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(1, rt.arena().wifi()->history.number);
    rt.commands().push(core::Command::simple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.arena().transfer());
    rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer));
    rt.processCommands();
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    TEST_ASSERT_NULL(rt.compositor().activeOverlay());

    // Forgetting whole pages must not hide later networks or leave an empty
    // navigation-only picker after the last network is removed.
    rt.config().wifiSsid[0] = rt.config().wifiPassword[0] = 0;
    rt.compositor().invalidateFull(false);
    auto clearPage = [&](uint32_t page) {
        TEST_ASSERT_TRUE(history.load(fs, page));
        while (history.page.count) TEST_ASSERT_TRUE(history.erase(fs, 0));
    };
    clearPage(0);
    clearPage(1);
    act(A::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.arena().wifi());
    TEST_ASSERT_EQUAL_UINT32(2, rt.arena().wifi()->history.number);
    act(A::kBack);
    clearPage(2);
    act(A::kConfirm);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
    TEST_ASSERT_NULL(rt.compositor().activeOverlay());
}

void test_settings_wifi_pages_and_failed_save() {
    checkSavedWifi<296, 128>();
    checkSavedWifi<400, 300>();
}

void test_settings_screen_exposes_all_configurable_options() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mkdir("/fonts"));
    const uint8_t dummyFont[16]{};
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/custom12.rfnt", dummyFont, sizeof(dummyFont)));
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/ui12.rfnt", dummyFont, sizeof(dummyFont)));

    int configChangedCalls = 0;
    runtime::RuntimeHooks hooks{};
    hooks.userData = &configChangedCalls;
    hooks.onConfigChanged = [](void* ud) { ++(*static_cast<int*>(ud)); };

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi | core::kCapRtc | core::kCapTempHumi, hooks);
    apps::registerAllApps(rt);

    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;

    rt.start(canvas.bounds(), 1000u);
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    rt.render(canvas, font, panel);

    uint32_t t = 1100u;
    auto act = [&](core::Action a) {
        t += 50u;
        rt.dispatchEvent(core::Event::makeAction(a, t));
        rt.render(canvas, font, panel);
    };

    // Group 0: Reading & Typography
    act(core::Action::kConfirm);  // Enter Reading group (item 0 = FontSize)
    act(core::Action::kNext);     // item 1 = Reading ExternalFont
    act(core::Action::kConfirm);  // Open OptionPicker (0=Default, 1=custom12.rfnt, 2=ui12.rfnt)
    act(core::Action::kNext);     // Select custom12.rfnt
    act(core::Action::kConfirm);  // Apply
    TEST_ASSERT_EQUAL_STRING("/fonts/custom12.rfnt", rt.config().readingFontPath);
    act(core::Action::kNext);     // item 2 = UI Font
    act(core::Action::kConfirm);  // Open OptionPicker (0=Default, 1=custom12, 2=ui12)
    act(core::Action::kNext);
    act(core::Action::kNext);     // Select ui12.rfnt
    act(core::Action::kConfirm);  // Apply
    TEST_ASSERT_EQUAL_STRING("/fonts/ui12.rfnt", rt.config().uiFontPath);
    act(core::Action::kNext);     // item 3 = Layout
    act(core::Action::kConfirm);  // Open OptionPicker
    act(core::Action::kNext);     // Compact
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::LayoutPreset::kCompact),
                            rt.config().readingLayout);
    act(core::Action::kNext);     // item 4 = Orientation
    act(core::Action::kConfirm);  // Open OptionPicker
    act(core::Action::kNext);     // Portrait
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::Orientation::kPortrait),
                            rt.config().readingOrientation);
    act(core::Action::kNext);     // item 5 = ReaderStatusBar
    act(core::Action::kConfirm);  // Toggle true -> false
    TEST_ASSERT_FALSE(rt.config().readerStatusBarEnabled);
    act(core::Action::kNext);     // item 6 = Kinsoku
    act(core::Action::kConfirm);  // Toggle kinsokuEnabled true -> false
    TEST_ASSERT_FALSE(rt.config().kinsokuEnabled);
    act(core::Action::kNext);     // item 7 = WordWrap
    act(core::Action::kConfirm);  // Toggle asciiWordWrapEnabled true -> false
    TEST_ASSERT_FALSE(rt.config().asciiWordWrapEnabled);
    act(core::Action::kNext);     // item 8 = AutoTurn
    act(core::Action::kConfirm);  // Open OptionPicker (0=Off, 15s, ...)
    act(core::Action::kNext);     // 15s
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(15u, rt.config().autoTurnIntervalSeconds);
    act(core::Action::kBack);     // Back to root (selected = 0)

    // Group 1: Display & Status Bar
    act(core::Action::kNext);     // Select Display group (1)
    act(core::Action::kConfirm);  // Enter Display group (item 0 = FullCleanEvery)
    act(core::Action::kConfirm);  // Open StepperDialog (default 10, step 5)
    act(core::Action::kNext);     // 10 -> 15
    act(core::Action::kConfirm);  // Save
    TEST_ASSERT_EQUAL_UINT16(15u, rt.config().fullCleanIntervalPages);
    act(core::Action::kNext);     // item 1 = InvertDisplay
    act(core::Action::kConfirm);  // Toggle true
    TEST_ASSERT_TRUE(rt.config().invertDisplayEnabled);
    act(core::Action::kNext);     // item 2 = FlipDisplay
    act(core::Action::kConfirm);  // Toggle true
    TEST_ASSERT_TRUE(rt.config().displayFlippedEnabled);
    act(core::Action::kNext);     // item 3 = BatteryDisplay
    act(core::Action::kConfirm);
    act(core::Action::kPrev);     // Icon + % -> Voltage
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::BatteryDisplay::kVoltage),
                            rt.config().batteryDisplay);
    act(core::Action::kBack);     // Back to root (selected = 1)

    // Group 2: Time & Clock
    act(core::Action::kNext);     // Select Time group (2)
    act(core::Action::kConfirm);  // Enter Time group (item 0 = Region)
    act(core::Action::kConfirm);  // Open OptionPicker (Fixed, Shanghai, Berlin)
    act(core::Action::kNext);     // Shanghai
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::TimeRegion::kShanghai),
                            rt.config().timeRegion);
    act(core::Action::kNext);     // item 1 = TimeZone
    act(core::Action::kConfirm);  // Open StepperDialog (default 0, step 30, kUtcOffset)
    act(core::Action::kNext);     // 0 -> +30
    act(core::Action::kNext);     // +30 -> +60
    act(core::Action::kConfirm);  // Save UTC+01:00
    TEST_ASSERT_EQUAL_INT16(60, rt.config().utcOffsetMinutes);
    act(core::Action::kNext);     // item 2 = ClockFormat
    act(core::Action::kConfirm);  // Open OptionPicker (24h, 12h)
    act(core::Action::kNext);     // 12h
    act(core::Action::kConfirm);
    TEST_ASSERT_TRUE(rt.config().clock12HourEnabled);
    act(core::Action::kNext);     // item 3 = ClockMinimal
    act(core::Action::kConfirm);  // Toggle true
    TEST_ASSERT_TRUE(rt.config().clockMinimalEnabled);
    act(core::Action::kNext);     // item 4 = ClockClean
    act(core::Action::kConfirm);  // Stepper 10 -> 11
    act(core::Action::kNext);
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(11u, rt.config().clockFullCleanMinutes);
    act(core::Action::kNext);     // item 5 = AutoSync
    act(core::Action::kConfirm);  // Toggle true
    TEST_ASSERT_TRUE(rt.config().autoTimeSyncEnabled);
    act(core::Action::kBack);     // Back to root (selected = 2)

    // Group 3: Power & Standby
    act(core::Action::kNext);     // Select Power group (3)
    act(core::Action::kConfirm);  // Enter Power group (item 0 = StandbyMode)
    act(core::Action::kConfirm);  // Open OptionPicker
    act(core::Action::kNext);     // Freeze current page
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::StandbyMode::kFreezePage),
                            rt.config().standbyMode);
    act(core::Action::kNext);     // item 1 = AutoSleep
    act(core::Action::kConfirm);  // Stepper 10 -> 15
    act(core::Action::kNext);
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT16(15u, rt.config().autoSleepMinutes);
    act(core::Action::kNext);     // item 2 = LowPowerIdle
    act(core::Action::kConfirm);  // Toggle lowPowerIdleEnabled true -> false
    TEST_ASSERT_FALSE(rt.config().lowPowerIdleEnabled);
    act(core::Action::kBack);     // Back to root (selected = 3)

    // Group 4: System & Hardware
    act(core::Action::kNext);     // Select System group (4)
    act(core::Action::kConfirm);  // Enter System group (item 0 = Language)
    act(core::Action::kNext);     // item 1 = StartupScreen
    act(core::Action::kConfirm);  // Open OptionPicker
    act(core::Action::kNext);     // Reader
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::StartupScreen::kReader),
                            rt.config().startupScreen);
    act(core::Action::kNext);     // item 2 = FileManagerMode
    act(core::Action::kConfirm);  // Open OptionPicker (default Simple)
    act(core::Action::kPrev);     // Directory
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::FileManagerMode::kDirectory),
                            rt.config().fileManagerMode);
    act(core::Action::kNext);     // item 3 = ShowSystemFiles
    act(core::Action::kConfirm);  // Toggle false -> true
    TEST_ASSERT_TRUE(rt.config().showSystemFilesEnabled);
    act(core::Action::kNext);     // item 4 = QuickHold
    act(core::Action::kConfirm);  // Open OptionPicker (0=Sleep, 1=Transfer, 2=FullClean)
    act(core::Action::kNext);     // Transfer
    act(core::Action::kConfirm);  // Save
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::QuickHoldAction::kTransfer),
                            rt.config().quickHoldAction);
    act(core::Action::kNext);     // item 4 = RightKeyPin
    act(core::Action::kConfirm);  // Open OptionPicker (0=Auto, 1=GPIO3, 2=GPIO5)
    act(core::Action::kNext);     // GPIO3
    act(core::Action::kConfirm);  // Save
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::RightKeyPin::kGpio3),
                            rt.config().rightKeyPin);
    act(core::Action::kNext);     // item 5 = RtcChip
    act(core::Action::kConfirm);  // Open OptionPicker
    act(core::Action::kNext);     // RX8025T
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::RtcChip::kRx8025t),
                            rt.config().rtcChip);
    act(core::Action::kNext);     // item 6 = SdEnabled
    act(core::Action::kConfirm);  // Toggle true -> false
    TEST_ASSERT_FALSE(rt.config().sdEnabled);
    act(core::Action::kNext);     // item 7 = SdMaxFrequency
    act(core::Action::kConfirm);  // Open OptionPicker (4/1/0.4 MHz)
    act(core::Action::kNext);     // 1 MHz
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::SdMaxFrequency::k1MHz),
                            rt.config().sdMaxFrequency);
    act(core::Action::kNext);     // item 8 = BatteryCal
    act(core::Action::kConfirm);  // Open StepperDialog (default 0, step 10, kSigned)
    act(core::Action::kPrev);     // 0 -> -10
    act(core::Action::kConfirm);  // Save
    TEST_ASSERT_EQUAL_INT16(-10, rt.config().batteryCalibrationMv);
    act(core::Action::kBack);     // Back to root (selected = 4)

    TEST_ASSERT_GREATER_OR_EQUAL_INT(15, configChangedCalls);

    // Verify all changes persisted to /etc/config.cfg
    services::Config loaded{};
    services::configInitDefaults(loaded);
    TEST_ASSERT_TRUE(services::ConfigStore::load(vfs, loaded));
    TEST_ASSERT_EQUAL_STRING("/fonts/custom12.rfnt", loaded.readingFontPath);
    TEST_ASSERT_EQUAL_STRING("/fonts/ui12.rfnt", loaded.uiFontPath);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::LayoutPreset::kCompact), loaded.readingLayout);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::Orientation::kPortrait), loaded.readingOrientation);
    TEST_ASSERT_FALSE(loaded.readerStatusBarEnabled);
    TEST_ASSERT_FALSE(loaded.kinsokuEnabled);
    TEST_ASSERT_FALSE(loaded.asciiWordWrapEnabled);
    TEST_ASSERT_EQUAL_UINT8(15u, loaded.autoTurnIntervalSeconds);
    TEST_ASSERT_EQUAL_UINT16(15u, loaded.fullCleanIntervalPages);
    TEST_ASSERT_TRUE(loaded.invertDisplayEnabled);
    TEST_ASSERT_TRUE(loaded.displayFlippedEnabled);
    TEST_ASSERT_EQUAL_UINT8(rt.config().batteryDisplay, loaded.batteryDisplay);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::TimeRegion::kShanghai), loaded.timeRegion);
    TEST_ASSERT_EQUAL_INT16(60, loaded.utcOffsetMinutes);
    TEST_ASSERT_TRUE(loaded.clock12HourEnabled);
    TEST_ASSERT_TRUE(loaded.clockMinimalEnabled);
    TEST_ASSERT_EQUAL_UINT8(11u, loaded.clockFullCleanMinutes);
    TEST_ASSERT_TRUE(loaded.autoTimeSyncEnabled);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::StandbyMode::kFreezePage), loaded.standbyMode);
    TEST_ASSERT_EQUAL_UINT16(15u, loaded.autoSleepMinutes);
    TEST_ASSERT_FALSE(loaded.lowPowerIdleEnabled);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::StartupScreen::kReader), loaded.startupScreen);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::FileManagerMode::kDirectory),
                            loaded.fileManagerMode);
    TEST_ASSERT_TRUE(loaded.showSystemFilesEnabled);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::QuickHoldAction::kTransfer), loaded.quickHoldAction);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::RightKeyPin::kGpio3), loaded.rightKeyPin);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::RtcChip::kRx8025t), loaded.rtcChip);
    TEST_ASSERT_FALSE(loaded.sdEnabled);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::SdMaxFrequency::k1MHz), loaded.sdMaxFrequency);
    TEST_ASSERT_EQUAL_INT16(-10, loaded.batteryCalibrationMv);
}

void test_open_book_path_is_scoped_to_reader_entry() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    const char* a = "/books/first.txt";
    const char* b = "/books/second.txt";
    TEST_ASSERT_TRUE(vfs.writeAll(a, reinterpret_cast<const uint8_t*>("first"), 5));
    TEST_ASSERT_TRUE(vfs.writeAll(b, reinterpret_cast<const uint8_t*>("second"), 6));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi);
    apps::registerAllApps(rt);
    rt.start({0, 0, 296, 128}, 1000u);
    auto run = [&](core::Command cmd) {
        TEST_ASSERT_TRUE(rt.commands().push(cmd));
        rt.processCommands();
    };
    auto check = [&](const char* expected) {
        TEST_ASSERT_NOT_NULL(rt.arena().reader());
        TEST_ASSERT_TRUE(rt.arena().reader()->doc.isOpen());
        TEST_ASSERT_EQUAL_STRING(expected, rt.arena().reader()->doc.vfsPath());
        TEST_ASSERT_EQUAL_STRING(expected, rt.config().lastBookPath);
    };
    run(core::Command::openBook(a));
    check(a);
    run(core::Command::openBook(b)); // Replace the top Reader.
    check(b);
    run(core::Command::pushApp(core::AppId::kFiles));
    run(core::Command::openBook(a)); // Unwind to the suspended Reader.
    check(a);
    run(core::Command::simple(core::CommandType::kEnterTransfer));
    TEST_ASSERT_NOT_NULL(rt.arena().transfer());
    run(core::Command::simple(core::CommandType::kExitTransfer));
    check(a);
    run(core::Command::openBook("/books/missing.txt"));
    TEST_ASSERT_FALSE(rt.arena().reader()->doc.isOpen());
    TEST_ASSERT_EQUAL_STRING(a, rt.config().lastBookPath);
    run(core::Command::simple(core::CommandType::kGoHome));
    run(core::Command::pushApp(core::AppId::kReader)); // No stale failed path.
    check(a);
    run(core::Command::simple(core::CommandType::kGoHome));
}

void test_reader_cold_reset_without_leaving_reader() {
    SimBackend flash;
    constexpr auto path = "/books/reset.txt";
    std::string book = "Chapter 1 One\n";
    for (unsigned i = 0; i < 150; ++i) {
        if (i == 60) book += "Chapter 2 Two\n";
        book += "Line " + std::to_string(i) + " 正文\n";
    }
    TEST_ASSERT_TRUE(flash.writeAll(path, reinterpret_cast<const uint8_t*>(book.data()), book.size()));
    using A = core::Action;
    uint32_t expected = 0;
    uint32_t expectedPage = 0;
    gfx::StaticFramebuffer<296, 128> before{};
    for (unsigned boot = 0; boot < 8; ++boot) {
        // Only flash survives. Drop even the Screen singletons and mount table.
        vfs::MountTable fs;
        TEST_ASSERT_TRUE(fs.mount("/", &flash));
        apps::LauncherScreen launcher;
        apps::ReaderScreen screen;
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapNone);
        TEST_ASSERT_TRUE(rt.registerApp({core::AppId::kLauncher, "Home", nullptr, 0, false, &launcher}));
        TEST_ASSERT_TRUE(rt.registerApp({core::AppId::kReader, "Reader", nullptr, 0, false, &screen}));
        gfx::StaticFramebuffer<296, 128> fb{};
        auto canvas = fb.makeCanvas();
        gfx::EmergencyFont fallback;
        gfx::FontRenderer font(&fallback);
        NullPanel panel;
        uint32_t now = 1000;
        rt.start(canvas.bounds(), now);
        TEST_ASSERT_EQUAL_PTR(&launcher, rt.topScreen());
        TEST_ASSERT_EQUAL_UINT32(expected, rt.config().lastBookOffset);
        auto act = [&](A a) { rt.dispatchEvent(core::Event::makeAction(a, ++now)); };
        if (!boot) {
            TEST_ASSERT_TRUE(rt.commands().push(core::Command::openBook(path)));
            rt.processCommands();
        } else {
            act(A::kPrev);
            act(A::kConfirm);
        }
        TEST_ASSERT_EQUAL_PTR(&screen, rt.topScreen());
        auto render = [&] { rt.render(canvas, font, panel); };
        auto finish = [&] {
            render();
            for (int i = 0; i < 200 && rt.tasks().hasPendingWork(); ++i) rt.tick(++now);
            TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
            rt.tick(++now);
            rt.compositor().dismissToast();
            render();
        };
        render();
        TEST_ASSERT_EQUAL_UINT32(expected, screen.currentOffset());
        finish();
        if (boot) {
            TEST_ASSERT_EQUAL_UINT32(expectedPage, screen.currentPage());
            TEST_ASSERT_EQUAL_MEMORY(before.bytes, fb.bytes, sizeof(fb.bytes));
            TEST_ASSERT_TRUE(rt.arena().reader()->pageIndex.loadedFromCache());
        }
        auto move = [&](A action) {
            act(action);
            rt.tick(++now);
            render();
            rt.tick(++now);
        };
        auto jump = [&](uint16_t dialog, int16_t value) {
            rt.dispatchEvent(core::Event::makeDialogResult(dialog, true, value, rt.activeScreenGeneration()));
        };
        const unsigned writes = flash.bookWrites;
        switch (boot) {
            case 0: move(A::kNext); break;
            case 1: move(A::kPrev); break;
            case 2: for (int i = 0; i < 4; ++i) move(A::kPageNext); break;
            case 3: jump(304, 4); break;  // Next chapter
            case 4: jump(305, 65); break;
            case 5: jump(306, 3); break;
            case 6: jump(306, 3); jump(306, 30000); break;  // Same page, past end
            case 7: break;
        }
        finish();
        TEST_ASSERT_FALSE(screen.hasPendingUnsavedProgress());
        TEST_ASSERT_EQUAL_UINT(writes + (boot == 2 ? 4 : boot < 6 ? 1 : 0), flash.bookWrites);
        if (boot < 6) TEST_ASSERT_NOT_EQUAL_UINT32(expected, screen.currentOffset());
        expected = screen.currentOffset();
        expectedPage = screen.currentPage();
        if (boot == 0) TEST_ASSERT_EQUAL_UINT32(1, expectedPage);
        if (boot == 1) TEST_ASSERT_EQUAL_UINT32(0, expected);
        if (boot == 2) TEST_ASSERT_EQUAL_UINT32(4, expectedPage);
        if (boot == 3) TEST_ASSERT_EQUAL_UINT32(book.find("Chapter 2"), expected);
        if (boot == 4) TEST_ASSERT_UINT32_WITHIN(3, book.size() * 65 / 100, expected);
        if (boot >= 5) TEST_ASSERT_EQUAL_UINT32(2, expectedPage);
        before = fb;
        // No Back, Home, onExit, onSuspend or prepareForSleep.
    }
}

void test_reader_cold_resume_across_chapter_groups_with_complete_index() {
    SimBackend flash;
    constexpr auto path = "/books/groups-reset.txt";
    // One chapter per page at 24 px. The first group ends at page 64 and
    // a complete index no longer holds the first 12 pages in its ring.
    std::string book;
    uint32_t offsets[141]{};
    for (unsigned i = 1; i <= 140; ++i) {
        offsets[i] = book.size();
        char chapter[32];
        std::snprintf(chapter, sizeof(chapter), "Chapter %03u\nA%03u\nB%03u\n", i, i, i);
        book += chapter;
    }
    TEST_ASSERT_TRUE(flash.writeAll(path, reinterpret_cast<const uint8_t*>(book.data()), book.size()));

    using A = core::Action;
    gfx::StaticFramebuffer<296, 128> before{};
    enum class Move { kPage, kNextChapter, kPrevChapter, kTocNext, kReopen };
    struct Step { Move move; int16_t target; };
    constexpr Step steps[] = {
        {Move::kPage, 64}, {Move::kNextChapter, 65}, {Move::kPrevChapter, 64},
        {Move::kPage, 134}, {Move::kTocNext, 135}, {Move::kPage, 2}, {Move::kReopen, 2},
    };
    unsigned saved = 1;
    for (const auto& [move, target] : steps) {
        const auto writes = flash.bookWrites;
        vfs::MountTable fs;
        TEST_ASSERT_TRUE(fs.mount("/", &flash));
        apps::LauncherScreen launcher;
        apps::FilesScreen files;
        apps::ReaderScreen screen;
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapNone);
        TEST_ASSERT_TRUE(rt.registerApp({core::AppId::kLauncher, "Home", nullptr, 0, false, &launcher}));
        TEST_ASSERT_TRUE(rt.registerApp({core::AppId::kFiles, "Files", nullptr, 0, true, &files}));
        TEST_ASSERT_TRUE(rt.registerApp({core::AppId::kReader, "Reader", nullptr, 0, false, &screen}));
        gfx::StaticFramebuffer<296, 128> fb{};
        auto canvas = fb.makeCanvas();
        gfx::EmergencyFont fallback;
        gfx::FontRenderer font(&fallback);
        NullPanel panel;
        uint32_t now = 1000;
        rt.start(canvas.bounds(), now);
        TEST_ASSERT_EQUAL_PTR(&launcher, rt.topScreen());
        auto render = [&] { rt.render(canvas, font, panel); };
        auto act = [&](A a) { rt.dispatchEvent(core::Event::makeAction(a, ++now)); render(); };
        auto finish = [&] {
            // A jump can schedule the next chapter group on the Tick after layout,
            // even if the previous group had already finished scanning.
            for (int i = 0; i < 100; ++i) {
                rt.tick(++now);
                render();
                if (!rt.tasks().hasPendingWork() && !screen.hasPendingUnsavedProgress()) break;
            }
            TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
            TEST_ASSERT_FALSE(screen.hasPendingUnsavedProgress());
            TEST_ASSERT_TRUE(rt.arena().reader()->chapters.isComplete());
            rt.compositor().dismissToast();
            render();
        };
        if (saved == 1) {
            rt.config().readingFontSizePx = 24;
            TEST_ASSERT_TRUE(rt.commands().push(core::Command::openBook(path)));
            rt.processCommands();
            render();
        } else {
            TEST_ASSERT_EQUAL_UINT32(offsets[saved], rt.config().lastBookOffset);
            act(A::kPrev); act(A::kConfirm);  // From Files to the Continue Reading bar.
        }
        TEST_ASSERT_EQUAL_PTR(&screen, rt.topScreen());
        TEST_ASSERT_NOT_NULL(rt.arena().reader());
        TEST_ASSERT_EQUAL_UINT32(offsets[saved], screen.currentOffset());
        const auto& index = rt.arena().reader()->pageIndex;
        if (saved != 1) TEST_ASSERT_TRUE(index.loadedFromCache() && index.isComplete());
        finish();
        TEST_ASSERT_TRUE(index.isComplete());
        TEST_ASSERT_EQUAL_UINT32(140, index.indexedPages());
        TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);
        TEST_ASSERT_EQUAL_UINT32(saved - 1, screen.currentPage());
        if (saved != 1) TEST_ASSERT_EQUAL_MEMORY(before.bytes, fb.bytes, sizeof(fb.bytes));

        TEST_ASSERT_EQUAL_UINT(writes, flash.bookWrites);
        if (move == Move::kTocNext) {
            act(A::kConfirm); act(A::kConfirm);  // TOC must focus the restored chapter.
            act(A::kNext); act(A::kConfirm);
        } else if (move == Move::kNextChapter || move == Move::kPrevChapter) {
            act(A::kConfirm); act(A::kNext); act(A::kConfirm);
            for (int i = 0; i < (move == Move::kNextChapter ? 4 : 3); ++i) act(A::kNext);
            act(A::kConfirm);
        } else if (move == Move::kPage) {
            rt.dispatchEvent(core::Event::makeDialogResult(306, true, target, rt.activeScreenGeneration()));
            render();
        }
        finish();
        TEST_ASSERT_EQUAL_UINT(writes + (move != Move::kReopen), flash.bookWrites);
        TEST_ASSERT_EQUAL_UINT32(offsets[target], screen.currentOffset());
        TEST_ASSERT_EQUAL_UINT32(target - 1, screen.currentPage());
        before = fb;
        saved = target;
    }
}

void test_reader_reset_during_index_and_cancelled_page_jump_on_read_only_sd() {
    SimBackend flash, card;
    constexpr auto path = "/mnt/mmcblk0p1/partial.txt";
    uint8_t book[4002]{0xfe, 0xff};  // UTF-16BE
    for (unsigned i = 2; i < sizeof(book); i += 4) {
        book[i + 1] = 'a' + i % 26;
        book[i + 3] = '\n';
    }
    TEST_ASSERT_TRUE(card.writeAll("/partial.txt", book, sizeof(book)));
    uint32_t expected = 2;
    for (unsigned boot = 0; boot < 4; ++boot) {
        vfs::MountTable fs;
        TEST_ASSERT_TRUE(fs.mount("/", &flash));
        TEST_ASSERT_TRUE(fs.mount("/mnt/mmcblk0p1", &card, true));
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapSd);
        apps::registerAllApps(rt);
        rt.config().readingFontSizePx = 24;
        gfx::StaticFramebuffer<296, 128> fb{};
        auto canvas = fb.makeCanvas();
        gfx::EmergencyFont fallback;
        gfx::FontRenderer font(&fallback);
        NullPanel panel;
        uint32_t now = 1000;
        rt.start(canvas.bounds(), now);
        rt.commands().push(core::Command::openBook(path));
        rt.processCommands();
        auto* screen = static_cast<apps::ReaderScreen*>(rt.topScreen());
        auto step = [&] { rt.tick(++now); rt.render(canvas, font, panel); };
        step();
        TEST_ASSERT_EQUAL_UINT32(expected, screen->currentOffset());
        const unsigned writes = flash.bookWrites;
        if (boot == 0) {
            rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, ++now));
            step();
            rt.tick(++now); // First tick after layout, well before the scan finishes.
            expected = 14;
        } else if (boot < 3) {
            rt.dispatchEvent(core::Event::makeDialogResult(306, true, 35, rt.activeScreenGeneration()));
            step();
            TEST_ASSERT_EQUAL_UINT32(expected, screen->currentOffset());
            if (boot == 1) {
                rt.dispatchEvent(core::Event::makeAction(core::Action::kBack, ++now));
                for (int i = 0; i < 22; ++i) step();
            } else {
                for (int i = 0; i < 24 && screen->currentOffset() == expected; ++i) step();
                rt.tick(++now);
                expected = 2 + 34 * 12;
            }
        }
        TEST_ASSERT_EQUAL_PTR(screen, rt.topScreen());
        TEST_ASSERT_EQUAL_UINT32(expected, screen->currentOffset());
        TEST_ASSERT_EQUAL_UINT(writes + (boot % 2 == 0), flash.bookWrites);
        TEST_ASSERT_EQUAL_UINT(0, card.bookWrites);
        TEST_ASSERT_EQUAL_UINT(0, flash.indexWrites);
        TEST_ASSERT_TRUE(rt.tasks().hasPendingWork());
    }
}

void test_reader_checkpoint_coalesces_busy_turns_and_retries_failed_write() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    constexpr auto path = "/books/reset-retry.txt";
    const std::string book(3500, 'x');
    TEST_ASSERT_TRUE(fs.writeAll(path, reinterpret_cast<const uint8_t*>(book.data()), book.size()));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    apps::registerAllApps(rt);
    gfx::StaticFramebuffer<296, 128> fb{};
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 1000;
    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    auto* screen = static_cast<apps::ReaderScreen*>(rt.topScreen());
    auto frame = [&] { rt.tick(++now); rt.render(canvas, font, panel); };
    auto turn = [&] { rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, ++now)); frame(); };
    frame();
    panel.busy = true;
    turn(); turn(); turn();
    TEST_ASSERT_EQUAL_UINT(0, flash.bookWrites);
    panel.busy = false;
    frame();
    TEST_ASSERT_EQUAL_UINT(0, flash.bookWrites); // No I/O during rendering.
    rt.tick(++now);
    const auto saved = screen->currentOffset();
    TEST_ASSERT_GREATER_THAN_UINT32(0, saved);
    TEST_ASSERT_EQUAL_UINT(1, flash.bookWrites);
    TEST_ASSERT_EQUAL_UINT32(saved, reader::BookRepository(fs).resumeOffset(path));
    flash.failBookWrite = true;
    turn();
    for (int i = 0; i < 10; ++i) frame();
    TEST_ASSERT_EQUAL_UINT(2, flash.bookWrites);
    TEST_ASSERT_TRUE(screen->hasPendingUnsavedProgress());
    TEST_ASSERT_EQUAL_UINT32(saved, reader::BookRepository(fs).resumeOffset(path));
    TEST_ASSERT_FALSE(rt.prepareForSleep(core::SleepReason::kManual));
    TEST_ASSERT_EQUAL_PTR(screen, rt.topScreen());
    const auto latest = screen->currentOffset();
    TEST_ASSERT_GREATER_THAN_UINT32(saved, latest);
    flash.failBookWrite = false;
    rt.commands().pushSimple(core::CommandType::kEnterTransfer);
    rt.processCommands();
    TEST_ASSERT_TRUE(rt.state().transferActive);
    TEST_ASSERT_EQUAL_UINT32(latest, reader::BookRepository(fs).resumeOffset(path));
}

void test_reader_turns_during_panel_busy_match_individual_turns() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    const char* path = "/books/turns.txt";
    char book[2048]{};
    size_t len = 0;
    for (unsigned i = 1; i <= 90; ++i) {
        len += std::snprintf(book + len, sizeof(book) - len, "Line %u  正文\r\n", i);
    }
    TEST_ASSERT_TRUE(vfs.writeAll(path, reinterpret_cast<const uint8_t*>(book), len));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<296, 128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 1000;
    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    auto* reader = static_cast<apps::ReaderScreen*>(rt.topScreen());
    using A = core::Action;
    auto turn = [&](A a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        return rt.render(canvas, font, panel);
    };
    rt.render(canvas, font, panel);
    const auto first = fb;
    const auto flushes = panel.flushes;
    panel.busy = true;
    for (A a : {A::kNext, A::kPageNext, A::kPrev, A::kNext, A::kNext}) {
        TEST_ASSERT_TRUE(turn(a) == core::RefreshMode::kNone);
    }
    TEST_ASSERT_EQUAL_UINT32(3, reader->currentPage());
    TEST_ASSERT_EQUAL_UINT32(5, rt.readingRun().pagesTurned());
    TEST_ASSERT_FALSE(reader->hasPendingUnsavedProgress());
    const auto saved = reader->currentOffset();
    TEST_ASSERT_EQUAL_UINT32(saved, rt.config().lastBookOffset);
    // Read back through a fresh store before leaving Reader. An exit save must
    // not hide a missing automatic save or a failed record rotation.
    const auto identity = rt.arena().reader()->doc.identity();
    char statePath[64];
    TEST_ASSERT_TRUE(vfs::bookStatePathByIdentity(identity.contentKey(), identity.fileSize,
                                                 statePath, sizeof(statePath)));
    auto checkSaved = [&](uint32_t expected) {
        vfs::VfsRecordStore store(vfs, statePath);
        reader::BookState state;
        TEST_ASSERT_TRUE(state.load(store, identity));
        TEST_ASSERT_EQUAL_UINT32(expected, state.resumeOffset());
    };
    checkSaved(saved);
    TEST_ASSERT_EQUAL_UINT32(flushes, panel.flushes);
    TEST_ASSERT_EQUAL_MEMORY(first.bytes, fb.bytes, sizeof(fb.bytes));
    panel.busy = false;
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT32(flushes + 1, panel.flushes);
    const auto batched = fb;
    for (unsigned i = 0; i < 3; ++i) turn(A::kPagePrev);
    TEST_ASSERT_EQUAL_UINT32(0, reader->currentOffset());
    TEST_ASSERT_EQUAL_MEMORY(first.bytes, fb.bytes, sizeof(fb.bytes));
    for (unsigned i = 0; i < 2; ++i) turn(A::kNext);
    TEST_ASSERT_EQUAL_UINT32(10, rt.readingRun().pagesTurned());
    const auto tenthOffset = reader->currentOffset();
    TEST_ASSERT_TRUE(tenthOffset < saved);
    checkSaved(tenthOffset);
    turn(A::kNext);
    TEST_ASSERT_EQUAL_UINT32(saved, reader->currentOffset());
    TEST_ASSERT_EQUAL_MEMORY(batched.bytes, fb.bytes, sizeof(fb.bytes));

    // Turn 15 cannot save. The error covers the same page until dismissed,
    // and the next five turns must retry once storage is writable again.
    TEST_ASSERT_TRUE(vfs.setReadOnly("/", true));
    for (A a : {A::kNext, A::kPrev, A::kNext, A::kPrev}) turn(a);
    TEST_ASSERT_EQUAL_UINT32(15, rt.readingRun().pagesTurned());
    TEST_ASSERT_TRUE(reader->hasPendingUnsavedProgress());
    checkSaved(tenthOffset);
    TEST_ASSERT_TRUE(std::memcmp(batched.bytes, fb.bytes, sizeof(fb.bytes)) != 0);
    rt.compositor().dismissToast();
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_MEMORY(batched.bytes, fb.bytes, sizeof(fb.bytes));
    TEST_ASSERT_TRUE(vfs.setReadOnly("/", false));
    for (A a : {A::kNext, A::kPrev, A::kNext, A::kPrev, A::kNext}) turn(a);
    TEST_ASSERT_EQUAL_UINT32(20, rt.readingRun().pagesTurned());
    TEST_ASSERT_FALSE(reader->hasPendingUnsavedProgress());
    TEST_ASSERT_EQUAL_UINT32(reader->currentOffset(), rt.config().lastBookOffset);
    checkSaved(reader->currentOffset());
    turn(A::kPrev);
    TEST_ASSERT_EQUAL_UINT32(saved, reader->currentOffset());

    // A failed intermediate read must not advance across the missing page.
    panel.busy = true;
    turn(A::kNext);
    const auto pending = reader->currentOffset();
    const auto turns = rt.readingRun().pagesTurned();
    TEST_ASSERT_TRUE(vfs.remove(path));
    turn(A::kNext);
    TEST_ASSERT_TRUE(reader->hasReadError());
    TEST_ASSERT_EQUAL_UINT32(pending, reader->currentOffset());
    TEST_ASSERT_EQUAL_UINT32(turns, rt.readingRun().pagesTurned());
    panel.busy = false;
    TEST_ASSERT_TRUE(rt.render(canvas, font, panel) != core::RefreshMode::kNone);
    turn(A::kBack);
    TEST_ASSERT_TRUE(rt.topScreen()->appId() == core::AppId::kLauncher);
}

template <uint16_t W, uint16_t H>
static void verify_reader_menu(bool portrait) {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    const char* path = "/books/long-title-for-the-menu-summary-with-no-room-left.txt";
    const char* book = "Chapter 1 Long chapter heading in a narrow viewport\nSample text\n"
                       "a\nb\nc\nd\ne\nf\ng\nh\ni\nj\nk\nl\nm\nn\no\np\nq\nr\ns\nt\nu\nv\nw\nx\ny\nz\n";
    TEST_ASSERT_TRUE(vfs.writeAll(path, reinterpret_cast<const uint8_t*>(book), std::strlen(book)));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.config().readingOrientation = portrait ? 1 : 0;
    rt.config().readerStatusBarEnabled = !portrait;
    rt.config().standbyMode = static_cast<uint8_t>(services::StandbyMode::kFreezePage);
    rt.config().quickHoldAction = static_cast<uint8_t>(services::QuickHoldAction::kTransfer);
    static gfx::StaticFramebuffer<W, H> fb, snapshot;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 1000;
    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    auto act = [&](core::Action a) { rt.dispatchEvent(core::Event::makeAction(a, ++now)); };
    auto compare = [&]() {
        rt.render(canvas, font, panel);
        snapshot = fb;
        rt.compositor().invalidateFull(true);
        TEST_ASSERT_TRUE(rt.render(canvas, font, panel) == core::RefreshMode::kFullClean);
        TEST_ASSERT_EQUAL_MEMORY(snapshot.bytes, fb.bytes, sizeof(fb.bytes));
    };
    compare();
    act(core::Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    compare();
    const auto menu = rt.compositor().activeOverlay()->bounds(canvas.bounds());
    for (const auto a : {core::Action::kNext, core::Action::kPrev}) {
        for (unsigned i = 0; i < 6; ++i) {
            act(a);
            flash.readCalls = 0;
            TEST_ASSERT_TRUE(rt.render(canvas, font, panel) == core::RefreshMode::kPartialRect);
            const auto dirty = panel.lastDirty;
            TEST_ASSERT_TRUE(dirty.w * dirty.h < menu.w * menu.h);
            // Logical strips are aligned out to the physical panel's 8 px grid.
            TEST_ASSERT_TRUE(dirty.h <= 16 || dirty.w <= 16);
            TEST_ASSERT_EQUAL_UINT32(0, flash.readCalls);
            compare();
        }
    }
    // Open and dismiss the still-empty TOC before the first scan slice.
    act(core::Action::kConfirm);
    TEST_ASSERT_NULL(rt.compositor().activeOverlay());
    compare();
    act(core::Action::kBack);
    compare();
    act(core::Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    compare();
    // Completing the index changes the menu summary even on the first page.
    for (unsigned i = 0; i < 16 && rt.tasks().hasPendingWork(); ++i) {
        const bool complete = rt.arena().reader()->pageIndex.isComplete();
        rt.tick(++now);
        if (!complete && rt.arena().reader()->pageIndex.isComplete()) {
            TEST_ASSERT_TRUE(rt.compositor().hasDamage());
        }
        compare();
    }
    TEST_ASSERT_TRUE(rt.arena().reader()->pageIndex.isComplete());
    auto& state = rt.mutableState();
    state.timeValid = state.batteryValid = true;
    state.utcSeconds = 3600;
    state.batteryPct = 100;
    state.batteryVolts = 4.175f;
    for (unsigned i = 0; i < 4; ++i) {
        rt.config().batteryDisplay = i;
        rt.tick(++now);
        TEST_ASSERT_TRUE(rt.compositor().hasDamage());
        compare();
        rt.tick(++now);
        TEST_ASSERT_FALSE(rt.compositor().hasDamage());
    }
    rt.compositor().showToast("Test", now, 10);
    compare();
    now += 20;
    rt.tick(now);
    compare();
    act(core::Action::kBack);
    compare();
    const auto body = fb;
    act(core::Action::kConfirm);
    act(core::Action::kConfirm);
    compare();
    act(core::Action::kNext);
    compare();
    act(core::Action::kBack);
    compare();
    TEST_ASSERT_EQUAL_MEMORY(body.bytes, fb.bytes, sizeof(fb.bytes));
    act(core::Action::kConfirm);
    act(core::Action::kPrev);
    act(core::Action::kPrev);
    compare();
    act(core::Action::kConfirm);
    rt.tick(++now);
    TEST_ASSERT_FALSE(rt.sleepRequested());
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_MEMORY(body.bytes, fb.bytes, sizeof(fb.bytes));
    rt.tick(++now);
    TEST_ASSERT_TRUE(rt.sleepRequested());
    TEST_ASSERT_TRUE(rt.requestedSleepReason() == core::SleepReason::kManual);
    TEST_ASSERT_FALSE(rt.arena().hasOwner());
}

void test_reader_menu_redraw_and_freeze() {
    verify_reader_menu<296, 128>(false);
    verify_reader_menu<296, 128>(true);
    verify_reader_menu<400, 300>(false);
    verify_reader_menu<400, 300>(true);
}

void test_sleep_from_settings_and_battery_values() {
    using compositor::BatteryIndicator;
    const auto voltage = static_cast<uint8_t>(services::BatteryDisplay::kVoltage);
    TEST_ASSERT_FALSE(BatteryIndicator::from(false, 90, 4, 0).valid);
    TEST_ASSERT_TRUE(BatteryIndicator::from(true, 0, 3, 0).valid);
    TEST_ASSERT_EQUAL_UINT16(100, BatteryIndicator::from(true, 255, 4, 0).value);
    TEST_ASSERT_EQUAL_UINT16(418, BatteryIndicator::from(true, 0, 4.179f, voltage).value);
    TEST_ASSERT_TRUE(BatteryIndicator::from(true, 90, 4.177f, voltage) ==
                     BatteryIndicator::from(true, 91, 4.181f, voltage));
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.start({0, 0, 296, 128}, 1000u);
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    using A = core::Action;
    const A actions[] = {A::kNext, A::kNext, A::kNext, A::kConfirm, A::kPrev, A::kConfirm};
    for (auto a : actions) rt.dispatchEvent(core::Event::makeAction(a, 1010u));
    TEST_ASSERT_TRUE(rt.sleepRequested());
    TEST_ASSERT_TRUE(rt.requestedSleepReason() == core::SleepReason::kManual);
}

void test_clock_regions_manual_sync_and_refresh() {
    services::Config cfg{};
    services::configInitDefaults(cfg);
    using telemetry::DateTime;
    telemetry::Clock clock;
    TEST_ASSERT_TRUE(clock.utcSeconds() == 0u);
    const DateTime entered{2024, 2, 29, 10, 20, 0};
    const uint32_t syncMs = UINT32_MAX - 500u;
    clock.sync(entered, true, syncMs);
    clock.advance(syncMs - 4u);
    TEST_ASSERT_EQUAL_UINT32(entered.seconds(), clock.now().seconds());
    clock.advance(syncMs + 999u);
    TEST_ASSERT_EQUAL_UINT32(entered.seconds(), clock.now().seconds());
    clock.advance(syncMs + 1000u);
    TEST_ASSERT_EQUAL_UINT32(entered.seconds() + 1u, clock.now().seconds());
    TEST_ASSERT_TRUE(clock.utcSeconds() == clock.now().seconds());
    clock.sync(DateTime::fromSeconds(telemetry::kMaxUnixSec), true, 0u);
    TEST_ASSERT_TRUE(clock.utcSeconds() == telemetry::kMaxUnixSec);
    clock.advance(1000u);
    TEST_ASSERT_FALSE(clock.valid());
    TEST_ASSERT_TRUE(clock.utcSeconds() == 0u);
    auto checkTime = [&](DateTime utc, const char* expected) {
        char label[9]{};
        services::formatTime(cfg, utc.seconds(), label);
        TEST_ASSERT_EQUAL_STRING(expected, label);
    };
    cfg.utcOffsetMinutes = -30;
    checkTime({2020, 1, 1, 0, 0}, "23:30");
    cfg.clock12HourEnabled = true;
    cfg.timeRegion = static_cast<uint8_t>(services::TimeRegion::kShanghai);
    checkTime({2026, 1, 1, 16, 5}, "12:05 AM");
    checkTime({2026, 1, 1, 4, 5}, "12:05 PM");
    cfg.clock12HourEnabled = false;
    cfg.timeRegion = static_cast<uint8_t>(services::TimeRegion::kBerlin);
    checkTime({2026, 3, 29, 0, 59}, "01:59");
    checkTime({2026, 3, 29, 1, 0}, "03:00");
    checkTime({2026, 10, 25, 0, 59}, "02:59");
    checkTime({2026, 10, 25, 1, 0}, "02:00");
    // localToUtcSeconds reverses displayOffset for fixed, Shanghai, and Berlin DST.
    const DateTime berlinSummer{2026, 7, 1, 14, 0, 0};
    const DateTime berlinSummerUtc{2026, 7, 1, 12, 0, 0};
    TEST_ASSERT_TRUE(services::localToUtcSeconds(cfg, berlinSummer) == berlinSummerUtc.seconds());
    const DateTime berlinWinter{2026, 1, 15, 14, 0, 0};
    const DateTime berlinWinterUtc{2026, 1, 15, 13, 0, 0};
    TEST_ASSERT_TRUE(services::localToUtcSeconds(cfg, berlinWinter) == berlinWinterUtc.seconds());
    cfg.timeRegion = static_cast<uint8_t>(services::TimeRegion::kShanghai);
    cfg.utcOffsetMinutes = 0;
    const DateTime shanghaiLocal{2026, 12, 28, 1, 0, 0};
    const DateTime shanghaiUtc{2026, 12, 27, 17, 0, 0};
    TEST_ASSERT_TRUE(services::localToUtcSeconds(cfg, shanghaiLocal) == shanghaiUtc.seconds());

    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    struct Probe { unsigned calls = 0; uint64_t utc = 0; bool ready = true; } probe;
    runtime::RuntimeHooks hooks{};
    hooks.userData = &probe;
    hooks.onSyncUtcSeconds = [](void* ptr, uint64_t seconds) {
        auto& p = *static_cast<Probe*>(ptr);
        ++p.calls;
        p.utc = seconds;
        return p.ready;
    };
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapRtc, hooks);
    apps::registerAllApps(rt);
    auto& state = rt.mutableState();
    state.timeValid = true;
    state.utcSeconds = DateTime{2024, 1, 31, 10, 20, 50}.seconds();
    rt.config().utcOffsetMinutes = 480;
    static gfx::StaticFramebuffer<296,128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    rt.start(canvas.bounds(), 1000);
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    using A = core::Action;
    uint32_t t = 1000;
    auto act = [&](A a) { rt.dispatchEvent(core::Event::makeAction(a, ++t)); };
    act(A::kNext); act(A::kNext); act(A::kConfirm); // Time
    act(A::kPrev); act(A::kConfirm); act(A::kBack);
    TEST_ASSERT_EQUAL_UINT(0, probe.calls);
    act(A::kConfirm); act(A::kConfirm); act(A::kNext); // February
    for (int i = 0; i < 4; ++i) act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT(1, probe.calls);
    const auto expected = DateTime{2024, 2, 29, 10, 20, 0}.seconds();
    TEST_ASSERT_TRUE(expected == probe.utc);
    TEST_ASSERT_TRUE(expected == state.utcSeconds);
    probe.ready = false;
    for (int i = 0; i < 6; ++i) act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT(2, probe.calls);
    TEST_ASSERT_TRUE(rt.lastError().code == core::ErrorCode::kIoError);
    rt.compositor().dismissToast();
    rt.config().clockFullCleanMinutes = 2;
    rt.config().clock12HourEnabled = true;
    rt.config().clockMinimalEnabled = true;
    rt.commands().push(core::Command::pushApp(core::AppId::kClock));
    rt.processCommands();
    rt.render(canvas, font, panel);
    state.utcSeconds += 60;
    rt.tick(++t);
    TEST_ASSERT_TRUE(rt.render(canvas, font, panel) == core::RefreshMode::kPartialRect);
    state.utcSeconds += 60;
    rt.tick(++t);
    TEST_ASSERT_TRUE(rt.render(canvas, font, panel) == core::RefreshMode::kFullClean);
    act(A::kBack);
    TEST_ASSERT_EQUAL_UINT16(rt.config().fullCleanIntervalPages, rt.compositor().scheduler().fullCleanInterval());
}

template <uint16_t W, uint16_t H>
void checkClockLayout(bool minimal, core::BoardCaps caps) {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    runtime::AppRuntime rt;
    rt.init(&vfs, caps);
    apps::registerAllApps(rt);
    rt.config().locale = 0;
    rt.config().clockMinimalEnabled = minimal;
    rt.config().clock12HourEnabled = true;
    rt.config().utcOffsetMinutes = 480;
    auto& st = rt.mutableState();
    st.batteryValid = true;
    st.batteryPct = 81;
    st.utcSeconds = telemetry::DateTime{2026, 2, 16, 15, 58, 0}.seconds();

    static gfx::StaticFramebuffer<W, H> fb, reference;
    auto canvas = fb.makeCanvas();
    auto full = reference.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 1000;
    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::pushApp(core::AppId::kClock));
    rt.processCommands();

    auto render = [&]() {
        rt.tick(++now);
        const auto mode = rt.render(canvas, font, panel);
        rt.compositor().invalidateFull(false);
        rt.render(full, font, panel);
        TEST_ASSERT_EQUAL_MEMORY(full.data(), canvas.data(), canvas.bufferBytes());
        return mode;
    };
    auto checkBox = [&](int x, int y, int width, int height) {
        for (int row = y; row < y + height; ++row) {
            for (int col = x; col < x + width; ++col) {
                TEST_ASSERT_EQUAL(full.getPixel(col, row), canvas.getPixel(col, row));
            }
        }
    };
    constexpr bool large = H >= 200;
    const int16_t top = compositor::SystemBar::heightFor(canvas.bounds());
    const int16_t margin = compositor::SystemBar::marginXFor(canvas.bounds());
    const int16_t lineH = large ? 24 : (minimal ? 16 : 14);
    const int16_t pad = minimal ? (large ? 56 : 6) : (large ? 32 : 2);
    const int16_t l2y = H - lineH - pad;
    const int16_t l1y = minimal ? l2y : top + pad;
    const int16_t faceTop = minimal ? top : l1y + lineH;
    const int16_t faceBottom = l2y;
    const int16_t digitY = minimal ? (large ? 80 : 24) : (large ? 112 : 40);
    const int16_t areaW = W - 2 * margin;
    const int16_t colW = (areaW - (large ? 16 : 12)) / 2;
    using Size = gfx::DisplayNumeralSize;
    const auto size = large ? (minimal ? Size::kLarge238 : Size::kLarge225)
                            : (minimal ? Size::kLarge175 : Size::kLarge160);
    auto checkTime = [&](const char* horizontal) {
        full.clear();
        TEST_ASSERT_EQUAL_INT(large ? (minimal ? 104 : 99) : (minimal ? 77 : 70), gfx::displayNumeralsHeight(size));
        TEST_ASSERT_TRUE(gfx::measureDisplayNumerals(horizontal, size) <= areaW);
        const int16_t x = static_cast<int16_t>((W - gfx::measureDisplayNumerals(horizontal, size)) / 2);
        gfx::drawDisplayNumerals(full, x, digitY, horizontal, size);
        checkBox(0, faceTop, W, faceBottom - faceTop);
    };
    auto checkFooterLine = [&](int16_t lineY, const char* expected, const char* indoor = nullptr) {
        full.clear();
        font.setTargetPixelSize(large ? 16 : 12);
        const int16_t y = static_cast<int16_t>(lineY + (lineH - font.pixelSize()) / 2);
        const int16_t width = indoor ? colW : areaW;
        if (font.measureText(expected) <= width) {
            font.drawTextCentered(full, margin, y, width, expected, true);
        } else {
            font.drawTextEllipsis(full, margin, y, width, expected, true);
        }
        if (indoor) {
            TEST_ASSERT_TRUE(font.measureText(indoor) <= colW);
            font.drawTextCentered(full, W - margin - colW, y, colW, indoor, true);
        }
        checkBox(margin, lineY, areaW, lineH);
        font.setTargetPixelSize(12);
    };
    render();
    TEST_ASSERT_EQUAL_STRING("时钟", rt.topScreen()->barTitle());
    checkTime("--:--");
    st.utcSeconds += 60u;
    TEST_ASSERT_TRUE(render() == core::RefreshMode::kNone);
    st.utcSeconds -= 60u;
    st.timeValid = true;
    TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
    TEST_ASSERT_EQUAL_STRING("时钟 - UTC+08:00  PM", rt.topScreen()->barTitle());
    checkTime("11:58");

    const bool showIndoor = !minimal && (caps & core::kCapTempHumi);
    rt.recordIndoorReading(true, -0.25f, 48.5f);
    TEST_ASSERT_TRUE(render() == (showIndoor ? core::RefreshMode::kPartialRect : core::RefreshMode::kNone));
    if (showIndoor) {
        checkFooterLine(l2y, "确认切换天气", "室内 -0.3°C 49%");
    }
    rt.recordIndoorReading(true, -40.0f, 100.0f);
    render();
    for (int i = 0; i < 3; ++i) rt.recordIndoorReading(false, 0, 0);
    TEST_ASSERT_TRUE(render() == (showIndoor ? core::RefreshMode::kPartialRect : core::RefreshMode::kNone));
    if (showIndoor) {
        checkFooterLine(l2y, "确认切换天气", "室内 --");
    }

    st.utcSeconds += 60u;
    rt.tick(++now);
    const auto minuteDamage = rt.compositor().pendingDamage();
    TEST_ASSERT_TRUE(minuteDamage.y >= faceTop && minuteDamage.bottom() <= faceBottom);
    TEST_ASSERT_EQUAL_INT(digitY, minuteDamage.y);
    const auto aligned = compositor::RefreshScheduler::alignTo8(minuteDamage, canvas.bounds());
    TEST_ASSERT_EQUAL_INT((minuteDamage.h + 7) & ~7, aligned.h);
    TEST_ASSERT_EQUAL_INT(large ? (minimal ? 88 : 80) : 64, aligned.w);
    TEST_ASSERT_TRUE(aligned.y >= faceTop && aligned.bottom() <= faceBottom);
    TEST_ASSERT_EQUAL_INT(gfx::measureDisplayNumerals("0", size), minuteDamage.w);
    TEST_ASSERT_EQUAL_INT(gfx::displayNumeralsHeight(size), minuteDamage.h);
    TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
    checkTime("11:59");
    st.utcSeconds += 60u;
    render();
    TEST_ASSERT_EQUAL_STRING("时钟 - UTC+08:00  AM", rt.topScreen()->barTitle());
    checkTime("12:00");
    checkFooterLine(l1y, "2026-02-17  周二  春节");
    if (!minimal) {
        checkFooterLine(l2y, "确认切换天气", showIndoor ? "室内 --" : nullptr);
    }

    st.weather.tempTenths = -12;
    std::snprintf(st.weather.condition, sizeof(st.weather.condition), "Snow");
    st.weather.updatedUtcSec = st.utcSeconds - 21599u;
    rt.notifyWeatherUpdated();
    rt.tick(++now);
    const auto weatherDamage = rt.compositor().pendingDamage();
    if (minimal) {
        TEST_ASSERT_TRUE(weatherDamage.empty());
    } else {
        TEST_ASSERT_EQUAL_INT(l2y, weatherDamage.y);
        TEST_ASSERT_EQUAL_INT(lineH, weatherDamage.h);
        TEST_ASSERT_EQUAL_INT(showIndoor ? colW : areaW, weatherDamage.w);
    }
    const auto weatherMode = minimal ? core::RefreshMode::kNone : core::RefreshMode::kPartialRect;
    TEST_ASSERT_TRUE(render() == weatherMode);
    if (!minimal) {
        checkFooterLine(l2y, "室外 -1.2°C Snow", showIndoor ? "室内 --" : nullptr);
    }
    ++st.utcSeconds;  // The cache can expire between minute ticks.
    TEST_ASSERT_TRUE(render() == weatherMode);
    if (!minimal) {
        checkFooterLine(l2y, "已过期 -1.2°C Snow", showIndoor ? "室内 --" : nullptr);
    }

    uikit::ConfirmDialog dialog(1, "Clock", "Test");
    rt.compositor().setOverlay(&dialog);
    render();
    rt.compositor().setOverlay(nullptr);
    render();
    rt.compositor().showToast("Test", now, 5);
    render();
    now += 6;
    TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);

    auto confirm = [&]() {
        rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, ++now));
        rt.processCommands();
        render();
    };
    confirm();
    TEST_ASSERT_TRUE(rt.topScreen()->appId() == core::AppId::kWeather);
    rt.config().clock12HourEnabled = false;
    rt.config().locale = 1;
    confirm();
    TEST_ASSERT_TRUE(rt.topScreen()->appId() == core::AppId::kClock);
    TEST_ASSERT_EQUAL_STRING("Clock - UTC+08:00", rt.topScreen()->barTitle());
    checkTime("00:00");
    checkFooterLine(l1y, "2026-02-17  Tue");
    if (!minimal) {
        checkFooterLine(l2y, "Stale -1.2°C Snow", showIndoor ? "Indoor --" : nullptr);
    }

    if (showIndoor) {
        // Long outdoor text must not clip the indoor humidity or move the time.
        std::strcpy(st.weather.condition, "Heavy thunderstorms");
        rt.notifyWeatherUpdated();
        rt.tick(++now);
        const auto left = rt.compositor().pendingDamage();
        TEST_ASSERT_EQUAL_INT(margin, left.x);
        TEST_ASSERT_EQUAL_INT(colW, left.w);
        TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
        rt.recordIndoorReading(true, -40.0f, 100.0f);
        rt.tick(++now);
        const auto right = rt.compositor().pendingDamage();
        TEST_ASSERT_EQUAL_INT(W - margin - colW, right.x);
        TEST_ASSERT_EQUAL_INT(colW, right.w);
        TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
        checkFooterLine(l2y, "Stale -1.2°C Heavy thunderstorms", "Indoor -40.0°C 100%");
        checkTime("00:00");

        // A sample arriving during minimal mode must not hide the next change
        // back to the last value that was visible before switching layouts.
        auto toggle = [&]() {
            rt.dispatchEvent(core::Event::makeAction(core::Action::kPrev, ++now));
            TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
        };
        toggle();
        rt.recordIndoorReading(true, 19.0f, 43.0f);
        TEST_ASSERT_TRUE(render() == core::RefreshMode::kNone);
        toggle();
        checkFooterLine(l2y, "Stale -1.2°C Heavy thunderstorms", "Indoor 19.0°C 43%");
        rt.recordIndoorReading(true, -40.0f, 100.0f);
        TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
        checkFooterLine(l2y, "Stale -1.2°C Heavy thunderstorms", "Indoor -40.0°C 100%");
    }

    // Every digit, including tens carry, coalesced updates, and a full hour rollover.
    rt.config().clockFullCleanMinutes = 120;
    for (int minute = 1; minute <= 60; ++minute) {
        st.utcSeconds += 60;
        rt.tick(++now);
        const auto change = rt.compositor().pendingDamage();
        if (minute < 60) {
            // At :21 the pending rectangle still contains the :19 -> :20 carry.
            const bool both = minute % 10 == 0 || minute == 21;
            TEST_ASSERT_EQUAL_INT(minuteDamage.w * (both ? 2 : 1), change.w);
            TEST_ASSERT_EQUAL_INT(minuteDamage.h, change.h);
        } else {
            TEST_ASSERT_EQUAL_INT(gfx::measureDisplayNumerals("01:00", size), change.w);
            TEST_ASSERT_EQUAL_INT(digitY, change.y);
            TEST_ASSERT_EQUAL_INT(minuteDamage.h, change.h);
        }
        if (minute == 19) panel.busy = true;
        if (minute == 21) panel.busy = false;
        if (panel.busy) {
            TEST_ASSERT_TRUE(rt.render(canvas, font, panel) == core::RefreshMode::kNone);
        } else {
            TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
        }
    }
    checkTime("01:00");
}

void test_clock_layouts_and_partial_redraw() {
    checkClockLayout<296, 128>(false, core::kCapTempHumi);
    checkClockLayout<400, 300>(false, core::kCapTempHumi);
    checkClockLayout<296, 128>(true, core::kCapTempHumi);
    checkClockLayout<400, 300>(true, core::kCapTempHumi);
    checkClockLayout<296, 128>(false, core::kCapNone);
    checkClockLayout<400, 300>(false, core::kCapNone);
}

void test_utility_screen_numeric_formatting() {
    char temp[apps::detail::kTempDigitsCapacity];
    services::WeatherStore::formatTenths(INT16_MIN, temp, sizeof(temp));
    TEST_ASSERT_EQUAL_STRING("-3276.8", temp);
    apps::detail::formatTempDigits(-0.25f, temp, sizeof(temp));
    TEST_ASSERT_EQUAL_STRING("-0.3", temp);
    TEST_ASSERT_EQUAL_UINT(0u, apps::detail::roundedHumidityPct(-0.5f));
    TEST_ASSERT_EQUAL_UINT(49u, apps::detail::roundedHumidityPct(48.5f));
    TEST_ASSERT_EQUAL_UINT(100u, apps::detail::roundedHumidityPct(101.0f));

    char text[16]{};
    apps::detail::formatTenthsMb(text, sizeof(text), 0u);
    TEST_ASSERT_EQUAL_STRING("0.0 MB", text);
    apps::detail::formatTenthsMb(text, sizeof(text), 1536u);
    TEST_ASSERT_EQUAL_STRING("1.5 MB", text);
    apps::detail::formatTenthsMb(text, sizeof(text), 1023u);
    TEST_ASSERT_EQUAL_STRING("1.0 MB", text);
    apps::detail::formatTenthsMb(text, sizeof(text), UINT32_MAX);
    TEST_ASSERT_EQUAL_STRING("4194304.0 MB", text);
}

template <uint16_t W, uint16_t H>
void checkWeatherLayout(core::BoardCaps caps) {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    unsigned syncs = 0;
    runtime::RuntimeHooks hooks{};
    hooks.userData = &syncs;
    hooks.onRequestWeatherSync = [](void* data, bool manual) {
        TEST_ASSERT_TRUE(manual);
        ++*static_cast<unsigned*>(data);
    };
    runtime::AppRuntime rt;
    rt.init(&vfs, caps, hooks);
    apps::registerAllApps(rt);
    auto& cfg = rt.config();
    cfg.locale = 0;
    cfg.utcOffsetMinutes = 480;
    auto& st = rt.mutableState();
    st.timeValid = true;
    st.utcSeconds = telemetry::DateTime{2026, 12, 21, 13, 25, 0}.seconds();
    auto& w = st.weather;
    w = services::WeatherSnapshot::empty();
    w.tempTenths = 225;
    w.minTenths = 160;
    w.maxTenths = 240;
    w.humidityPct = 58;
    w.windScale = 12;
    w.condCode = static_cast<uint8_t>(services::WeatherCondCode::kCloudy);
    w.forecastCount = 3;
    std::snprintf(w.city, sizeof(w.city), "上海");
    w.updatedUtcSec = st.utcSeconds - 600u;
    for (uint8_t i = 0; i < 3; ++i) {
        w.dayCondCodes[i] = i == 0 ? 2 : (i == 1 ? 4 : 6);
        w.dayLabelSlots[i] = i + 1;
        w.days[i].lowC = static_cast<int8_t>(16 + i);
        w.days[i].highC = static_cast<int8_t>(23 + i);
        w.dayPopPct[i] = i == 0 ? 20u : (i == 1 ? 0u : 100u);
    }
    const auto snapshot = w;
    rt.recordIndoorReading(true, 23.4f, 48.0f);

    static gfx::StaticFramebuffer<W, H> fb, reference;
    auto canvas = fb.makeCanvas();
    auto full = reference.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel, fullPanel;
    uint32_t now = 1000;
    const auto vp = canvas.bounds();
    constexpr bool large = H >= 200;
    const bool sensor = caps & core::kCapTempHumi;
    const int16_t px = large ? 16 : 12;
    const int16_t margin = compositor::SystemBar::marginXFor(vp);
    const int16_t top = compositor::SystemBar::heightFor(vp);
    const int16_t bodyH = H - top;
    const int16_t leftW = large ? 140 : 100;
    const int16_t divGap = large ? 5 : 3;
    const int16_t divX = margin + leftW + divGap;
    const int16_t rightX = divX + 1 + divGap;
    const int16_t rightW = W - margin - rightX;
    const int16_t statusH = large ? 28 : 16;
    const int16_t statusPad = large ? 2 : 2;
    const int16_t statusY = top + bodyH - statusH - statusPad;
    const int16_t indoorH = sensor ? (large ? 56 : 20) : 0;
    const int16_t forecastH = bodyH - indoorH;
    const int16_t indoorY = top + forecastH;
    rt.start(vp, now);
    rt.commands().push(core::Command::pushApp(core::AppId::kWeather));
    rt.processCommands();

    // Each transition gets its own independent redraw, including removal of old pixels.
    auto render = [&]() {
        rt.tick(++now);
        const auto mode = rt.render(canvas, font, panel);
        rt.compositor().invalidateFull(false);
        rt.render(full, font, fullPanel);
        TEST_ASSERT_EQUAL_MEMORY(full.data(), canvas.data(), canvas.bufferBytes());
        return mode;
    };
    auto checkBox = [&](int x, int y, int width, int height) {
        for (int row = y; row < y + height; ++row) {
            for (int col = x; col < x + width; ++col) {
                if (full.getPixel(col, row) != canvas.getPixel(col, row)) {
                    char msg[100];
                    std::snprintf(msg, sizeof(msg), "%ux%u at %d,%d in (%d,%d %dx%d), tick %u",
                                  W, H, col, row, x, y, width, height, static_cast<unsigned>(now));
                    TEST_FAIL_MESSAGE(msg);
                }
            }
        }
    };
    auto checkText = [&](const char* text, int x, int y) {
        full.clear();
        const auto width = font.drawText(full, x, y, text, true);
        TEST_ASSERT_GREATER_THAN_UINT16(0u, width);
        checkBox(x, y, width, px);
    };
    auto checkStatus = [&](const char* text, bool isBadge = false, int areaW = -1) {
        const int wBox = areaW > 0 ? areaW : leftW;
        const int y = statusY + (statusH - px) / 2;
        if (isBadge) {
            const int bw = font.measureText(text) + 8;
            const int tx = margin + (wBox - bw) / 2;
            full.clear();
            full.drawRect(tx, y - 1, bw, px + 2, true);
            font.drawText(full, tx + 4, y, text, true);
            checkBox(tx, y - 1, bw, px + 2);
            return;
        }
        const int tw = font.measureText(text);
        if (tw <= wBox) {
            checkText(text, margin + (wBox - tw) / 2, y);
        } else {
            full.clear();
            font.drawTextEllipsis(full, margin, y, static_cast<uint16_t>(wBox), text, true);
            checkBox(margin, y, wBox, px);
        }
    };
    auto checkDigits = [&](const char* digits, bool hasIcon = true) {
        const char* degOnly = "\xC2\xB0";
        auto size = large ? gfx::DisplayNumeralSize::kMedium200 : gfx::DisplayNumeralSize::kMedium150;
        const char* unit = degOnly;
        uint16_t unitW = font.measureText(unit);
        if (gfx::measureDisplayNumerals(digits, size) + 1u + unitW > static_cast<uint16_t>(leftW - 2)) {
            size = large ? gfx::DisplayNumeralSize::kMedium150 : gfx::DisplayNumeralSize::kMedium;
            unit = uikit::kUnitCelsius;
            unitW = font.measureText(unit);
        }
        const int width = gfx::measureDisplayNumerals(digits, size);
        const int height = gfx::displayNumeralsHeight(size);
        const int iconSize = hasIcon ? (large ? 48 : 24) : 0;
        const int iconY = top + (large ? 18 : 3);
        const int y = hasIcon ? (iconY + iconSize + (large ? 16 : 3))
                              : (top + (statusY - top - height) / 3);
        const int x = margin + (leftW - (width + 1 + unitW)) / 2;
        full.clear();
        gfx::drawDisplayNumerals(full, x, y, digits, size);
        checkBox(x, y, width, height);
        checkText(unit, x + width + 1, y);
    };
    auto action = [&](core::Action a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        rt.processCommands();
        render();
    };

    render();
    char title[32]{};
    rt.topScreen()->formatBarTitle(title, sizeof(title));
    TEST_ASSERT_EQUAL_STRING("天气 - 上海", title);
    font.setTargetPixelSize(px);
    checkDigits("22.5");
    checkStatus("更新 21:15");
    // A rejected sync can finish before the screen ever observes kSyncing.
    st.weatherSync.state = services::WeatherSyncState::kError;
    TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
    checkStatus("error", true);
    st.weatherSync.state = services::WeatherSyncState::kOk;
    TEST_ASSERT_TRUE(render() == core::RefreshMode::kPartialRect);
    checkStatus("更新 21:15");
    // Verify aligned droplet icon + right-aligned POP % and hi° columns across all 3 rows.
    const int rightRail = rightX + rightW;
    const int popColW = font.measureText("100%");
    const int tempColW = font.measureText("-30\xC2\xB0");
    const int rightColW = tempColW > popColW ? tempColW : popColW;
    const int popIconX = rightRail - rightColW - 14;
    for (int i = 0; i < 3; ++i) {
        const int y0 = top + i * forecastH / 3;
        const int y1 = top + (i + 1) * forecastH / 3;
        const int rowH = y1 - y0;
        const int l1Mid = y0 + (large ? (rowH * 30 / 100) : (rowH * 31 / 100));
        const int l1Y = l1Mid - px / 2;
        const char* pop = i == 0 ? "20%" : (i == 1 ? "0%" : "100%");
        checkText(pop, rightRail - font.measureText(pop), l1Y);
        full.clear();
        full.drawBitmap1BppProgmem(popIconX, l1Mid - 8, gfx::icons::kDroplet16, 16, 16);
        checkBox(popIconX + 3, l1Mid - 7, 10, 13);

        const int l2Mid = y0 + (large ? (rowH * 72 / 100) : (rowH * 75 / 100));
        const int l2Y = l2Mid - px / 2;
        const char* hi = i == 0 ? "23\xC2\xB0" : (i == 1 ? "24\xC2\xB0" : "25\xC2\xB0");
        checkText(hi, rightRail - font.measureText(hi), l2Y);
    }

    rt.recordIndoorReading(true, 24.1f, 48.0f);
    TEST_ASSERT_TRUE(render() == (sensor ? core::RefreshMode::kPartialRect : core::RefreshMode::kNone));
    if (sensor) {
        TEST_ASSERT_TRUE(panel.lastDirty.x >= rightX - 7 && panel.lastDirty.y >= indoorY - 7);
        TEST_ASSERT_TRUE(panel.lastDirty.w < W && panel.lastDirty.h < H / 2);
    }
    rt.recordIndoorReading(true, -0.25f, 48.5f);
    render();
    if (sensor) {
        const int stripH = large ? indoorH / 2 : indoorH;
        const int midY = indoorY + 1 + (stripH - 1) / 2;
        const int ty = midY - px / 2;
        checkText("室内", rightX, ty);
        const char* humi = "49%";
        const int humiX = rightRail - font.measureText(humi);
        checkText(humi, humiX, ty);
        if (large) {
            const char* range = "-0.3 / 24.1°C";
            const int rx = rightX + (rightW - font.measureText(range)) / 2;
            const int ry = indoorY + stripH + (indoorH - stripH - px) / 2;
            checkText(range, rx, ry);
        }
        for (int i = 0; i < 3; ++i) rt.recordIndoorReading(false, 0, 0);
        render();
        const int invalidTy = indoorY + 1 + (indoorH - 1) / 2 - px / 2;
        checkText("--", rightRail - font.measureText("--"), invalidTy);
        rt.recordIndoorReading(true, -40.0f, 100.0f);
        render();
    }
    TEST_ASSERT_TRUE(render() == core::RefreshMode::kNone);

    action(core::Action::kNext);
    TEST_ASSERT_EQUAL_UINT(1, syncs);
    TEST_ASSERT_TRUE(rt.topScreen()->appId() == core::AppId::kWeather);
    st.weatherSync.state = services::WeatherSyncState::kSyncing;
    render();
    checkStatus("同步中", true);
    st.weatherSync.state = services::WeatherSyncState::kError;
    st.utcSeconds = w.updatedUtcSec + 21599u;
    render();
    checkStatus("error", true);
    ++st.utcSeconds;
    render();
    checkStatus("已过期", true);
    checkDigits("22.5");
    st.weatherSync.state = services::WeatherSyncState::kSyncing;
    render();
    checkStatus("同步中", true);
    st.weatherSync.state = services::WeatherSyncState::kOk;
    st.timeValid = false;
    render();
    checkStatus("更新 --:--");
    st.utcSeconds = w.updatedUtcSec + 60;
    st.timeValid = true;
    render();
    checkStatus("更新 21:15");

    uikit::ConfirmDialog dialog(1, "Weather", "Test");
    rt.compositor().setOverlay(&dialog);
    render();
    rt.compositor().setOverlay(nullptr);
    render();
    rt.compositor().showToast("Test", now, 5);
    render();
    now += 6;
    render();

    action(core::Action::kConfirm);
    TEST_ASSERT_TRUE(rt.topScreen()->appId() == core::AppId::kClock);
    cfg.locale = 1;
    cfg.clock12HourEnabled = true;
    action(core::Action::kConfirm);
    TEST_ASSERT_TRUE(rt.topScreen()->appId() == core::AppId::kWeather);
    checkStatus("Upd 09:15 PM");
    w.tempTenths = -600;
    w.windScale = w.humidityPct = services::WeatherSnapshot::kMetricUnknown;
    w.dayPopPct[0] = services::WeatherSnapshot::kMetricUnknown;
    w.updatedUtcSec = 0;
    w.forecastCount = 1;
    w.dayLabelSlots[0] = w.dayCondCodes[0] = 0;
    std::snprintf(w.days[0].label, sizeof(w.days[0].label), "12/21");
    std::snprintf(w.days[0].cond, sizeof(w.days[0].cond), "Heavy rain");
    rt.notifyWeatherUpdated();
    render();
    checkDigits("-60.0");
    checkStatus("Upd --:--");
    const int rowMid1 = top + (large ? (forecastH * 30 / 100) : (forecastH * 31 / 100));
    checkText("12/21", rightX, rowMid1 - px / 2);

    w.condCode = 0;
    std::snprintf(w.condition, sizeof(w.condition), "Light rain");
    w.minTenths = w.maxTenths = services::WeatherSnapshot::kTempUnset;
    w.tempTenths = -5;
    ++st.weatherGen;
    render();
    checkDigits("-0.5", false);

    w.forecastCount = 0;
    ++st.weatherGen;
    render();
    w = services::WeatherSnapshot::empty();
    ++st.weatherGen;
    render();
    rt.topScreen()->formatBarTitle(title, sizeof(title));
    TEST_ASSERT_EQUAL_STRING("Weather", title);
    checkStatus("Press Next to sync weather", false, sensor ? leftW : (W - 2 * margin));
    st.weatherSync.state = services::WeatherSyncState::kSyncing;
    render();
    checkStatus("Syncing", true, sensor ? leftW : (W - 2 * margin));

    // A new snapshot replaces the empty prompt and restores the forecast and sensor split.
    cfg.locale = 0;
    cfg.clock12HourEnabled = false;
    w = snapshot;
    st.weatherSync.state = services::WeatherSyncState::kOk;
    st.utcSeconds = w.updatedUtcSec + 7u * 3600u;
    ++st.weatherGen;
    render();
    checkStatus("已过期", true);

    // Compare with a fresh runtime at the same state, including its own SystemBar.
    runtime::AppRuntime fresh;
    fresh.init(&vfs, caps);
    apps::registerAllApps(fresh);
    fresh.config() = cfg;
    fresh.mutableState() = st;
    fresh.start(vp, 1000u);
    fresh.commands().push(core::Command::pushApp(core::AppId::kWeather));
    fresh.processCommands();
    full.clear();
    fresh.render(full, font, fullPanel);
    TEST_ASSERT_EQUAL_MEMORY(full.data(), canvas.data(), canvas.bufferBytes());
    fresh.dispatchEvent(core::Event::makeAction(core::Action::kBack, ++now));
    fresh.processCommands();
    TEST_ASSERT_TRUE(fresh.topScreen()->appId() == core::AppId::kLauncher);
}

void test_weather_layout_and_partial_redraw_consistency() {
    checkWeatherLayout<296, 128>(core::kCapTempHumi);
    checkWeatherLayout<296, 128>(core::kCapNone);
    checkWeatherLayout<400, 300>(core::kCapTempHumi);
    checkWeatherLayout<400, 300>(core::kCapNone);
}

void test_reader_full_index_preserves_total_and_early_position_across_reopens() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    constexpr auto path = "/books/start.txt";
    uint8_t book[3072];
    for (unsigned i = 0; i < sizeof(book); ++i) book[i] = i % 2 ? '\n' : 'x';
    TEST_ASSERT_TRUE(fs.writeAll(path, book, sizeof(book)));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    apps::registerAllApps(rt);
    rt.config().readingFontSizePx = 24;
    static gfx::StaticFramebuffer<296, 128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 1000;
    rt.start(canvas.bounds(), now);
    auto command = [&](core::Command cmd) {
        TEST_ASSERT_TRUE(rt.commands().push(cmd));
        rt.processCommands();
    };
    auto render = [&] { rt.render(canvas, font, panel); };
    auto act = [&](core::Action a) { rt.dispatchEvent(core::Event::makeAction(a, ++now)); render(); };
    auto finish = [&] {
        for (int i = 0; i < 300 && rt.tasks().hasPendingWork(); ++i) {
            const auto before = rt.arena().reader()->pageIndex.indexedPages();
            rt.tick(++now);
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(before + 4, rt.arena().reader()->pageIndex.indexedPages());
        }
        TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
        TEST_ASSERT_TRUE(rt.arena().reader()->pageIndex.isComplete());
        render();
    };
    command(core::Command::openBook(path));
    auto* rdr = static_cast<apps::ReaderScreen*>(rt.topScreen());
    TEST_ASSERT_EQUAL_UINT(1, rt.tasks().activeCount());  // Chapters only until first layout.
    gfx::BmpPreview occupied;
    TEST_ASSERT_TRUE(rt.tasks().schedule(&occupied));
    render();
    TEST_ASSERT_EQUAL_UINT(1, rt.arena().reader()->pageIndex.indexedPages());
    rt.tasks().cancelTask(&occupied);
    rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT(2, rt.tasks().activeCount());  // Retried the occupied slot.
    finish();
    const auto total = rt.arena().reader()->pageIndex.indexedPages();
    TEST_ASSERT_GREATER_THAN_UINT32(reader::PageIndex::kCacheCap, total);
    TEST_ASSERT_EQUAL_UINT32(0, rdr->currentOffset());
    TEST_ASSERT_FALSE(rdr->hasPendingUnsavedProgress());
    TEST_ASSERT_EQUAL_UINT32(0, rt.readingRun().pagesTurned());
    // Reload independently while still sitting on page one, before any mode change.
    reader::PageIndex savedIndex;
    auto& active = *rt.arena().reader();
    TEST_ASSERT_TRUE(reader::BookRepository(fs).openPageIndex(path, savedIndex, active.doc.identity(),
                                                              active.pageIndex.layoutHash()));
    TEST_ASSERT_TRUE(savedIndex.loadedFromCache() && savedIndex.isComplete());
    TEST_ASSERT_EQUAL_UINT32(total, savedIndex.indexedPages());
    TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);
    act(core::Action::kHome);
    TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    command(core::Command::openBook(path));
    render();
    auto checkTotal = [&] {
        const auto& idx = rt.arena().reader()->pageIndex;
        TEST_ASSERT_TRUE(idx.loadedFromCache());
        TEST_ASSERT_TRUE(idx.isComplete());
        TEST_ASSERT_EQUAL_UINT32(total, idx.indexedPages());
        TEST_ASSERT_TRUE(idx.beforeWindow(0));
    };
    checkTotal();
    for (unsigned i = 0; i < 42; ++i) act(core::Action::kNext);
    for (unsigned i = 42; i > 10; --i) {
        // All 32 turns must work without a single tick or any index replay.
        act(core::Action::kPrev);
        TEST_ASSERT_EQUAL_UINT32(i - 1, rdr->currentPage());
        TEST_ASSERT_EQUAL_UINT32(6u * (i - 1), rdr->currentOffset());
    }
    TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);
    checkTotal();
    const auto saved = rdr->currentOffset();
    TEST_ASSERT_EQUAL_UINT32(10, rdr->currentPage());
    command(core::Command::pushApp(core::AppId::kFiles));
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    command(core::Command::simple(core::CommandType::kPopScreen));
    render();
    checkTotal();
    TEST_ASSERT_EQUAL_UINT32(saved, rdr->currentOffset());
    finish();
    TEST_ASSERT_EQUAL_UINT32(10, rdr->currentPage());
    act(core::Action::kPrev);
    TEST_ASSERT_EQUAL_UINT32(9, rdr->currentPage());  // Offset replay also seeds history.
    finish();
    TEST_ASSERT_EQUAL_UINT32(9, rdr->currentPage());
    TEST_ASSERT_LESS_THAN_UINT32(saved, rdr->currentOffset());
    checkTotal();
    act(core::Action::kHome);
}

static void check_reader_v4_upgrade(uint32_t indexed) {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    constexpr auto path = "/books/v4.txt";
    constexpr uint32_t pages = 512, pageBytes = 6, resume = 166;
    uint8_t book[pages * pageBytes];
    for (unsigned i = 0; i < sizeof(book); ++i) book[i] = i % 2 ? '\n' : 'a';
    TEST_ASSERT_TRUE(fs.writeAll(path, book, sizeof(book)));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.config().readingFontSizePx = 24;
    static gfx::StaticFramebuffer<296, 128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 0;
    rt.start(canvas.bounds(), now);
    auto open = [&] {
        rt.commands().push(core::Command::openBook(path));
        rt.processCommands();
        rt.render(canvas, font, panel);
    };
    auto act = [&](core::Action a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        rt.render(canvas, font, panel);
    };
    open();
    auto* screen = static_cast<apps::ReaderScreen*>(rt.topScreen());
    auto& ws = *rt.arena().reader();
    const auto id = ws.doc.identity();
    const auto hash = ws.pageIndex.layoutHash();
    ws.state.setResume(resume * pageBytes);
    TEST_ASSERT_TRUE(reader::BookRepository(fs).saveBookState(path, ws.state, id));
    act(core::Action::kHome);

    using Index = reader::PageIndex;
    Index::Header h{{'R','I','D','X'}, 4, 0, id.fileSize, id.headHash, id.tailHash,
                    id.middleHash, 0, hash, indexed, indexed * pageBytes, 0};
    if (indexed == pages) h.flags = Index::kFlagComplete;
    uint32_t offsets[Index::kCacheCap];
    for (unsigned i = 0; i < Index::kCacheCap; ++i) offsets[i] = (indexed - Index::kCacheCap + i) * pageBytes;
    h.offsetsCrc = core::checksum32(reinterpret_cast<uint8_t*>(offsets), sizeof(offsets));
    h.headerCrc = core::checksum32(reinterpret_cast<uint8_t*>(&h), offsetof(Index::Header, headerCrc));
    char cache[64];
    TEST_ASSERT_TRUE(vfs::pageIndexPathByIdentity(id.contentKey(), id.fileSize, cache, sizeof(cache)));
    uint8_t file[sizeof(h) + sizeof(offsets)];
    std::memcpy(file, &h, sizeof(h));
    std::memcpy(file + sizeof(h), offsets, sizeof(offsets));
    TEST_ASSERT_TRUE(fs.writeAll(cache, file, sizeof(file)));
    flash.indexWrites = 0;
    open();
    auto& legacy = rt.arena().reader()->pageIndex;
    TEST_ASSERT_TRUE(legacy.loadedFromCache() && legacy.needsBackfill());
    TEST_ASSERT_EQUAL(indexed == pages, legacy.isComplete());
    TEST_ASSERT_EQUAL_UINT32(indexed, legacy.indexedPages());
    TEST_ASSERT_EQUAL_UINT32(resume * pageBytes, screen->currentOffset());
    // 384 missing pages (prefix + suffix) / four per slice, plus six chapter slices and one
    // short slice at the resume point. A second scan from zero exceeds this.
    for (unsigned i = 0; i < 103 && rt.tasks().hasPendingWork(); ++i) rt.tick(++now);
    TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
    TEST_ASSERT_FALSE(legacy.needsBackfill());
    TEST_ASSERT_EQUAL_UINT32(pages, legacy.indexedPages());
    TEST_ASSERT_EQUAL_UINT32(resume, screen->currentPage());
    TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);
    act(core::Action::kHome);
    open();
    const auto& upgraded = rt.arena().reader()->pageIndex;
    TEST_ASSERT_TRUE(upgraded.isComplete() && upgraded.loadedFromCache() && !upgraded.needsBackfill());
    for (unsigned i = 0; i < 4; ++i) rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(resume, screen->currentPage());
    for (unsigned i = 1; i <= 6; ++i) {
        act(core::Action::kPrev);
        TEST_ASSERT_EQUAL_UINT32((resume - i) * pageBytes, screen->currentOffset());
    }
    act(core::Action::kHome);
    TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);
}

void test_reader_upgrades_a_wrapped_v4_index_and_reuses_the_nearest_checkpoint() {
    check_reader_v4_upgrade(512);  // Already at EOF, resume is outside the window.
    check_reader_v4_upgrade(256);  // Continue a partial index across a stride change.
}

void test_reader_index_history_during_scan_and_failed_eof_retry() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    constexpr auto path = "/books/history.txt";
    uint8_t book[3072];
    for (unsigned i = 0; i < sizeof(book); ++i) book[i] = i % 2 ? '\n' : 'a';
    TEST_ASSERT_TRUE(fs.writeAll(path, book, sizeof(book)));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.config().readingFontSizePx = 24;
    static gfx::StaticFramebuffer<296, 128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 0;
    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    auto* screen = static_cast<apps::ReaderScreen*>(rt.topScreen());
    auto& index = rt.arena().reader()->pageIndex;
    auto render = [&] { rt.render(canvas, font, panel); };
    auto act = [&](core::Action a) { rt.dispatchEvent(core::Event::makeAction(a, ++now)); render(); };
    render();
    for (int i = 0; i < 5; ++i) act(core::Action::kNext);
    TEST_ASSERT_FALSE(screen->hasPendingUnsavedProgress());
    TEST_ASSERT_EQUAL_UINT(0, flash.indexWrites);
    for (int i = 0; i < 50; ++i) rt.tick(++now);
    TEST_ASSERT_TRUE(index.beforeWindow(screen->currentOffset()));
    TEST_ASSERT_FALSE(index.isComplete());
    for (int i = 4; i >= 0; --i) {
        act(core::Action::kPrev);
        TEST_ASSERT_EQUAL_UINT32(i, screen->currentPage());
        TEST_ASSERT_EQUAL_UINT32(6 * i, screen->currentOffset());
    }
    flash.failIndexWrite = true;
    for (int i = 0; i < 160; ++i) rt.tick(++now);
    TEST_ASSERT_TRUE(index.isComplete());
    TEST_ASSERT_EQUAL_UINT(1, flash.failedIndexWrites);
    flash.failIndexWrite = false;
    act(core::Action::kHome);
    TEST_ASSERT_EQUAL_UINT(2, flash.indexWrites);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    render();
    TEST_ASSERT_TRUE(rt.arena().reader()->pageIndex.loadedFromCache());
    TEST_ASSERT_TRUE(rt.arena().reader()->pageIndex.isComplete());
    act(core::Action::kHome);
}

void test_reader_sd_index_resumes_after_removal_and_cold_wake() {
    SimBackend flash, card;
    vfs::MountTable fs;
    constexpr auto partition = "/mnt/mmcblk0p1";
    constexpr auto path = "/mnt/mmcblk0p1/long.txt";
    // UTF-16LE with BOM, 1020 one-character lines, three lines per page at 24 px.
    uint8_t book[2 + 1020 * 4]{0xff, 0xfe};
    for (size_t i = 2; i < sizeof(book); i += 4) {
        book[i] = 'x';
        book[i + 2] = '\n';
    }
    TEST_ASSERT_TRUE(card.writeAll("/long.txt", book, sizeof(book)));
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    TEST_ASSERT_TRUE(fs.mount(partition, &card, true));
    services::Config config{};
    services::configInitDefaults(config);
    config.startupScreen = static_cast<uint8_t>(services::StartupScreen::kReader);
    config.readingFontSizePx = 24;
    std::strcpy(config.lastBookPath, path);
    TEST_ASSERT_TRUE(services::ConfigStore::save(fs, config));

    static gfx::StaticFramebuffer<296, 128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t partial = 0;
    for (unsigned boot = 0; boot < 3; ++boot) {
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapSd);
        apps::registerAllApps(rt);
        uint32_t now = 1000;
        rt.start(canvas.bounds(), now);
        TEST_ASSERT_NOT_NULL(rt.arena().reader());
        rt.render(canvas, font, panel);
        auto& index = rt.arena().reader()->pageIndex;
        auto* screen = static_cast<apps::ReaderScreen*>(rt.topScreen());
        TEST_ASSERT_TRUE(fs.isReadOnly(partition));
        if (boot == 0) {
            for (unsigned i = 0; i < 50 && index.indexedPages() <= 140; ++i) rt.tick(++now);
            partial = index.indexedPages();
            TEST_ASSERT_GREATER_THAN_UINT32(reader::PageIndex::kCacheCap, partial);
            TEST_ASSERT_TRUE(fs.unmount(partition));
            rt.tick(++now);
            TEST_ASSERT_TRUE(rt.lastError().code == core::ErrorCode::kIoError);
            TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
            TEST_ASSERT_FALSE(index.isComplete());
            TEST_ASSERT_EQUAL_UINT32(partial, index.indexedPages());
            TEST_ASSERT_EQUAL_UINT32(2, screen->currentOffset());
        } else {
            TEST_ASSERT_TRUE(index.loadedFromCache());
            if (boot == 1) {
                TEST_ASSERT_EQUAL_UINT32(partial, index.indexedPages());
                TEST_ASSERT_EQUAL_UINT32(2, screen->currentOffset());
                rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, ++now));
                rt.render(canvas, font, panel);
            } else {
                TEST_ASSERT_TRUE(index.isComplete());
                TEST_ASSERT_EQUAL_UINT32(340, index.indexedPages());
            }
            for (unsigned i = 0; i < 100 && rt.tasks().hasPendingWork(); ++i) rt.tick(++now);
            TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
            TEST_ASSERT_TRUE(index.isComplete());
            TEST_ASSERT_EQUAL_UINT32(340, index.indexedPages());
            TEST_ASSERT_EQUAL_UINT32(14, screen->currentOffset());
            TEST_ASSERT_EQUAL_UINT32(1, screen->currentPage());
        }
        TEST_ASSERT_TRUE(rt.prepareForSleep(core::SleepReason::kManual));
        TEST_ASSERT_FALSE(rt.arena().hasOwner());
        if (boot == 0) TEST_ASSERT_TRUE(fs.mount(partition, &card, true));
    }
}

void test_reader_publishes_single_page_index_after_layout_change() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    constexpr auto path = "/books/one.txt";
    TEST_ASSERT_TRUE(fs.writeAll(path, reinterpret_cast<const uint8_t*>("One"), 3));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapNone);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<296, 128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 0;
    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT(0, flash.indexWrites);
    rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);
    auto& ws = *rt.arena().reader();
    const auto hash = ws.pageIndex.layoutHash();
    using A = core::Action;
    auto act = [&](A a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        rt.render(canvas, font, panel);
    };
    act(A::kConfirm); act(A::kNext); act(A::kNext); act(A::kConfirm);
    act(A::kConfirm); act(A::kBack);
    TEST_ASSERT_NOT_EQUAL(hash, ws.pageIndex.layoutHash());
    TEST_ASSERT_TRUE(ws.pageIndex.isComplete());
    TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);
    rt.tick(++now);
    rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT(2, flash.indexWrites);
    act(A::kHome);
    TEST_ASSERT_EQUAL_UINT(2, flash.indexWrites);
}

void test_reader_index_cancel_reflow_and_cache_failure_preserve_book_state() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    constexpr auto path = "/books/layout.txt";
    uint8_t book[2500];
    std::memset(book, 'x', sizeof(book));
    TEST_ASSERT_TRUE(fs.writeAll(path, book, sizeof(book)));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<296, 128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 1000;
    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    auto* rdr = static_cast<apps::ReaderScreen*>(rt.topScreen());
    using A = core::Action;
    auto act = [&](A a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        rt.render(canvas, font, panel);
    };
    rt.render(canvas, font, panel);
    auto& index = rt.arena().reader()->pageIndex;
    const auto initial = index.layoutHash();
    act(A::kConfirm); act(A::kNext); act(A::kNext); act(A::kConfirm);
    act(A::kConfirm);  // Font size changes while layout settings remain visible.
    TEST_ASSERT_EQUAL_UINT(1, rt.tasks().activeCount());
    rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(1, index.indexedPages());
    act(A::kBack);
    TEST_ASSERT_NOT_EQUAL(initial, index.layoutHash());
    TEST_ASSERT_EQUAL_UINT(2, rt.tasks().activeCount());
    act(A::kConfirm); act(A::kNext); act(A::kNext); act(A::kConfirm);
    for (int i = 0; i < 5; ++i) act(A::kNext);
    act(A::kConfirm);  // Changing the encoding restarts only the chapter scan.
    TEST_ASSERT_EQUAL_UINT(1, rt.tasks().activeCount());
    act(A::kBack);
    TEST_ASSERT_EQUAL_UINT(2, rt.tasks().activeCount());
    act(A::kNext);
    const auto saved = rdr->currentOffset();
    TEST_ASSERT_GREATER_THAN_UINT32(0, saved);
    flash.failIndexWrite = true;
    rt.commands().push(core::Command::simple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    TEST_ASSERT_TRUE(rt.state().transferActive);
    TEST_ASSERT_GREATER_THAN_UINT(0, flash.failedIndexWrites);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    flash.failIndexWrite = false;
    rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer));
    rt.processCommands();
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT32(saved, rdr->currentOffset());
    TEST_ASSERT_EQUAL_UINT32(saved, rt.arena().reader()->state.resumeOffset());
    TEST_ASSERT_EQUAL_UINT(2, rt.tasks().activeCount());
    act(A::kHome);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
}

void test_jump_chapters_and_cancel_incremental_pagination() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    char text[2000];
    std::memset(text, 'x', sizeof(text));
    const char* headings = "Chapter 1 One\nFirst\nChapter 2 Two\n";
    std::memcpy(text, headings, std::strlen(headings));
    for (size_t i = 50; i < sizeof(text); i += 10) text[i] = '\n';
    TEST_ASSERT_TRUE(vfs.writeAll("/books/chapters.txt", reinterpret_cast<uint8_t*>(text), sizeof(text)));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<296,128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    rt.start(canvas.bounds(), 1000);
    rt.commands().push(core::Command::openBook("/books/chapters.txt"));
    rt.processCommands();
    uint32_t t = 1000;
    auto render = [&]() { rt.render(canvas, font, panel); };
    using A = core::Action;
    auto act = [&](A a) { rt.dispatchEvent(core::Event::makeAction(a, ++t)); render(); };
    auto jump = [&]() { act(A::kConfirm); act(A::kNext); act(A::kConfirm); };
    auto page = [&]() { jump(); act(A::kNext); act(A::kConfirm); };
    auto* rdr = static_cast<apps::ReaderScreen*>(rt.topScreen());
    auto& index = rt.arena().reader()->pageIndex;
    rt.tick(++t);
    render();
    TEST_ASSERT_EQUAL_UINT16(2, rt.arena().reader()->chapters.count());
    jump(); act(A::kPrev); act(A::kConfirm);
    const uint32_t ch2Off = static_cast<uint32_t>(std::strstr(headings, "Chapter 2") - headings);
    TEST_ASSERT_EQUAL_UINT32(ch2Off, rdr->currentOffset());
    // Now Jump menu has 6 items including Return to Previous at index 5.
    jump(); act(A::kPrev); act(A::kPrev); act(A::kConfirm); // Next Chapter (last chapter, no wrap)
    TEST_ASSERT_EQUAL_UINT32(ch2Off, rdr->currentOffset());
    jump(); act(A::kPrev); act(A::kConfirm); // Return to Previous -> offset 0
    TEST_ASSERT_EQUAL_UINT32(0, rdr->currentOffset());
    jump(); act(A::kPrev); act(A::kConfirm); // Return to Previous toggles back -> ch2Off
    TEST_ASSERT_EQUAL_UINT32(ch2Off, rdr->currentOffset());
    jump(); act(A::kPrev); act(A::kPrev); act(A::kPrev); act(A::kConfirm); // Prev Chapter -> 0
    TEST_ASSERT_EQUAL_UINT32(0, rdr->currentOffset());
    page(); act(A::kQuickHold); act(A::kNext); act(A::kConfirm);
    TEST_ASSERT_FALSE(rt.sleepRequested());
    TEST_ASSERT_EQUAL_UINT32(1, index.indexedPages());
    rt.tick(++t);
    TEST_ASSERT_EQUAL_UINT32(5, index.indexedPages());
    act(A::kBack);
    rt.tick(++t);
    TEST_ASSERT_EQUAL_UINT32(5, index.indexedPages());  // Chapter scan's turn.
    TEST_ASSERT_EQUAL_UINT32(0, rdr->currentOffset());
    page(); act(A::kNext); act(A::kNext); act(A::kNext); act(A::kConfirm);
    for (int i = 0; i < 2; ++i) {
        const auto before = index.indexedPages();
        rt.tick(++t);
        TEST_ASSERT_EQUAL_UINT32(before + (i == 0 ? 4 : 0), index.indexedPages());
        render();
    }
    TEST_ASSERT_EQUAL_UINT32(3, rdr->currentPage());
    const auto saved = rdr->currentOffset();
    page(); act(A::kQuickHold); act(A::kQuickHold); act(A::kNext); act(A::kConfirm);
    for (int i = 0; i < 100 && !index.isComplete(); ++i) rt.tick(++t);
    TEST_ASSERT_TRUE(index.isComplete());
    TEST_ASSERT_EQUAL_UINT32(saved, rdr->currentOffset());
    TEST_ASSERT_EQUAL_UINT32(3, rdr->currentPage());
}

void test_jump_rebuilds_old_window_and_preserves_position_on_read_failure() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    // Keep page 131 outside the most recent 128 even after the scan reaches EOF.
    static char book[3072];
    size_t len = 0;
    for (int i = 1; i <= 66; ++i) {
        len += std::snprintf(book + len, sizeof(book) - len, "Chapter %d\n", i);
    }
    while (len + 2 <= sizeof(book)) {
        book[len++] = 'a';
        book[len++] = '\n';
    }
    constexpr auto path = "/books/large.txt";
    TEST_ASSERT_TRUE(vfs.writeAll(path, reinterpret_cast<const uint8_t*>(book), len));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.config().readingFontSizePx = 24;
    static gfx::StaticFramebuffer<296,128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t t = 1000;
    rt.start(canvas.bounds(), t);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    auto* rdr = static_cast<apps::ReaderScreen*>(rt.topScreen());
    auto& ws = *rt.arena().reader();
    using A = core::Action;
    auto act = [&](A a) { rt.dispatchEvent(core::Event::makeAction(a, ++t)); rt.render(canvas, font, panel); };
    auto jump = [&](A direction) {
        act(A::kConfirm); act(A::kNext); act(A::kConfirm);
        act(A::kNext); act(A::kConfirm);
        act(A::kQuickHold);
        for (int i = 0; i < 3; ++i) act(direction);
        act(A::kQuickHold); act(direction); act(A::kConfirm);
    };
    rt.render(canvas, font, panel);
    jump(A::kNext);
    bool sawFirstGroup = false;
    for (int i = 0; i < 256 && rt.tasks().hasPendingWork(); ++i) {
        const auto before = ws.pageIndex.indexedPages();
        rt.tick(++t);
        TEST_ASSERT_LESS_OR_EQUAL_UINT32(before + 4, ws.pageIndex.indexedPages());
        if (ws.chapters.count() == 64 && !ws.chapters.hasPrevWindow()) {
            TEST_ASSERT_TRUE(ws.chapters.cursor() < ws.doc.size());
            TEST_ASSERT_EQUAL_STRING("Chapter 64", ws.chapters.entry(63).title);
            sawFirstGroup = true;
        }
    }
    rt.render(canvas, font, panel);
    TEST_ASSERT_TRUE(ws.pageIndex.isComplete());
    const auto total = ws.pageIndex.indexedPages();
    TEST_ASSERT_GREATER_THAN_UINT32(130 + reader::PageIndex::kCacheCap, total);
    TEST_ASSERT_TRUE(sawFirstGroup);
    TEST_ASSERT_EQUAL_UINT16(4, ws.chapters.count());  // Two retained headings plus chapters 65 and 66.
    TEST_ASSERT_EQUAL_STRING("Chapter 63", ws.chapters.entry(0).title);
    TEST_ASSERT_EQUAL_STRING("Chapter 66", ws.chapters.entry(3).title);
    TEST_ASSERT_EQUAL_UINT32(ws.doc.size(), ws.chapters.cursor());
    TEST_ASSERT_EQUAL_UINT32(130, rdr->currentPage());
    TEST_ASSERT_TRUE(ws.pageIndex.beforeWindow(0));
    jump(A::kPrev);
    rt.tick(++t);
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT32(0, rdr->currentPage());
    TEST_ASSERT_EQUAL_UINT32(0, rdr->currentOffset());
    jump(A::kNext);
    TEST_ASSERT_TRUE(rt.tasks().hasPendingWork());
    TEST_ASSERT_TRUE(vfs.remove(path));
    rt.tick(++t);
    TEST_ASSERT_TRUE(rt.lastError().code == core::ErrorCode::kIoError);
    TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    TEST_ASSERT_EQUAL_UINT32(0, rdr->currentOffset());
    TEST_ASSERT_TRUE(vfs.writeAll(path, reinterpret_cast<const uint8_t*>(book), len));
    rt.tick(++t);
    TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
    TEST_ASSERT_EQUAL_UINT32(total, ws.pageIndex.indexedPages());
    TEST_ASSERT_TRUE(ws.pageIndex.isComplete());
    act(A::kNext);
    TEST_ASSERT_TRUE(rdr->currentOffset() > 0);
    act(A::kPrev);
    TEST_ASSERT_EQUAL_UINT32(0, rdr->currentOffset());
    TEST_ASSERT_EQUAL_UINT32(total, ws.pageIndex.indexedPages());
    for (int i = 0; i < 10; ++i) rt.tick(++t);  // First tick retires the old, complete group.
    TEST_ASSERT_TRUE(ws.chapters.isComplete());
    TEST_ASSERT_EQUAL_STRING("Chapter 1", ws.chapters.entry(0).title);
}

void test_sd_book_and_fonts_load_only_on_demand() {
    using core::Action;
    for (const auto startup : {services::StartupScreen::kLauncher, services::StartupScreen::kReader}) {
        SimBackend flash, card;
        FakeSdStorage sd;
        sd.state = core::SdTableState::kUnprobed;
        sd.count = 1;
        sd.parts[0].state = core::PartitionState::kMounted;
        vfs::MountTable fs;
        TEST_ASSERT_TRUE(fs.mount("/", &flash));
        TEST_ASSERT_TRUE(fs.mount("/mnt/mmcblk0p1", &card, true));
        fs.setSdStorage(&sd);
        const uint8_t book[] = "Chapter 1\nA short page on the card.\n";
        TEST_ASSERT_TRUE(card.writeAll("/book.txt", book, sizeof(book) - 1u));
        uint8_t rfnt[256]{};
        const size_t rfntLen = buildTestRfnt(rfnt, sizeof(rfnt));
        TEST_ASSERT_TRUE(card.writeAll("/fonts/reader.rfnt", rfnt, rfntLen));
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapSd | core::kCapWifi);
        rt.setSdStorage(&sd);
        apps::registerAllApps(rt);
        auto& cfg = rt.config();
        cfg.startupScreen = static_cast<uint8_t>(startup);
        cfg.standbyMode = static_cast<uint8_t>(services::StandbyMode::kProgressCard);
        std::strcpy(cfg.lastBookPath, "/mnt/mmcblk0p1/book.txt");
        std::strcpy(cfg.readingFontPath, "/mnt/mmcblk0p1/fonts/reader.rfnt");
        static gfx::StaticFramebuffer<296, 128> fb;
        auto canvas = fb.makeCanvas();
        gfx::EmergencyFont emergency;
        gfx::FontRenderer font(&emergency);
        NullPanel panel;
        rt.start(canvas.bounds(), 1000u);
        if (startup == services::StartupScreen::kLauncher) {
            rt.tick(1100u);
            rt.render(canvas, font, panel);
            apps::renderStandbyScreen(canvas, font, cfg, rt.state(), fs, core::SleepReason::kManual);
            rt.commands().push(core::Command::simple(core::CommandType::kEnterTransfer));
            rt.processCommands();
            TEST_ASSERT_TRUE(rt.state().transferActive);
            rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer));
            rt.processCommands();
            TEST_ASSERT_EQUAL_UINT(0, sd.refreshCalls);
            rt.dispatchEvent(core::Event::makeAction(Action::kPrev));
            rt.dispatchEvent(core::Event::makeAction(Action::kConfirm));
        }
        auto* ws = rt.arena().reader();
        TEST_ASSERT_NOT_NULL(ws);
        TEST_ASSERT_TRUE(ws->doc.isOpen() && ws->externalFont.isOpen());
        TEST_ASSERT_TRUE(rt.state().sdMounted);
        rt.render(canvas, font, panel);
        rt.tick(1200u);
        std::strcpy(cfg.uiFontPath, cfg.readingFontPath);
        TEST_ASSERT_TRUE(rt.reloadUiFont(true));
        TEST_ASSERT_EQUAL_UINT(1, sd.refreshCalls);
        TEST_ASSERT_EQUAL_UINT(0, sd.refreshStorageStatsCalls);
        rt.dispatchEvent(core::Event::makeAction(Action::kHome));
    }
}

void test_ui_font_and_reading_font_are_independent_with_fallbacks() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mkdir("/fonts"));
    uint8_t rfnt[256]{};
    const size_t rfntLen = buildTestRfnt(rfnt, sizeof(rfnt));
    TEST_ASSERT_GREATER_THAN_UINT(0u, rfntLen);
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/ui.rfnt", rfnt, rfntLen));
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/read.rfnt", rfnt, rfntLen));
    const char* book = "Chapter 1\nA quick sample page for font independence.\n";
    TEST_ASSERT_TRUE(vfs.writeAll("/books/hello.txt",
                                  reinterpret_cast<const uint8_t*>(book), std::strlen(book)));

    services::Config cfg{};
    services::configInitDefaults(cfg);
    std::snprintf(cfg.readingFontPath, sizeof(cfg.readingFontPath), "/fonts/read.rfnt");
    std::snprintf(cfg.uiFontPath, sizeof(cfg.uiFontPath), "/fonts/ui.rfnt");
    TEST_ASSERT_TRUE(services::ConfigStore::save(vfs, cfg));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    TEST_ASSERT_NOT_NULL(rt.uiFontSource());
    TEST_ASSERT_EQUAL_UINT8(16u, rt.uiFontSource()->pixelSize());

    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(rt.uiFontSource() ? rt.uiFontSource() : &emergency, &emergency);
    NullPanel panel;
    rt.start(canvas.bounds(), 1000u);
    rt.render(canvas, font, panel);

    rt.commands().push(core::Command::openBook("/books/hello.txt"));
    rt.processCommands();
    auto* ws = rt.arena().reader();
    TEST_ASSERT_NOT_NULL(ws);
    TEST_ASSERT_TRUE(ws->externalFont.isOpen());
    TEST_ASSERT_EQUAL_UINT32(core::fnv1a32("/fonts/read.rfnt"), ws->fontId);
    TEST_ASSERT_NOT_EQUAL(core::fnv1a32("/fonts/ui.rfnt"), ws->fontId);

    // Corrupt UI font falls back to Emergency Font without disturbing the open Reading font.
    const uint8_t badFont[] = {'R', 'F', 'N', 'T', 1, 12, 14, 12, 0xFF, 0xFF, 0x00, 0x00, 0, 0, 0, 0};
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/bad.rfnt", badFont, sizeof(badFont)));
    std::snprintf(rt.config().uiFontPath, sizeof(rt.config().uiFontPath),
                  "/fonts/bad.rfnt");
    rt.commands().push(core::Command::simple(core::CommandType::kSaveConfig));
    rt.processCommands();
    TEST_ASSERT_NULL(rt.uiFontSource());
    TEST_ASSERT_NOT_NULL(rt.arena().reader());
    TEST_ASSERT_TRUE(rt.arena().reader()->externalFont.isOpen());
    TEST_ASSERT_EQUAL_UINT32(core::fnv1a32("/fonts/read.rfnt"), rt.arena().reader()->fontId);

    gfx::FontRenderer fallbackFont(rt.uiFontSource() ? rt.uiFontSource() : &emergency, &emergency);
    rt.tick(1100u);
    rt.render(canvas, fallbackFont, panel);

    rt.config().uiFontPath[0] = '\0';
    rt.commands().push(core::Command::simple(core::CommandType::kSaveConfig));
    rt.processCommands();
    TEST_ASSERT_NULL(rt.uiFontSource());

    std::snprintf(rt.config().uiFontPath, sizeof(rt.config().uiFontPath),
                  "/fonts/ui.rfnt");
    rt.commands().push(core::Command::simple(core::CommandType::kSaveConfig));
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.uiFontSource());
    TEST_ASSERT_NOT_NULL(rt.arena().reader());
    TEST_ASSERT_TRUE(rt.arena().reader()->externalFont.isOpen());
    TEST_ASSERT_EQUAL_UINT32(core::fnv1a32("/fonts/read.rfnt"), rt.arena().reader()->fontId);

    // Removing the UI font file mid-session: glyph misses fall back to Emergency Font for menus,
    // and the next reload clears the stale source cleanly.
    const gfx::IFontSource* staleUiFont = rt.uiFontSource();
    TEST_ASSERT_TRUE(vfs.remove("/fonts/ui.rfnt"));
    gfx::FontRenderer menuFont(staleUiFont, &emergency);
    menuFont.setTargetPixelSize(12);
    TEST_ASSERT_GREATER_THAN_UINT16(0u, menuFont.measureText("Settings"));
    rt.render(canvas, menuFont, panel);
    rt.config().uiFontPath[0] = '\0';
    TEST_ASSERT_FALSE(rt.reloadUiFont(true));
    TEST_ASSERT_NULL(rt.uiFontSource());
}

void test_bundled_sarasa_is_a_reading_default_not_a_ui_override() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mkdir("/usr/fonts"));
    TEST_ASSERT_TRUE(vfs.mkdir("/fonts"));
    uint8_t rfnt[256]{};
    const size_t len = buildTestRfnt(rfnt, sizeof(rfnt));
    TEST_ASSERT_GREATER_THAN_UINT(0u, len);
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kSystemReadingFont, rfnt, len));
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/user.rfnt", rfnt, len));
    const uint8_t book[] = "Chapter 1\nHello";
    TEST_ASSERT_TRUE(vfs.writeAll("/books/test.txt", book, sizeof(book) - 1));

    auto check = [&](const char* selected, uint8_t sizePx, const char* expected, bool uiOpen) {
        runtime::AppRuntime rt;
        rt.init(&vfs, core::kCapNone);
        apps::registerAllApps(rt);
        rt.start({0, 0, 296, 128}, 1000u);
        std::snprintf(rt.config().readingFontPath, sizeof(rt.config().readingFontPath), "%s", selected);
        rt.config().readingFontSizePx = sizePx;
        rt.commands().push(core::Command::openBook("/books/test.txt"));
        rt.processCommands();
        const auto* ws = rt.arena().reader();
        TEST_ASSERT_NOT_NULL(ws);
        TEST_ASSERT_TRUE(ws->externalFont.isOpen());
        TEST_ASSERT_EQUAL_UINT32(core::fnv1a32(expected), ws->fontId);
        TEST_ASSERT_EQUAL_STRING(selected, rt.config().readingFontPath);
        TEST_ASSERT_EQUAL(uiOpen, rt.uiFontSource() != nullptr);
    };
    // Only sarasa16 present: used at both 12 px and 16 px; UI font stays null.
    check("", 12u, vfs::kSystemReadingFont, false);
    check("", 16u, vfs::kSystemReadingFont, false);

    // Both fusion12 and sarasa16 present: size-matched selection for empty readingFontPath.
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kSystemDefaultFont, rfnt, len));
    check("", 12u, vfs::kSystemDefaultFont, true);
    check("", 14u, vfs::kSystemDefaultFont, true);
    check("", 16u, vfs::kSystemReadingFont, true);
    check("", 20u, vfs::kSystemReadingFont, true);

    // Explicit readingFontPath overrides both system defaults at every size.
    check("/fonts/user.rfnt", 12u, "/fonts/user.rfnt", true);
    check("/fonts/user.rfnt", 16u, "/fonts/user.rfnt", true);

    // Cycling font size inside Reader Layout panel across 14 -> 16 reloads the matched font.
    {
        runtime::AppRuntime rt;
        rt.init(&vfs, core::kCapNone);
        apps::registerAllApps(rt);
        rt.start({0, 0, 296, 128}, 1000u);
        rt.config().readingFontSizePx = 14u;
        rt.commands().push(core::Command::openBook("/books/test.txt"));
        rt.processCommands();
        TEST_ASSERT_EQUAL_UINT32(core::fnv1a32(vfs::kSystemDefaultFont), rt.arena().reader()->fontId);
        // Menu -> row 2 (Layout) -> row 0 (Font Size: 14 -> 16).
        rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1050u));
        rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 1100u));
        rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 1150u));
        rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1200u));
        rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm, 1250u));
        TEST_ASSERT_EQUAL_UINT8(16u, rt.config().readingFontSizePx);
        TEST_ASSERT_EQUAL_UINT32(core::fnv1a32(vfs::kSystemReadingFont), rt.arena().reader()->fontId);
    }

    // Corrupt preferred font falls back cleanly to the other system font.
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kSystemReadingFont, rfnt, 4u));
    check("", 16u, vfs::kSystemDefaultFont, true);
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kSystemReadingFont, rfnt, len));
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kSystemDefaultFont, rfnt, 4u));
    check("", 12u, vfs::kSystemReadingFont, false);
}

void test_ui_font_default_uses_system_external_and_falls_back() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mkdir("/usr/fonts"));
    TEST_ASSERT_TRUE(vfs.mkdir("/fonts"));
    uint8_t rfnt[256]{};
    const size_t rfntLen = buildTestRfnt(rfnt, sizeof(rfnt));
    TEST_ASSERT_GREATER_THAN_UINT(0u, rfntLen);
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kSystemDefaultFont, rfnt, rfntLen));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    TEST_ASSERT_EQUAL_STRING("", rt.config().uiFontPath);
    TEST_ASSERT_NOT_NULL(rt.uiFontSource());
    TEST_ASSERT_EQUAL_UINT8(16u, rt.uiFontSource()->pixelSize());

    // An explicit UI font path overrides the system default.
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/ui.rfnt", rfnt, rfntLen));
    std::snprintf(rt.config().uiFontPath, sizeof(rt.config().uiFontPath), "/fonts/ui.rfnt");
    rt.commands().push(core::Command::simple(core::CommandType::kSaveConfig));
    rt.processCommands();
    TEST_ASSERT_TRUE(vfs.remove(vfs::kSystemDefaultFont));
    TEST_ASSERT_NOT_NULL(rt.uiFontSource());

    // Empty path returns to the missing system default and falls back to Emergency Font.
    rt.config().uiFontPath[0] = '\0';
    rt.commands().push(core::Command::simple(core::CommandType::kSaveConfig));
    rt.processCommands();
    TEST_ASSERT_NULL(rt.uiFontSource());

    // Reinstalling the system font is picked up; a forced reload clears stale open state.
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kSystemDefaultFont, rfnt, rfntLen));
    rt.commands().push(core::Command::simple(core::CommandType::kSaveConfig));
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.uiFontSource());
    const uint8_t badFont[] = {'R', 'F', 'N', 'T', 1, 12, 14, 12, 0xFF, 0xFF, 0x00, 0x00, 0, 0, 0, 0};
    TEST_ASSERT_TRUE(vfs.writeAll(vfs::kSystemDefaultFont, badFont, sizeof(badFont)));
    TEST_ASSERT_FALSE(rt.reloadUiFont(true, true));
    TEST_ASSERT_NULL(rt.uiFontSource());
}

namespace {

void makePreviewBmp(uint8_t (&bmp)[78], uint8_t pattern) {
    // 8x4, one white and one black palette entry. Each line is DWORD-aligned.
    bmp[0] = 'B'; bmp[1] = 'M'; bmp[2] = sizeof(bmp); bmp[10] = 62;
    bmp[14] = 40; bmp[18] = 8; bmp[22] = 4; bmp[26] = bmp[28] = 1;
    bmp[54] = bmp[55] = bmp[56] = 255;
    for (size_t i = 62; i < sizeof(bmp); i += 4) bmp[i] = pattern;
}

template <uint16_t W, uint16_t H>
void checkBmpNavigation() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash));
    TEST_ASSERT_TRUE(vfs.mkdir("/books"));
    uint8_t bmp[78]{};
    makePreviewBmp(bmp, 0xf0);
    TEST_ASSERT_TRUE(vfs.writeAll("/books/a.BmP", bmp, sizeof(bmp)));
    TEST_ASSERT_TRUE(vfs.writeAll("/books/b.txt", bmp, 2));
    makePreviewBmp(bmp, 0x0f);
    TEST_ASSERT_TRUE(vfs.writeAll("/books/c.bmp", bmp, sizeof(bmp)));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi);
    std::snprintf(rt.config().lastBookPath, sizeof(rt.config().lastBookPath), "/books/b.txt");
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<W, H> fb, reference;
    auto canvas = fb.makeCanvas();
    auto full = reference.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 1000;
    rt.start(canvas.bounds(), now);
    auto act = [&](core::Action action) {
        rt.dispatchEvent(core::Event::makeAction(action, ++now));
        rt.tick(++now);
        rt.render(canvas, font, panel);
    };
    auto checkRedraw = [&]() {
        rt.compositor().invalidateFull(false);
        rt.render(full, font, panel);
        TEST_ASSERT_EQUAL_MEMORY(full.data(), canvas.data(), canvas.bufferBytes());
    };
    auto finish = [&]() {
        for (int i = 0; i < 4 && rt.tasks().hasPendingWork(); ++i) rt.tick(++now);
        TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
        TEST_ASSERT_TRUE(rt.arena().files()->preview.ready());
        TEST_ASSERT_FALSE(rt.arena().files()->previewStream.isOpen());
        rt.render(canvas, font, panel);
        checkRedraw();
    };
    using core::Action;
    for (int i = 0; i < 4; ++i) act(Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    act(Action::kConfirm);
    TEST_ASSERT_NULL(rt.compositor().activeOverlay());
    TEST_ASSERT_TRUE(rt.tasks().hasPendingWork());
    TEST_ASSERT_EQUAL_STRING("a.BmP", rt.topScreen()->barTitle());
    checkRedraw();
    finish();
    const auto content = rt.compositor().contentRect();
    const int x = content.w / 2, y = content.y + content.h / 2;
    TEST_ASSERT_TRUE(canvas.getPixel(x - 4, y));
    TEST_ASSERT_FALSE(canvas.getPixel(x, y));
    rt.compositor().showToast("Test", now, 5);
    rt.render(canvas, font, panel);
    checkRedraw();
    now += 6;
    rt.tick(now);
    rt.render(canvas, font, panel);
    checkRedraw();

    act(Action::kNext);  // skip b.txt
    TEST_ASSERT_EQUAL_STRING("c.bmp", rt.topScreen()->barTitle());
    finish();
    TEST_ASSERT_FALSE(canvas.getPixel(x - 4, y));
    TEST_ASSERT_TRUE(canvas.getPixel(x, y));
    act(Action::kNext);  // wrap, then replace an in-flight decode
    TEST_ASSERT_EQUAL_STRING("a.BmP", rt.topScreen()->barTitle());
    act(Action::kPrev);
    TEST_ASSERT_EQUAL_STRING("c.bmp", rt.topScreen()->barTitle());
    TEST_ASSERT_EQUAL_UINT(1, rt.tasks().activeCount());
    act(Action::kBack);
    TEST_ASSERT_FALSE(rt.arena().files()->previewActive());
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    checkRedraw();
    act(Action::kConfirm);
    act(Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("c.bmp", rt.topScreen()->barTitle());
    rt.commands().push(core::Command::simple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.arena().transfer());
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer));
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.arena().files());
    TEST_ASSERT_FALSE(rt.arena().files()->previewActive());
    act(Action::kConfirm);
    act(Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("c.bmp", rt.topScreen()->barTitle());
    act(Action::kHome);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    TEST_ASSERT_NULL(rt.arena().files());
    TEST_ASSERT_EQUAL_STRING("/books/b.txt", rt.config().lastBookPath);
}

}  // namespace

void test_sd_program_validation_and_bounded_execution() {
    using core::Action;
    using core::ErrorCode;
    using Program = runtime::SdProgram;
    SimBackend card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/mnt/mmcblk0p1", &card, true));
    vfs::VfsReadStream stream;
    Program program;
    Program::Line line;
    auto load = [&](const std::string& source) {
        TEST_ASSERT_TRUE(card.writeAll("/a.inkapp", reinterpret_cast<const uint8_t*>(source.data()), source.size()));
        TEST_ASSERT_TRUE(stream.open(fs, "/mnt/mmcblk0p1/a.inkapp"));
        return program.load(stream);
    };
    TEST_ASSERT_TRUE(load("\xef\xbb\xbfINKAPP 1\r\n# test\r\npage 分数: {n}%\r\n"
                          "prev set -32768\nprev add -1\nnext set 32767\nnext add 1\n"
                          "ok ifeq -32768 2\nok goto 1\nok set 9\npage {n}\nok exit").ok());
    TEST_ASSERT_TRUE(program.handle(Action::kNext) == Program::Effect::kRedraw);
    program.handle(Action::kConfirm);  // Untaken condition, self-jump yields without executing set.
    program.formatLine(0, line);
    TEST_ASSERT_EQUAL_STRING("分数: 32767%", line);
    program.handle(Action::kPrev);
    program.handle(Action::kConfirm);
    program.formatLine(0, line);
    TEST_ASSERT_EQUAL_STRING("-32768", line);
    TEST_ASSERT_TRUE(program.handle(Action::kConfirm) == Program::Effect::kExit);

    const std::string header = "INKAPP 1\n";
    const std::string page = header + "page {n}\n";
    for (const char* invalid : {"prev add -", "ok add 32768", "next set -32769", "next goto 0",
                                "ok goto 2", "prev ifeq 0 17", "ok exit extra", "back exit", "ok run",
                                "text {n}{n}", "text \xff", "text x\ry", "text a\ntext b\ntext c\ntext d"}) {
        TEST_ASSERT_FALSE(load(page + invalid).ok());
        TEST_ASSERT_EQUAL_UINT(0, program.lineCount());
        TEST_ASSERT_TRUE(program.handle(Action::kNext) == Program::Effect::kNone);
    }
    TEST_ASSERT_EQUAL_UINT(4, load(page + "page unreachable\nok goto 3").detail);
    TEST_ASSERT_TRUE(load("INKAPP 2\npage x").code == ErrorCode::kUnsupported);
    TEST_ASSERT_FALSE(load(header).ok());
    TEST_ASSERT_FALSE(load(header + "next exit").ok());
    TEST_ASSERT_FALSE(load(page + '\0' + "ok exit").ok());
    TEST_ASSERT_FALSE(load(page + "text " + std::string(97, 'x')).ok());
    std::string many = page;
    for (int i = 0; i < 64; ++i) many += "next add 1\n";
    for (int i = 1; i < 16; ++i) many += "page test\n";
    TEST_ASSERT_TRUE(load(many).ok());
    program.handle(Action::kNext);
    program.formatLine(0, line);
    TEST_ASSERT_EQUAL_STRING("64", line);
    TEST_ASSERT_TRUE(load(many + "page extra").code == ErrorCode::kResourceExhausted);
    TEST_ASSERT_TRUE(load(many + "next exit").code == ErrorCode::kResourceExhausted);
    many += '#';
    many.resize(Program::kMaxBytes, 'x');
    TEST_ASSERT_TRUE(load(many).ok());
    TEST_ASSERT_TRUE(card.remove("/a.inkapp"));  // Removal after stat, before the read.
    TEST_ASSERT_TRUE(program.load(stream).code == ErrorCode::kIoError);
    const auto reads = card.readCalls;
    TEST_ASSERT_TRUE(load(many + "x").code == ErrorCode::kResourceExhausted);
    TEST_ASSERT_EQUAL_UINT(reads, card.readCalls);
}

void test_inkapp_package_reads_and_mount_identity() {
    using namespace runtime::inkapp;
    SimBackend card, other;
    vfs::MountTable fs;
    const char* mount = "/mnt/mmcblk0p2";
    const char* entry = "/mnt/mmcblk0p2/apps/A.InkApp";
    const uint8_t bytes[] = {0, 0xff, 'a', 'b'};
    TEST_ASSERT_TRUE(card.writeAll("/apps/A.InkApp", bytes, 1));
    TEST_ASSERT_TRUE(card.mkdir("/apps/A.assets"));
    TEST_ASSERT_TRUE(card.writeAll("/apps/A.assets/file", bytes, sizeof(bytes)));
    TEST_ASSERT_TRUE(fs.mount(mount, &card, true));
    vfs::VfsReadStream source;
    TEST_ASSERT_TRUE(source.open(fs, entry));
    ForegroundHost host(7);
    const Text root{"pkg:/", 5}, path{"pkg:/file", 9};
    TEST_ASSERT_TRUE(host.bindPackage(fs, source));
    TEST_ASSERT_FALSE(source.isOpen());
    TEST_ASSERT_TRUE(host.fsStat({7, 1}, {root}) == Code::kDenied);
    host.allowPackage();
    TEST_ASSERT_EQUAL_UINT32(ForegroundHost::kPackage, host.info().grants);
    TEST_ASSERT_TRUE(host.fsRead({6, 1}, {path, 0, 1}) == Code::kStale);
    TEST_ASSERT_TRUE(host.fsStat({7, 1}, {{"data:/file", 10}}) == Code::kDenied);
    TEST_ASSERT_TRUE(host.fsRead({7, 1}, {path, 0, 0}) == Code::kInvalid);
    TEST_ASSERT_TRUE(host.fsRead({7, 1}, {path, 0, host.info().limits.responseBytes + 1}) == Code::kQuota);
    TEST_ASSERT_TRUE(host.fsStat({7, 1}, {{"pkg:/a\0b", 8}}) == Code::kInvalid);
    for (const char* bad : {"pkg:/../file", "pkg:/./x", "pkg://file", "pkg:/a//b", "pkg:/a/", "pkg:/.. /x",
                            "pkg:/x.", "pkg:/ x", "pkg:/a:b", "pkg:/a\\b", "pkg:/\xff"}) {
        TEST_ASSERT_TRUE(host.fsStat({7, 1}, {{bad, static_cast<uint32_t>(std::strlen(bad))}}) == Code::kInvalid);
    }
    const std::string huge = "pkg:/" + std::string(215, 'x');
    TEST_ASSERT_TRUE(host.fsStat({7, 1}, {{huge.data(), static_cast<uint32_t>(huge.size())}}) == Code::kQuota);
    TEST_ASSERT_TRUE(host.fsStat({7, 1}, {root}) == Code::kOk);
    auto tick = [&]() {
        host.step({96, 0});
        return host.poll();
    };
    TEST_ASSERT_EQUAL_UINT32(0, host.poll().ticket.sequence); // poll never performs I/O.
    auto reply = tick();
    TEST_ASSERT_TRUE(reply.code == Code::kOk && reply.directory && !reply.size);
    TEST_ASSERT_TRUE(host.fsStat({7, 2}, {{"pkg:/missing", 12}}) == Code::kOk);
    TEST_ASSERT_TRUE(tick().code == Code::kNotFound);
    char borrowed[] = "pkg:/file-extra";
    TEST_ASSERT_TRUE(host.fsRead({7, 3}, {{borrowed, 9}, 1, 96}) == Code::kOk);
    borrowed[5] = 'X';
    TEST_ASSERT_TRUE(host.fsStat({7, 4}, {root}) == Code::kBusy);
    host.allowTimer();
    TEST_ASSERT_TRUE(host.timerAfter({7, 4}, {10}) == Code::kOk);
    TEST_ASSERT_TRUE(host.ready(2));
    TEST_ASSERT_EQUAL_UINT32(0, tick().ticket.sequence); // Only stat this tick.
    TEST_ASSERT_EQUAL_UINT(0, card.readCalls);
    host.step({1, 0});
    TEST_ASSERT_EQUAL_UINT32(0, host.poll().ticket.sequence);
    TEST_ASSERT_EQUAL_UINT(1, card.readCalls);
    host.step({0, 0});
    TEST_ASSERT_EQUAL_UINT(1, card.readCalls);
    reply = tick();
    TEST_ASSERT_TRUE(reply.ticket.sequence == 3 && reply.size == 4 && reply.data.size == 3);
    TEST_ASSERT_EQUAL_MEMORY(bytes + 1, reply.data.data, 3);
    host.advance(10);
    TEST_ASSERT_EQUAL_UINT32(4, tick().ticket.sequence);
    TEST_ASSERT_TRUE(host.fsRead({7, 5}, {path, 4, 1}) == Code::kOk);
    reply = tick();
    TEST_ASSERT_TRUE(reply.code == Code::kOk && reply.size == 4 && !reply.data.size);
    TEST_ASSERT_TRUE(host.fsRead({7, 6}, {path, UINT32_MAX, 1}) == Code::kOk);
    TEST_ASSERT_TRUE(tick().code == Code::kInvalid);
    TEST_ASSERT_TRUE(host.fsRead({7, 7}, {path, 0, 4}) == Code::kOk);
    TEST_ASSERT_EQUAL_UINT32(0, tick().ticket.sequence);
    TEST_ASSERT_TRUE(host.cancel({7, 7}) == Code::kOk);
    TEST_ASSERT_TRUE(tick().code == Code::kCancelled);
    TEST_ASSERT_EQUAL_UINT(2, card.readCalls);
    TEST_ASSERT_TRUE(host.fsRead({7, 8}, {path, 0, 4}) == Code::kOk);
    TEST_ASSERT_EQUAL_UINT32(0, tick().ticket.sequence);
    TEST_ASSERT_TRUE(card.writeAll("/apps/A.assets/file", bytes, 2)); // Simulate a short backend read.
    reply = tick();
    TEST_ASSERT_TRUE(reply.code == Code::kIo && !reply.data.size && !reply.size);
    TEST_ASSERT_TRUE(host.fsStat({7, 9}, {path}) == Code::kQuota);
    host.advance(1000);
    TEST_ASSERT_TRUE(host.fsStat({7, 9}, {path}) == Code::kOk);
    host.step({1, 0});
    TEST_ASSERT_TRUE(host.cancel({7, 9}) == Code::kOk); // Completed stat wins.
    reply = tick();
    TEST_ASSERT_TRUE(reply.code == Code::kOk && reply.size == 2 && !reply.directory);
    TEST_ASSERT_TRUE(host.fsRead({7, 10}, {path, 0, 1}) == Code::kOk);
    host.advance(1000 + ForegroundHost::kMaxDelayMs);
    TEST_ASSERT_TRUE(tick().code == Code::kTimeout);
    TEST_ASSERT_TRUE(host.fsRead({7, 11}, {path, 0, 1}) == Code::kOk);
    TEST_ASSERT_EQUAL_UINT32(0, tick().ticket.sequence);
    TEST_ASSERT_TRUE(fs.mount(mount, &other, true));
    TEST_ASSERT_FALSE(host.current());
    TEST_ASSERT_TRUE(tick().code == Code::kRemoved);
    TEST_ASSERT_TRUE(host.fsStat({7, 12}, {root}) == Code::kRemoved);
    TEST_ASSERT_EQUAL_UINT(0, other.readCalls);
    host.close();
    TEST_ASSERT_TRUE(host.fsStat({7, 12}, {root}) == Code::kStale);
}

class FakeGet final : public runtime::inkapp::IHttpGet {
public:
    using Code = runtime::inkapp::Code;
    explicit FakeGet(const char* origin = "https://example.org") : IHttpGet(origin) {}
    unsigned calls = 0, stops = 0;
    uint16_t status = 200;
    Code result = Code::kOk;
    bool ready = false;
    uint8_t* dst = nullptr;
    std::string url, body = "NEWS";
    Code begin(runtime::inkapp::Text address, uint32_t, uint8_t* out, uint32_t cap) override {
        if (dst || cap != 96) return Code::kBusy;
        ++calls;
        dst = out;
        url.assign(address.data, address.size);
        return Code::kOk;
    }
    bool poll(Code& code, uint16_t& http, uint32_t& size) override {
        if (!ready) return false;
        code = result;
        http = status;
        if (body.size() <= 96) std::memcpy(dst, body.data(), body.size());
        size = body.size();
        return true;
    }
    void stop() override { ++stops; dst = nullptr; }
};

void test_inkapp_get_session_timeout_and_removal() {
    using namespace runtime::inkapp;
    SimBackend card;
    vfs::MountTable fs;
    const char* root = "/mnt/mmcblk0p1";
    const char* path = "/mnt/mmcblk0p1/brief.inkapp";
    TEST_ASSERT_TRUE(fs.mount(root, &card, true));
    std::ifstream input("../examples/inkapp-v2/brief.inkapp", std::ios::binary);
    const std::string brief{std::istreambuf_iterator<char>(input), {}};
    TEST_ASSERT_FALSE(brief.empty());
    TEST_ASSERT_TRUE(card.writeAll("/brief.inkapp", reinterpret_cast<const uint8_t*>(brief.data()), brief.size()));
    FakeGet get, mismatch("https://example.com");
    runtime::FilesWorkspace ws;
    TEST_ASSERT_TRUE(ws.openProgram(fs, path, 1, &mismatch).ok());
    TEST_ASSERT_EQUAL_UINT32(0, ws.run.prompts & ForegroundHost::kNet);
    ws.closeProgram();
    TEST_ASSERT_TRUE(ws.openProgram(fs, path, 2, &get).ok());
    auto& h = ws.run.host;
    HttpRequest req{Method::kGet, {"https://example.org/a", 21}, {}, {}, 25};
    TEST_ASSERT_TRUE(h.httpRequest({2, 1}, req) == Code::kDenied);
    h.allowNetwork();
    TEST_ASSERT_TRUE(h.httpRequest({1, 1}, req) == Code::kStale);
    auto bad = req;
    bad.url = {"https://example.org.invalid/", 28};
    TEST_ASSERT_TRUE(h.httpRequest({2, 1}, bad) == Code::kDenied);
    bad.url = {"http://example.org/a", 20};
    TEST_ASSERT_TRUE(h.httpRequest({2, 1}, bad) == Code::kDenied);
    bad = req;
    bad.method = Method::kPost;
    TEST_ASSERT_TRUE(h.httpRequest({2, 1}, bad) == Code::kUnsupported);
    TEST_ASSERT_EQUAL_UINT(0, get.calls);
    h.advance(UINT32_MAX - 10);
    TEST_ASSERT_TRUE(h.httpRequest({2, 1}, req) == Code::kOk);
    TEST_ASSERT_TRUE(h.httpRequest({2, 2}, req) == Code::kBusy);
    h.advance(13);
    h.step({96, 0});
    TEST_ASSERT_EQUAL_UINT32(0, h.poll().ticket.sequence);
    h.advance(14);
    h.step({96, 0});
    TEST_ASSERT_TRUE(h.poll().code == Code::kTimeout);
    TEST_ASSERT_TRUE(h.httpRequest({2, 2}, req) == Code::kOk);
    TEST_ASSERT_TRUE(h.cancel({2, 2}) == Code::kOk);
    TEST_ASSERT_TRUE(h.poll().code == Code::kCancelled);
    TEST_ASSERT_EQUAL_UINT32(0, h.poll().ticket.sequence);
    get.ready = true;
    get.result = Code::kTls;
    TEST_ASSERT_TRUE(h.httpRequest({2, 3}, req) == Code::kOk);
    h.step({96, 0});
    const Reply tls = h.poll();
    TEST_ASSERT_TRUE(tls.code == Code::kTls && !tls.data.size && !tls.status);
    TEST_ASSERT_TRUE(h.httpRequest({2, 4}, req) == Code::kOk);
    TEST_ASSERT_TRUE(fs.unmount(root));
    h.step({96, 0});
    TEST_ASSERT_TRUE(h.poll().code == Code::kRemoved);
    TEST_ASSERT_EQUAL_UINT(4, get.stops);
    TEST_ASSERT_NULL(get.dst);
}

void test_inkapp_data_policy_and_capacity() {
    using namespace runtime::inkapp;
    SimBackend card;
    vfs::MountTable fs;
    const char* root = "/mnt/mmcblk0p1";
    const char* path = "/mnt/mmcblk0p1/check.inkapp";
    TEST_ASSERT_TRUE(fs.mount(root, &card, true));
    runtime::FilesWorkspace ws;
    const std::string optional = R"({"format":"INKAPP 2.0","id":"org.test","version":"1.0.0","name":"Check",
        "requires":[],"optional":["data.write"],"origins":[],"minimum":{},
        "vars":{},"start":"p","pages":{"p":["test"]},"on":{}})";
    auto load = [&](const std::string& text, unsigned id) {
        if (ws.programActive) ws.closeProgram();
        TEST_ASSERT_TRUE(card.writeAll("/check.inkapp", reinterpret_cast<const uint8_t*>(text.data()), text.size()));
        return ws.openProgram(fs, path, id);
    };
    const std::string padding(Program::kMaxBytes - optional.size(), ' ');
    TEST_ASSERT_TRUE(load(optional + padding, 1).ok());
    TEST_ASSERT_TRUE(ws.run.app.active());
    TEST_ASSERT_EQUAL_UINT(0, ws.run.host.info().limits.dataBytes);
    std::string required = optional;
    const std::string field = "[],\"optional\":[\"data.write\"]";
    required.replace(required.find(field), field.size(), "[\"data.write\"],\"optional\":[]");
    TEST_ASSERT_TRUE(load(required + padding, 2).code == core::ErrorCode::kUnsupported);
    TEST_ASSERT_FALSE(ws.programActive);
    TEST_ASSERT_TRUE(load(required, 3).ok());
    auto& h = ws.run.host;
    h.allowData(ForegroundHost::kDataWrite);
    TEST_ASSERT_TRUE(ws.run.app.start().ok());
    const FsWrite save{{"data:/a", 7}, {}, true};
    card.readOnly = true; // Backend remains locked even when Files lifts its own policy.
    TEST_ASSERT_TRUE(h.fsWrite({3, 1}, save) == Code::kOk);
    for (int i = 0; i < 3; ++i) h.step({96, 0});
    TEST_ASSERT_TRUE(h.poll().code == Code::kReadOnly);
    TEST_ASSERT_FALSE(card.stat("/InkSlip").exists);
    card.readOnly = false;
    TEST_ASSERT_TRUE(fs.isReadOnly(root));
    TEST_ASSERT_TRUE(h.fsWrite({3, 2}, save) == Code::kOk);
    for (int i = 0; i < 5; ++i) h.step({96, 0});
    TEST_ASSERT_TRUE(h.cancel({3, 2}) == Code::kOk);
    TEST_ASSERT_TRUE(h.poll().code == Code::kCancelled);
    TEST_ASSERT_EQUAL_UINT(0, card.saveWrites);
    TEST_ASSERT_TRUE(h.fsWrite({3, 3}, save) == Code::kOk);
    for (int i = 0; i < 6; ++i) h.step({96, 0});
    TEST_ASSERT_EQUAL_UINT(1, card.saveWrites);
    TEST_ASSERT_TRUE(h.cancel({3, 3}) == Code::kOk);
    for (int i = 0; i < 8; ++i) h.step({96, 0});
    const auto result = h.poll();
    TEST_ASSERT_TRUE(result.ticket.sequence == 3 && result.code == Code::kOk); // Commit won the race.
    TEST_ASSERT_TRUE(fs.isReadOnly(root));
}

void test_inkapp_central_storage_identity_and_recovery() {
    using namespace runtime::inkapp;
    using Host = ForegroundHost;
    SimBackend card, first, flash;
    FakeSdStorage sd;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    TEST_ASSERT_TRUE(fs.mount("/mnt/mmcblk0p5", &card, true));
    TEST_ASSERT_TRUE(fs.mount("/mnt/mmcblk0p2", &first));
    TEST_ASSERT_EQUAL_UINT(2, fs.firstSdPartition()); // Virtual mount order must not select p5.
    fs.setSdStorage(&sd);
    sd.count = 3;
    sd.parts[0].number = 5;
    sd.parts[0].state = core::PartitionState::kMounted;
    sd.parts[1].number = 1;
    sd.parts[1].state = core::PartitionState::kUnsupportedFs;
    sd.parts[2].number = 2;
    sd.parts[2].state = core::PartitionState::kMounted;
    sd.boundBackend = &first;
    first.readOnly = true;
    const char* entry = "/mnt/mmcblk0p5/apps/demo.inkapp";
    const char* doc = R"({"format":"INKAPP 2.0","id":"org.demo","version":"1.0.0","name":"Save",
        "requires":["data.read","data.write"],"optional":["pkg.read"],"origins":[],"minimum":{"dataBytes":96},
        "vars":{},"start":"p","pages":{"p":["test"]},"on":{}})";
    auto install = [&](SimBackend& disk, const char* path, const char* contents) {
        TEST_ASSERT_TRUE(disk.writeAll(path, reinterpret_cast<const uint8_t*>(contents), std::strlen(contents)));
    };
    install(card, "/apps/demo.inkapp", doc);
    install(first, "/other.inkapp", doc);
    install(card, "/apps/demo.assets/x", "pkg");
    runtime::FilesWorkspace ws;
    uint32_t id = 0, seq = 0;
    auto open = [&](const char* path, uint32_t grants) {
        if (ws.programActive) ws.closeProgram();
        TEST_ASSERT_TRUE(ws.openProgram(fs, path, ++id).ok());
        TEST_ASSERT_TRUE(ws.run.app.prepared());
        TEST_ASSERT_EQUAL_UINT(96, ws.run.host.info().limits.dataBytes);
        ws.run.host.allowData(grants);
    };
    auto ticket = [&]() { return Ticket{id, ++seq}; };
    auto finish = [&](Code expected) {
        Reply r;
        for (int i = 0; i < 200 && !r.ticket.sequence; ++i) {
            ws.run.host.step({17, 0});
            TEST_ASSERT_TRUE(first.readOnly);
            r = ws.run.host.poll();
        }
        TEST_ASSERT_EQUAL_UINT32(id, r.ticket.session);
        TEST_ASSERT_EQUAL_UINT32(seq, r.ticket.sequence);
        TEST_ASSERT_EQUAL_UINT8(static_cast<unsigned>(expected), static_cast<unsigned>(r.code));
        ws.run.host.advance(seq * 1000u);
        return r;
    };
    const Text file{"data:/n", 7};
    const uint8_t one[] = {1, 0, 3}, two[] = {4, 0, 6};
    FsWrite save{file, {one, 3}, true};
    auto write = [&](const uint8_t* bytes, Code code = Code::kOk) {
        TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), {file, {bytes, 3}, true}) == Code::kOk);
        const auto r = finish(code);
        if (code == Code::kOk) TEST_ASSERT_EQUAL_UINT32(3, r.size);
    };
    auto check = [&](const uint8_t* bytes) {
        TEST_ASSERT_TRUE(ws.run.host.fsRead(ticket(), {file, 0, 96}) == Code::kOk);
        const auto r = finish(bytes ? Code::kOk : Code::kNotFound);
        if (bytes) {
            TEST_ASSERT_EQUAL_UINT(3, r.data.size);
            TEST_ASSERT_EQUAL_MEMORY(bytes, r.data.data, 3);
        }
    };
    open(entry, Host::kDataRead);
    TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), save) == Code::kDenied);
    check(nullptr);
    TEST_ASSERT_FALSE(first.stat("/InkSlip").exists);
    open(entry, Host::kDataWrite);
    TEST_ASSERT_TRUE(ws.run.host.fsStat(ticket(), {file}) == Code::kDenied);
    TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), {{"pkg:/x", 6}, {}, true}) == Code::kDenied);
    for (const char* bad : {"data:/", "data:/..", "data:/x/y", "data:/x.", "data:/a:b", "data:/ x"}) {
        TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), {{bad, uint32_t(std::strlen(bad))}, {}, true}) == Code::kInvalid);
    }
    TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), save) == Code::kOk);
    ws.run.host.step({17, 0});
    TEST_ASSERT_TRUE(ws.run.host.cancel({id, seq}) == Code::kOk);
    finish(Code::kCancelled);
    TEST_ASSERT_FALSE(first.stat("/InkSlip").exists);
    uint8_t borrowed[] = {1, 0, 3};
    TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), {file, {borrowed, 3}, true}) == Code::kOk);
    borrowed[0] = 9;
    finish(Code::kOk);
    TEST_ASSERT_TRUE(first.stat("/InkSlip/data").isDir);
    TEST_ASSERT_FALSE(card.stat("/InkSlip").exists || flash.stat("/InkSlip").exists);
    TEST_ASSERT_FALSE(card.stat("/apps/demo.data").exists);
    open(entry, Host::kData);
    check(one);
    ws.run.host.allowPackage();
    TEST_ASSERT_TRUE(ws.run.host.fsRead(ticket(), {{"pkg:/x", 6}, 0, 3}) == Code::kOk);
    TEST_ASSERT_EQUAL_MEMORY("pkg", finish(Code::kOk).data.data, 3);
    TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), {file, {two, 3}, false}) == Code::kOk);
    finish(Code::kExists);
    write(one);
    TEST_ASSERT_EQUAL_UINT(1, first.saveWrites); // Don't churn the FAT for unchanged bytes.
    first.failSaveWrite = true;
    write(two, Code::kUncertain);
    first.failSaveWrite = false;
    check(one);
    write(two);
    check(two);
    TEST_ASSERT_TRUE(ws.run.host.fsRead(ticket(), {file, 1, 96}) == Code::kOk);
    const auto slice = finish(Code::kOk);
    TEST_ASSERT_EQUAL_UINT(2, slice.data.size);
    TEST_ASSERT_EQUAL_MEMORY(two + 1, slice.data.data, 2);
    core::VfsDirEntry dir[2]{};
    TEST_ASSERT_EQUAL_UINT(1, first.listDir("/InkSlip/data", dir, 2));
    const std::string latest = std::string("/InkSlip/data/") + dir[0].name + "/1.sav";
    uint8_t raw[1024];
    const auto n = first.readAt(latest.c_str(), 0, raw, sizeof(raw));
    TEST_ASSERT_TRUE(n > 136 && n < sizeof(raw));
    first.readOnly = false;
    raw[n - 1] ^= 1;
    TEST_ASSERT_TRUE(first.writeAll(latest.c_str(), raw, n));
    first.readOnly = true;
    check(one); // Newest record corrupted: fall back to the previous valid copy.
    write(two);
    TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), {{"data:/e", 7}, {}, false}) == Code::kOk);
    finish(Code::kOk);
    TEST_ASSERT_TRUE(ws.run.host.fsStat(ticket(), {{"data:/e", 7}}) == Code::kOk);
    TEST_ASSERT_EQUAL_UINT(0, finish(Code::kOk).size);
    const uint8_t full[96]{};
    TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), {{"data:/b", 7}, {full, sizeof(full)}, true}) == Code::kOk);
    finish(Code::kQuota);
    check(two);
    open("/mnt/mmcblk0p2/other.inkapp", Host::kData);
    check(nullptr); // Same manifest and bytes, different path and partition.
    write(one);
    TEST_ASSERT_EQUAL_UINT(2, first.listDir("/InkSlip/data", dir, 2));
    install(card, "/apps/demo.inkapp", (std::string(doc) + " ").c_str());
    open(entry, Host::kData);
    check(nullptr); // Same path and manifest, different raw program.
    install(card, "/apps/demo.inkapp", doc);
    open(entry, Host::kData);
    check(two);
    first.readOnly = false;
    raw[0] ^= 1; // Simulate an unrelated installation at the same directory key.
    TEST_ASSERT_TRUE(first.writeAll(latest.c_str(), raw, n));
    first.readOnly = true;
    write(one, Code::kDenied);
    TEST_ASSERT_TRUE(ws.run.host.fsWrite(ticket(), save) == Code::kOk);
    TEST_ASSERT_TRUE(fs.unmount("/mnt/mmcblk0p2"));
    finish(Code::kRemoved);
    sd.parts[2].state = core::PartitionState::kMountFailed;
    open(entry, Host::kData);
    TEST_ASSERT_EQUAL_UINT(2, fs.firstSdPartition());
    write(one, Code::kRemoved);
    TEST_ASSERT_FALSE(card.stat("/InkSlip").exists || flash.stat("/InkSlip").exists);
}

template <uint16_t W, uint16_t H>
void checkSdProgram(services::FileManagerMode mode) {
    using core::Action;
    SimBackend flash, card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    TEST_ASSERT_TRUE(fs.mount("/mnt/mmcblk0p2", &card, true));
    uint8_t bmp[78]{};
    makePreviewBmp(bmp, 0xf0);
    TEST_ASSERT_TRUE(card.writeAll("/a.bmp", bmp, sizeof(bmp)));
    auto install = [&](const char* source) {
        TEST_ASSERT_TRUE(card.writeAll("/b.InkApp", reinterpret_cast<const uint8_t*>(source), std::strlen(source)));
    };
    install("INKAPP 1\npage Broken\nnext goto 2");
    FakeSdStorage sd;
    sd.count = 1;
    sd.parts[0].number = 2;
    sd.parts[0].state = core::PartitionState::kMounted;
    std::strcpy(sd.parts[0].path, "/mnt/mmcblk0p2");
    FakeGet get;
    runtime::AppRuntime rt;
    runtime::RuntimeHooks hooks;
    hooks.inkappGet = &get;
    rt.init(&fs, core::kCapSd | core::kCapWifi, hooks);
    rt.setSdStorage(&sd);
    rt.config().fileManagerMode = static_cast<uint8_t>(mode);
    std::strcpy(rt.config().lastBookPath, "/books/keep.txt");
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<W, H> fb, reference;
    auto canvas = fb.makeCanvas();
    auto full = reference.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 1000;
    rt.start(canvas.bounds(), now);
    auto act = [&](Action action) {
        rt.dispatchEvent(core::Event::makeAction(action, ++now));
        rt.tick(++now);
        rt.render(canvas, font, panel);
    };
    auto checkRedraw = [&]() {
        rt.compositor().invalidateFull(false);
        rt.render(full, font, panel);
        TEST_ASSERT_EQUAL_MEMORY(full.data(), canvas.data(), canvas.bufferBytes());
    };
    auto run = [&](bool prompt = false) {
        act(Action::kConfirm);
        TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
        act(Action::kConfirm);
        if (prompt) TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
        else TEST_ASSERT_NULL(rt.compositor().activeOverlay());
        TEST_ASSERT_NOT_NULL(rt.arena().files());
    };
    act(Action::kConfirm);
    act(Action::kNext);
    if (mode == services::FileManagerMode::kDirectory) act(Action::kNext);
    act(Action::kConfirm);
    act(Action::kNext);  // Select b.InkApp, not the image.
    run();
    TEST_ASSERT_FALSE(rt.arena().files()->programActive);
    TEST_ASSERT_FALSE(rt.arena().files()->previewActive());
    checkRedraw();
    rt.tick(now += 2100);
    rt.render(canvas, font, panel);
    checkRedraw();
    install("INKAPP 1\npage Test {n}\nnext add 1\nok exit");
    run();
    TEST_ASSERT_TRUE(rt.arena().files()->programActive);
    TEST_ASSERT_FALSE(rt.arena().files()->previewStream.isOpen());
    TEST_ASSERT_EQUAL_STRING("b.InkApp", rt.topScreen()->barTitle());
    const auto reads = card.readCalls;
    checkRedraw();
    act(Action::kNext);
    runtime::SdProgram::Line line;
    rt.arena().files()->program.formatLine(0, line);
    TEST_ASSERT_EQUAL_STRING("Test 1", line);
    checkRedraw();
    TEST_ASSERT_EQUAL_UINT(reads, card.readCalls);
    act(Action::kBack);
    TEST_ASSERT_FALSE(rt.arena().files()->programActive);
    checkRedraw();

    // Separate grants: deny the required resource or allow it without granting the optional timer.
    const uint8_t message[] = "Asset";
    TEST_ASSERT_TRUE(card.writeAll("/b.assets/msg", message, 5));
    install(R"({"format":"INKAPP 2.0","id":"org.test","version":"1.0.0","name":"Package",
        "requires":["pkg.read"],"optional":["timer"],"origins":[],"minimum":{},"vars":{"x":"load"},
        "start":"p","pages":{"p":["{x}"]},"on":{
        "start":[{"op":"fs.read","as":"r","args":{"path":"pkg:/msg","offset":0,"length":5}}],
        "done:r":[{"op":"utf8","var":"x","value":"$reply.data"}],
        "fail:r":[{"op":"set","var":"x","value":"$reply.code"}]}})");
    run(true);
    checkRedraw();
    act(Action::kConfirm);
    TEST_ASSERT_FALSE(rt.arena().files()->programActive);
    checkRedraw();
    run(true);
    auto& session = rt.arena().files()->run;
    const auto beforeGrant = card.readCalls;
    act(Action::kNext);
    act(Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    TEST_ASSERT_TRUE(session.app.prepared() && !session.app.pending());
    TEST_ASSERT_EQUAL_UINT(beforeGrant, card.readCalls);
    checkRedraw();
    act(Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(runtime::inkapp::ForegroundHost::kPackage, session.host.info().grants);
    TEST_ASSERT_TRUE(rt.topScreen()->sleepPolicy() == core::SleepPolicy::kFiles);
    for (int i = 0; i < 2 && session.app.pending(); ++i) rt.tick(++now);
    rt.render(canvas, font, panel);
    session.app.formatLine(0, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("Asset", line);
    checkRedraw();
    TEST_ASSERT_EQUAL_UINT(beforeGrant + 1, card.readCalls);
    act(Action::kBack);
    TEST_ASSERT_FALSE(rt.arena().files()->programActive);
    checkRedraw();

    // Grant a read but refuse the optional write. Repainting or cancelling the
    // write sheet must not create the private root or run the program early.
    install(R"({"format":"INKAPP 2.0","id":"org.test","version":"1.0.0","name":"Storage",
        "requires":["data.read"],"optional":["data.write"],"origins":[],"minimum":{},"vars":{"x":"start"},
        "start":"p","pages":{"p":["{x}"]},"on":{
        "start":[{"op":"fs.write","as":"w","args":{"path":"data:/n","data":"abc","replace":true}}],
        "done:w":[],"fail:w":[{"op":"set","var":"x","value":"$reply.code"}]}})");
    run(true);
    checkRedraw();
    act(Action::kNext);
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(rt.arena().files()->run.app.prepared());
    checkRedraw();
    act(Action::kBack);
    TEST_ASSERT_FALSE(rt.arena().files()->programActive);
    checkRedraw();
    run(true);
    act(Action::kNext);
    act(Action::kConfirm);
    act(Action::kConfirm);
    auto& storage = rt.arena().files()->run;
    TEST_ASSERT_EQUAL_UINT32(runtime::inkapp::ForegroundHost::kDataRead, storage.host.info().grants);
    storage.app.formatLine(0, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("denied", line);
    TEST_ASSERT_FALSE(card.stat("/InkSlip").exists);
    checkRedraw();
    act(Action::kBack);
    checkRedraw();

    // A default denial of optional assets is independent of a required timer.
    install(R"({"format":"INKAPP 2.0","id":"org.test","version":"1.0.0","name":"Fallback",
        "requires":["timer"],"optional":["pkg.read"],"origins":[],"minimum":{},"vars":{"x":"load"},
        "start":"p","pages":{"p":["{x}"]},"on":{
        "start":[{"op":"fs.read","as":"r","args":{"path":"pkg:/msg","offset":0,"length":5}}],
        "done:r":[],"fail:r":[{"op":"set","var":"x","value":"$reply.code"}]}})");
    run(true);
    const auto beforeDenial = card.readCalls;
    act(Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    act(Action::kPrev);
    act(Action::kConfirm);
    auto* fallback = rt.arena().files();
    TEST_ASSERT_TRUE(fallback->programActive);
    TEST_ASSERT_EQUAL_UINT32(runtime::inkapp::ForegroundHost::kTimer, fallback->run.host.info().grants);
    fallback->run.app.formatLine(0, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("denied", line);
    TEST_ASSERT_EQUAL_UINT(beforeDenial, card.readCalls);
    act(Action::kBack);
    run(true);
    act(Action::kNext);
    act(Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    TEST_ASSERT_TRUE(fs.unmount("/mnt/mmcblk0p2"));
    TEST_ASSERT_TRUE(fs.mount("/mnt/mmcblk0p2", &card, true)); // Same prefix and backend, new mount.
    act(Action::kNext);
    act(Action::kConfirm);
    TEST_ASSERT_FALSE(fallback->programActive);
    TEST_ASSERT_EQUAL_STRING("/", fallback->currentDir);
    checkRedraw();
    act(Action::kBack);
    act(Action::kConfirm);
    act(Action::kNext);
    if (mode == services::FileManagerMode::kDirectory) act(Action::kNext);
    act(Action::kConfirm);
    act(Action::kNext);

    // Exercise the other union member from the same directory, including a
    // deferred rejection held behind a modal overlay and a fresh re-launch.
    install(R"({"format":"INKAPP 2.0","id":"org.test","version":"1.0.0","name":"Cards",
        "requires":[],"optional":["timer"],"origins":[],"minimum":{},"vars":{"x":"ready"},
        "start":"p","pages":{"p":["{x}"]},"on":{
        "next":[{"op":"timer.after","as":"t","args":{"delayMs":1000}}],
        "done:t":[{"op":"set","var":"x","value":"done"}],"fail:t":[{"op":"set","var":"x","value":"$reply.code"}],"ok":[{"op":"exit"}]}})");
    run(true);
    auto* ws = rt.arena().files();
    TEST_ASSERT_TRUE(ws->programActive && ws->programV2);
    TEST_ASSERT_FALSE(ws->previewStream.isOpen());
    TEST_ASSERT_TRUE(ws->run.app.prepared() && !ws->run.app.active());
    checkRedraw();
    const auto firstId = ws->run.host.info().id;
    rt.dispatchEvent(core::Event::makeDialogResult(static_cast<uint16_t>(0x8000u | firstId), true, 1));
    TEST_ASSERT_TRUE(ws->run.app.prepared());
    TEST_ASSERT_EQUAL_UINT32(0, ws->run.host.info().grants);
    act(Action::kConfirm); // Default: run without the optional timer.
    TEST_ASSERT_EQUAL_UINT32(0, ws->run.host.info().grants);
    ws->run.app.formatLine(0, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("ready", line);
    checkRedraw();
    rt.dispatchEvent(core::Event::makeAction(Action::kNext, ++now));
    uikit::ConfirmDialog modal(1, "Program", "Test");
    rt.compositor().setOverlay(&modal);
    rt.tick(++now);
    rt.render(canvas, font, panel);
    TEST_ASSERT_TRUE(ws->run.app.pending());
    checkRedraw();
    act(Action::kBack);
    TEST_ASSERT_NULL(rt.compositor().activeOverlay());
    TEST_ASSERT_TRUE(ws->programActive);
    TEST_ASSERT_FALSE(ws->run.app.pending());
    ws->run.app.formatLine(0, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("denied", line);
    checkRedraw();
    act(Action::kConfirm);
    TEST_ASSERT_FALSE(ws->programActive);
    checkRedraw();
    run(true);
    TEST_ASSERT_TRUE(ws->programActive && ws->programV2);
    act(Action::kBack); // Cancel even the fallback.
    TEST_ASSERT_FALSE(ws->programActive);
    checkRedraw();
    run(true);
    TEST_ASSERT_NOT_EQUAL(firstId, ws->run.host.info().id);
    act(Action::kPrev); // Allow timing without changing the sleep policy.
    checkRedraw();
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(rt.topScreen()->sleepPolicy() == core::SleepPolicy::kFiles);
    ws->run.app.formatLine(0, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("ready", line);
    act(Action::kNext);
    const auto probes = sd.refreshCalls;
    rt.tick(now += 998);
    TEST_ASSERT_EQUAL_UINT(probes, sd.refreshCalls);
    TEST_ASSERT_TRUE(ws->run.app.pending());
    rt.compositor().setOverlay(&modal);
    rt.tick(++now); // Deadline reached; don't dispatch behind a modal.
    TEST_ASSERT_TRUE(ws->run.app.pending());
    act(Action::kBack);
    TEST_ASSERT_FALSE(ws->run.app.pending());
    ws->run.app.formatLine(0, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("done", line);
    checkRedraw();
    act(Action::kBack);

    install(R"({"format":"INKAPP 2.0","id":"org.test","version":"1.0.0","name":"Countdown",
        "requires":["timer"],"optional":[],"origins":[],"minimum":{},"vars":{},
        "start":"p","pages":{"p":["running"]},"on":{
        "start":[{"op":"timer.after","as":"t","args":{"delayMs":1500000}}],
        "done:t":[],"fail:t":[]}})");
    run(true);
    act(Action::kConfirm);
    TEST_ASSERT_FALSE(ws->programActive);
    run(true);
    act(Action::kNext);
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(ws->run.app.pending());
    TEST_ASSERT_TRUE(rt.topScreen()->sleepPolicy() == core::SleepPolicy::kDesk);
    rt.tick(now += 310000);
    TEST_ASSERT_FALSE(rt.sleepRequested());
    TEST_ASSERT_TRUE(ws->run.app.pending());
    rt.commands().pushSimple(core::CommandType::kEnterTransfer);
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.arena().transfer());
    rt.commands().pushSimple(core::CommandType::kExitTransfer);
    rt.processCommands();
    ws = rt.arena().files();
    TEST_ASSERT_TRUE(ws && !ws->programActive);
    run(true);
    act(Action::kNext);
    act(Action::kConfirm);
    rt.tick(now += 1200000); // The old timer would have expired by now.
    TEST_ASSERT_TRUE(ws->programActive && ws->run.app.pending());
    rt.tick(now += 300000);
    TEST_ASSERT_TRUE(ws->programActive && !ws->run.app.pending());
    TEST_ASSERT_FALSE(rt.sleepRequested());
    const auto sleepMinutes = rt.config().autoSleepMinutes;
    rt.config().autoSleepMinutes = 0; // Check the policy boundary without leaving Files.
    rt.tick(now += 299998);
    TEST_ASSERT_TRUE(rt.topScreen()->sleepPolicy() == core::SleepPolicy::kDesk);
    rt.tick(++now);
    TEST_ASSERT_TRUE(rt.topScreen()->sleepPolicy() == core::SleepPolicy::kFiles);
    act(Action::kBack);
    run(true);
    act(Action::kNext);
    act(Action::kConfirm);
    sd.parts[0].state = core::PartitionState::kMountFailed;
    rt.tick(now += 1500000);
    TEST_ASSERT_FALSE(ws->programActive);
    TEST_ASSERT_EQUAL_STRING("/", ws->currentDir);
    sd.parts[0].state = core::PartitionState::kMounted;
    rt.config().autoSleepMinutes = sleepMinutes;
    act(Action::kBack);
    act(Action::kConfirm);
    act(Action::kNext);
    if (mode == services::FileManagerMode::kDirectory) act(Action::kNext);
    act(Action::kConfirm);
    act(Action::kNext);
    install("INKAPP 1\npage Test {n}\nnext add 1\nok exit");
    act(Action::kPrev);
    run();
    TEST_ASSERT_TRUE(rt.arena().files()->previewActive());
    act(Action::kBack);
    act(Action::kNext);
    run();
    TEST_ASSERT_TRUE(rt.arena().files()->programActive);
    rt.arena().files()->program.formatLine(0, line);
    TEST_ASSERT_EQUAL_STRING("Test 0", line);
    rt.commands().pushSimple(core::CommandType::kEnterTransfer);
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.arena().transfer());
    rt.commands().pushSimple(core::CommandType::kExitTransfer);
    rt.processCommands();
    TEST_ASSERT_FALSE(rt.arena().files()->programActive);
    run();
    TEST_ASSERT_TRUE(rt.arena().files()->programActive);
    act(Action::kBack);

    // Run the distributed example with real Files prompts, host and simulated SD.
    std::ifstream input("../examples/inkapp-v2/brief.inkapp", std::ios::binary);
    const std::string brief{std::istreambuf_iterator<char>(input), {}};
    install(brief.c_str());
    auto launchBrief = [&](bool network) {
        run(true);
        for (int i = 0; i < 2; ++i) {
            act(Action::kNext);
            act(Action::kConfirm);
            TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
        }
        TEST_ASSERT_TRUE(rt.arena().files()->run.app.prepared());
        checkRedraw();
        if (network) act(Action::kNext);
        act(Action::kConfirm);
    };
    auto settle = [&](const char* expected) {
        auto& app = rt.arena().files()->run.app;
        for (int i = 0; i < 100 && app.pending(); ++i) rt.tick(++now);
        TEST_ASSERT_TRUE(app.active() && !app.pending());
        app.formatLine(0, line, sizeof(line));
        TEST_ASSERT_EQUAL_STRING(expected, line);
        rt.render(canvas, font, panel);
        checkRedraw();
    };
    launchBrief(true);
    settle("No cache");
    TEST_ASSERT_EQUAL_UINT(0, get.calls);
    act(Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("https://example.org/brief.txt", get.url.c_str());
    TEST_ASSERT_NOT_NULL(get.dst);
    get.status = 404;
    get.ready = true;
    settle("No cache");
    TEST_ASSERT_EQUAL_UINT(0, card.saveWrites);
    get.status = 200;
    act(Action::kConfirm);
    settle("NEWS");
    TEST_ASSERT_EQUAL_UINT(1, card.saveWrites);
    get.ready = false;
    act(Action::kConfirm);
    TEST_ASSERT_NOT_NULL(get.dst);
    act(Action::kBack);
    TEST_ASSERT_NULL(get.dst);
    TEST_ASSERT_EQUAL_UINT(3, get.stops);
    launchBrief(false);
    settle("NEWS");
    act(Action::kConfirm);
    settle("NEWS");
    rt.arena().files()->run.app.formatLine(1, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("Status: Offline", line);
    TEST_ASSERT_EQUAL_UINT(3, get.calls);
    act(Action::kBack);

    // Same UI, real two-slot cache and JSON parsing, no real service.
    std::ifstream weather("../examples/inkapp-v2/online-weather.inkapp", std::ios::binary);
    const std::string online{std::istreambuf_iterator<char>(weather), {}};
    TEST_ASSERT_FALSE(online.empty());
    install(online.c_str());
    launchBrief(true);
    settle("-");
    get.ready = true;
    get.body = R"({"city":"Old","days":[{"temp":18,"cond":"Sun"}]})";
    act(Action::kConfirm);
    settle("Old");
    TEST_ASSERT_EQUAL_STRING("https://example.org/weather", get.url.c_str());
    TEST_ASSERT_EQUAL_UINT(2, card.saveWrites);
    get.body = R"({"city":"New","days":[{"temp":-3,"cond":"Snow"}]})";
    for (const auto failure : {FakeGet::Code::kTls, FakeGet::Code::kOffline, FakeGet::Code::kTimeout}) {
        get.result = failure;
        act(Action::kConfirm);
        settle("Old");
        TEST_ASSERT_EQUAL_UINT(2, card.saveWrites);
    }
    get.result = FakeGet::Code::kOk;
    get.status = 503;
    act(Action::kConfirm);
    settle("Old");
    act(Action::kBack);
    const auto beforeDeny = get.calls;
    launchBrief(false);
    settle("Old");
    act(Action::kConfirm);
    settle("Old");
    TEST_ASSERT_EQUAL_UINT(beforeDeny, get.calls);
    act(Action::kBack);
    launchBrief(true);
    settle("Old");
    get.status = 200;
    act(Action::kConfirm);
    settle("New");
    TEST_ASSERT_EQUAL_UINT(3, card.saveWrites);
    act(Action::kBack);
    launchBrief(false);
    settle("New");
    act(Action::kBack);

    // Restore the v1 removal case after the network example creates /InkSlip.
    install("INKAPP 1\npage Test {n}\nnext add 1\nok exit");
    run();
    TEST_ASSERT_TRUE(rt.arena().files()->programActive);
    TEST_ASSERT_TRUE(fs.isReadOnly("/mnt/mmcblk0p2"));
    TEST_ASSERT_TRUE(fs.unmount("/mnt/mmcblk0p2"));
    sd.parts[0].state = core::PartitionState::kMountFailed;
    act(Action::kNext);
    TEST_ASSERT_FALSE(rt.arena().files()->programActive);
    TEST_ASSERT_EQUAL_STRING("/", rt.arena().files()->currentDir);
    TEST_ASSERT_EQUAL_STRING("/books/keep.txt", rt.config().lastBookPath);
    TEST_ASSERT_EQUAL_UINT(0, flash.bookWrites);
    TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
    act(Action::kHome);
    TEST_ASSERT_NULL(rt.arena().files());
}

void test_files_sd_program_launch_recovery_and_redraw() {
    checkSdProgram<296, 128>(services::FileManagerMode::kSimple);
    checkSdProgram<400, 300>(services::FileManagerMode::kDirectory);
}

void test_files_bmp_navigation_cancellation_and_redraw() {
    checkBmpNavigation<296, 128>();
    checkBmpNavigation<400, 300>();
}

void test_files_recent_image_persists_only_successful_previews() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    TEST_ASSERT_TRUE(fs.mkdir("/books"));
    uint8_t bmp[78]{};
    makePreviewBmp(bmp, 0xf0);
    TEST_ASSERT_TRUE(fs.writeAll("/books/a.bmp", bmp, sizeof(bmp)));
    TEST_ASSERT_TRUE(fs.writeAll("/books/b.bmp", bmp, sizeof(bmp)));
    TEST_ASSERT_TRUE(fs.writeAll("/books/c.bmp", bmp, 2u));
    using core::Action;
    {
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapNone);
        apps::registerAllApps(rt);
        rt.start({0, 0, 296, 128}, 1000u);
        auto act = [&](Action action) { rt.dispatchEvent(core::Event::makeAction(action)); };
        const auto& path = vfs::kRecentImageStatePath;
        for (int i = 0; i < 5; ++i) act(Action::kConfirm);
        for (uint32_t now = 1001u; now <= 1004u; ++now) rt.tick(now);
        TEST_ASSERT_TRUE(rt.arena().files()->preview.ready());
        TEST_ASSERT_FALSE(fs.exists(path));
        rt.tick(3004u);
        TEST_ASSERT_TRUE(fs.exists(path));
        act(Action::kNext);
        act(Action::kPrev);
        act(Action::kNext);
        for (uint32_t now = 3005u; now <= 3008u; ++now) rt.tick(now);
        TEST_ASSERT_EQUAL_STRING("b.bmp", rt.topScreen()->barTitle());
        TEST_ASSERT_TRUE(rt.arena().files()->preview.ready());
        TEST_ASSERT_TRUE(fs.setReadOnly("/", true));
        rt.tick(5008u);
        TEST_ASSERT_FALSE(rt.prepareForSleep(core::SleepReason::kIdleTimeout));
        TEST_ASSERT_TRUE(rt.arena().files()->preview.ready());
        TEST_ASSERT_TRUE(fs.setReadOnly("/", false));
        // The corrupt third image must never replace the successful second one.
        act(Action::kNext);
        TEST_ASSERT_FALSE(rt.arena().files()->previewActive());
        act(Action::kHome);
    }
    auto reopen = [&](bool simple, const char* name) {
        runtime::AppRuntime rt;
        rt.init(&fs, core::kCapNone);
        rt.config().fileManagerMode = static_cast<uint8_t>(
            simple ? services::FileManagerMode::kSimple : services::FileManagerMode::kDirectory);
        apps::registerAllApps(rt);
        rt.start({0, 0, 400, 300}, 1000u);
        auto act = [&](Action action) { rt.dispatchEvent(core::Event::makeAction(action)); };
        act(Action::kConfirm);
        act(Action::kPrev);
        act(Action::kPrev);
        act(Action::kConfirm);
        if (name) {
            TEST_ASSERT_EQUAL_STRING(name, rt.topScreen()->barTitle());
            for (uint32_t now = 1001u; now <= 1004u; ++now) rt.tick(now);
            TEST_ASSERT_TRUE(rt.arena().files()->preview.ready());
        } else {
            TEST_ASSERT_EQUAL_STRING("/", rt.arena().files()->currentDir);
            TEST_ASSERT_FALSE(rt.arena().files()->previewActive());
        }
        act(Action::kHome);
    };
    reopen(true, "b.bmp");
    reopen(false, "b.bmp");
    TEST_ASSERT_TRUE(fs.rename("/books/b.bmp", "/books/renamed.bmp"));
    reopen(false, nullptr);
    makePreviewBmp(bmp, 0x0f);
    TEST_ASSERT_TRUE(fs.writeAll("/books/b.bmp", bmp, sizeof(bmp)));
    reopen(true, "b.bmp");
    TEST_ASSERT_TRUE(fs.writeAll(vfs::kRecentImageStatePath, bmp, sizeof(bmp)));
    reopen(false, "a.bmp");  // The corrupt primary falls back to the last valid backup.
    struct LegacyImage { uint32_t version; char path[160]; uint32_t checksum; };
    LegacyImage legacy{1u, "/books/b.bmp", 0u};
    const auto* bytes = reinterpret_cast<const uint8_t*>(&legacy);
    legacy.checksum = core::checksum32(bytes, offsetof(LegacyImage, checksum));
    TEST_ASSERT_TRUE(fs.writeAll(vfs::kRecentImageStatePath, bytes, sizeof(legacy)));
    reopen(true, "b.bmp");
}

template <uint16_t W, uint16_t H>
void checkJpegNavigation() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash));
    TEST_ASSERT_TRUE(vfs.mkdir("/books"));
    TEST_ASSERT_TRUE(vfs.writeAll("/books/a.jpg", kJpegSample, kJpegSampleSize));
    uint8_t bmp[78]{};
    makePreviewBmp(bmp, 0xf0);
    TEST_ASSERT_TRUE(vfs.writeAll("/books/b.bmp", bmp, sizeof(bmp)));
    TEST_ASSERT_TRUE(vfs.writeAll("/books/c.JpEg", kJpegSample, kJpegSampleSize - 1));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<W, H> fb, reference;
    auto canvas = fb.makeCanvas();
    auto full = reference.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 1000u;
    rt.start(canvas.bounds(), now);
    using core::Action;
    auto act = [&](Action action) {
        rt.dispatchEvent(core::Event::makeAction(action, ++now));
        rt.tick(++now);
        rt.render(canvas, font, panel);
    };
    auto checkRedraw = [&]() {
        rt.compositor().invalidateFull(false);
        rt.render(full, font, panel);
        TEST_ASSERT_EQUAL_MEMORY(full.data(), canvas.data(), canvas.bufferBytes());
    };
    auto finish = [&]() {
        const uint32_t before = panel.flushes;
        for (unsigned i = 0u; i < 128u && rt.tasks().hasPendingWork(); ++i) {
            rt.tick(++now);
            rt.render(canvas, font, panel);
        }
        TEST_ASSERT_EQUAL_UINT(0u, rt.tasks().activeCount());
        TEST_ASSERT_FALSE(rt.arena().files()->previewStream.isOpen());
        TEST_ASSERT_EQUAL_UINT32(before + 1, panel.flushes);
        checkRedraw();
    };
    for (int i = 0; i < 4; ++i) act(Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    act(Action::kConfirm);
    auto& ws = *rt.arena().files();
    TEST_ASSERT_TRUE(ws.previewStream.isOpen());
    TEST_ASSERT_TRUE(rt.tasks().hasPendingWork());
    TEST_ASSERT_EQUAL_STRING("a.jpg", rt.topScreen()->barTitle());
    checkRedraw();
    finish();
    TEST_ASSERT_TRUE(ws.preview.ready());
    const core::Rect content = rt.compositor().contentRect();
    TEST_ASSERT_TRUE(canvas.getPixel(W / 2 - 100, content.y + content.h / 2 - 50));
    TEST_ASSERT_FALSE(canvas.getPixel(W / 2 + 99, content.y + content.h / 2 + 49));

    uikit::ConfirmDialog overlay(1, "Preview", "Test");
    rt.compositor().setOverlay(&overlay);
    rt.render(canvas, font, panel);
    checkRedraw();
    rt.compositor().setOverlay(nullptr);
    rt.render(canvas, font, panel);
    checkRedraw();
    rt.compositor().showToast("Test", now, 5);
    rt.render(canvas, font, panel);
    checkRedraw();
    now += 6;
    rt.tick(now);
    rt.render(canvas, font, panel);
    checkRedraw();
    TEST_ASSERT_FALSE(ws.previewStream.isOpen());
    TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());

    act(Action::kNext);
    TEST_ASSERT_EQUAL_STRING("b.bmp", rt.topScreen()->barTitle());
    finish();
    TEST_ASSERT_TRUE(ws.preview.ready());
    act(Action::kNext);
    TEST_ASSERT_EQUAL_STRING("c.JpEg", rt.topScreen()->barTitle());
    finish();  // Missing EOI after the final MCU must restore the whole list.
    TEST_ASSERT_FALSE(ws.previewActive());
    act(Action::kPrev);
    act(Action::kConfirm);
    act(Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("b.bmp", rt.topScreen()->barTitle());
    act(Action::kPrev);
    TEST_ASSERT_EQUAL_STRING("a.jpg", rt.topScreen()->barTitle());
    TEST_ASSERT_TRUE(rt.tasks().hasPendingWork());
    act(Action::kNext);
    act(Action::kPrev);
    TEST_ASSERT_EQUAL_UINT(1u, rt.tasks().activeCount());
    act(Action::kBack);
    TEST_ASSERT_FALSE(ws.previewActive());
    TEST_ASSERT_EQUAL_UINT(0u, rt.tasks().activeCount());
    checkRedraw();
    act(Action::kConfirm);
    act(Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("a.jpg", rt.topScreen()->barTitle());
    rt.commands().push(core::Command::simple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.arena().transfer());
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer));
    rt.processCommands();
    TEST_ASSERT_NOT_NULL(rt.arena().files());
    TEST_ASSERT_FALSE(rt.arena().files()->previewActive());
    act(Action::kConfirm);
    act(Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("a.jpg", rt.topScreen()->barTitle());
    act(Action::kHome);
    TEST_ASSERT_EQUAL_UINT(0u, rt.tasks().activeCount());
    TEST_ASSERT_NULL(rt.arena().files());
}

void test_files_jpeg_preview_navigation_and_cancel() {
    checkJpegNavigation<296, 128>();
    checkJpegNavigation<400, 300>();
}

void test_files_jpeg_removed_sd_and_retry() {
    SimBackend flash, card;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &card, true));
    TEST_ASSERT_TRUE(card.writeAll("/card.jpeg", kJpegSample, kJpegSampleSize));
    FakeSdStorage sd;
    sd.count = 1;
    sd.parts[0].number = 1;
    sd.parts[0].state = core::PartitionState::kMounted;
    std::snprintf(sd.parts[0].path, sizeof(sd.parts[0].path), "/mnt/mmcblk0p1");
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapSd);
    rt.setSdStorage(&sd);
    apps::registerAllApps(rt);
    rt.start({0, 0, 296, 128}, 1000u);
    using core::Action;
    auto act = [&](Action action) { rt.dispatchEvent(core::Event::makeAction(action)); };
    auto openCard = [&]() {
        act(Action::kNext);
        for (int i = 0; i < 3; ++i) act(Action::kConfirm);
        TEST_ASSERT_EQUAL_STRING("card.jpeg", rt.topScreen()->barTitle());
        TEST_ASSERT_EQUAL_UINT(1u, rt.tasks().activeCount());
    };
    act(Action::kConfirm);
    openCard();
    uint32_t now = 1000;
    rt.tick(++now);
    auto& ws = *rt.arena().files();
    TEST_ASSERT_TRUE(ws.previewStream.isOpen());
    TEST_ASSERT_TRUE(vfs.unmount("/mnt/mmcblk0p1"));
    sd.parts[0].state = core::PartitionState::kMountFailed;
    // The current entropy buffer can cover several MCUs before the next read.
    for (int i = 0; i < 91 && rt.tasks().hasPendingWork(); ++i) rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    TEST_ASSERT_FALSE(ws.previewActive());
    TEST_ASSERT_EQUAL_STRING("文件", rt.topScreen()->barTitle());
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &card, true));
    sd.parts[0].state = core::PartitionState::kMounted;
    openCard();
    for (int i = 0; i < 91 && rt.tasks().hasPendingWork(); ++i) rt.tick(++now);
    TEST_ASSERT_TRUE(ws.preview.ready());
    TEST_ASSERT_FALSE(ws.previewStream.isOpen());
    TEST_ASSERT_TRUE(vfs.isReadOnly("/mnt/mmcblk0p1"));
    act(Action::kConfirm);
    TEST_ASSERT_FALSE(ws.previewActive());
    act(Action::kHome);
    // Keep an internal file at the identical VFS path. A missing SD partition
    // must neither open this file nor remove the history needed after reinsertion.
    TEST_ASSERT_TRUE(flash.writeAll("/mnt/mmcblk0p1/card.jpeg", kJpegSample, kJpegSampleSize));
    TEST_ASSERT_TRUE(vfs.unmount("/mnt/mmcblk0p1"));
    sd.parts[0].state = core::PartitionState::kMountFailed;
    act(Action::kConfirm);
    act(Action::kPrev);
    act(Action::kPrev);
    act(Action::kConfirm);
    TEST_ASSERT_FALSE(rt.arena().files()->previewActive());
    TEST_ASSERT_EQUAL_STRING("/", rt.arena().files()->currentDir);
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &card, true));
    sd.parts[0].state = core::PartitionState::kMounted;
    act(Action::kConfirm);
    TEST_ASSERT_TRUE(rt.arena().files()->previewStream.isOpen());
    TEST_ASSERT_EQUAL_STRING("card.jpeg", rt.topScreen()->barTitle());
}

void test_files_bmp_bad_file_removed_sd_and_retry() {
    SimBackend flash, card;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &card, true));
    uint8_t bmp[78]{};
    makePreviewBmp(bmp, 0xaa);
    TEST_ASSERT_TRUE(card.writeAll("/a.bmp", bmp, 2));
    FakeSdStorage sd;
    sd.count = 1;
    sd.parts[0].number = 1;
    sd.parts[0].state = core::PartitionState::kMounted;
    std::snprintf(sd.parts[0].path, sizeof(sd.parts[0].path), "/mnt/mmcblk0p1");
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapSd);
    rt.setSdStorage(&sd);
    apps::registerAllApps(rt);
    rt.start({0, 0, 296, 128}, 1000u);
    auto confirm = [&]() { rt.dispatchEvent(core::Event::makeAction(core::Action::kConfirm)); };
    auto openCard = [&]() {
        rt.dispatchEvent(core::Event::makeAction(core::Action::kNext));
        confirm(); confirm(); confirm();
    };
    confirm();
    openCard();
    auto* ws = rt.arena().files();
    TEST_ASSERT_NOT_NULL(ws);
    TEST_ASSERT_FALSE(ws->previewActive());
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    TEST_ASSERT_TRUE(card.writeAll("/a.bmp", bmp, sizeof(bmp)));
    gfx::BmpPreview occupied[core::TaskRunner::kMaxSlots];
    for (auto& task : occupied) TEST_ASSERT_TRUE(rt.tasks().schedule(&task));
    confirm(); confirm();
    TEST_ASSERT_FALSE(ws->previewActive());
    TEST_ASSERT_EQUAL_UINT(core::TaskRunner::kMaxSlots, rt.tasks().activeCount());
    rt.tasks().cancelAll();
    confirm(); confirm();
    rt.tick(1010);
    TEST_ASSERT_TRUE(rt.tasks().hasPendingWork());
    TEST_ASSERT_TRUE(vfs.unmount("/mnt/mmcblk0p1"));
    sd.parts[0].state = core::PartitionState::kMountFailed;
    rt.tick(1020);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    TEST_ASSERT_FALSE(ws->previewActive());
    TEST_ASSERT_EQUAL_STRING("文件", rt.topScreen()->barTitle());
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &card, true));
    sd.parts[0].state = core::PartitionState::kMounted;
    openCard();
    for (int i = 0; i < 4; ++i) rt.tick(1030 + i);
    TEST_ASSERT_TRUE(ws->preview.ready());
    rt.dispatchEvent(core::Event::makeAction(core::Action::kPrev));
    TEST_ASSERT_TRUE(ws->preview.ready());  // one file, no redundant reload
    confirm();
    TEST_ASSERT_FALSE(ws->previewActive());
    TEST_ASSERT_TRUE(vfs.isReadOnly("/mnt/mmcblk0p1"));
    rt.dispatchEvent(core::Event::makeAction(core::Action::kHome));
}

void test_files_screen_assigns_reading_and_ui_fonts_independently() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mkdir("/fonts"));
    uint8_t rfnt[256]{};
    const size_t rfntLen = buildTestRfnt(rfnt, sizeof(rfnt));
    TEST_ASSERT_GREATER_THAN_UINT(0u, rfntLen);
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/a_ui.rfnt", rfnt, rfntLen));
    TEST_ASSERT_TRUE(vfs.writeAll("/fonts/b_read.rfnt", rfnt, rfntLen));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    rt.start(canvas.bounds(), 1000u);
    rt.commands().push(core::Command::pushApp(core::AppId::kFiles));
    rt.processCommands();
    rt.render(canvas, font, panel);

    uint32_t t = 1100u;
    auto act = [&](core::Action a) {
        t += 50u;
        rt.dispatchEvent(core::Event::makeAction(a, t));
        rt.render(canvas, font, panel);
    };
    act(core::Action::kConfirm);  // Simple root: enter Internal Storage
    act(core::Action::kNext);     // Books -> Fonts
    act(core::Action::kConfirm);  // enter /fonts, sorted a_ui.rfnt first
    act(core::Action::kConfirm);  // open a_ui.rfnt action sheet
    act(core::Action::kNext);     // item 0 Reading -> item 1 UI
    act(core::Action::kConfirm);  // assign UI font
    TEST_ASSERT_EQUAL_STRING("/fonts/a_ui.rfnt", rt.config().uiFontPath);
    TEST_ASSERT_EQUAL_STRING("", rt.config().readingFontPath);
    TEST_ASSERT_NOT_NULL(rt.uiFontSource());

    act(core::Action::kNext);     // select b_read.rfnt
    act(core::Action::kConfirm);  // open action sheet, focus item 0 Reading
    act(core::Action::kConfirm);  // assign Reading font
    TEST_ASSERT_EQUAL_STRING("/fonts/b_read.rfnt", rt.config().readingFontPath);
    TEST_ASSERT_EQUAL_STRING("/fonts/a_ui.rfnt", rt.config().uiFontPath);

    services::Config loaded{};
    TEST_ASSERT_TRUE(services::ConfigStore::load(vfs, loaded));
    TEST_ASSERT_EQUAL_STRING("/fonts/b_read.rfnt", loaded.readingFontPath);
    TEST_ASSERT_EQUAL_STRING("/fonts/a_ui.rfnt", loaded.uiFontPath);
}

void test_files_simple_mode_and_multi_partition_navigation() {
    SimBackend flash;
    flash.overrideTotalBytes = 2u * 1024u * 1024u;
    flash.overrideUsedBytes = 1u * 1024u * 1024u;
    SimBackend sd1Backend;
    SimBackend sd2Backend;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &sd1Backend, false));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p2", &sd2Backend, false));
    TEST_ASSERT_TRUE(vfs.mkdir("/books"));
    TEST_ASSERT_TRUE(vfs.mkdir("/fonts"));
    const uint8_t body[] = "sample";
    TEST_ASSERT_TRUE(vfs.writeAll("/books/internal.txt", body, sizeof(body) - 1u));
    TEST_ASSERT_TRUE(vfs.mkdir("/mnt/mmcblk0p1/books"));
    TEST_ASSERT_TRUE(vfs.writeAll("/mnt/mmcblk0p1/books/sd1.txt", body, sizeof(body) - 1u));
    TEST_ASSERT_TRUE(vfs.mkdir("/mnt/mmcblk0p2/books"));
    TEST_ASSERT_TRUE(vfs.writeAll("/mnt/mmcblk0p2/books/sd2.txt", body, sizeof(body) - 1u));

    FakeSdStorage sd;
    sd.count = 3u;
    sd.parts[0] = {};
    sd.parts[0].number = 1u;
    sd.parts[0].startLba = 1000u;
    sd.parts[0].state = core::PartitionState::kMounted;
    sd.parts[0].totalBytes = 4u * 1024u * 1024u;
    sd.parts[0].freeBytes = 1u * 1024u * 1024u;
    std::snprintf(sd.parts[0].path, sizeof(sd.parts[0].path), "/mnt/mmcblk0p1");
    std::snprintf(sd.parts[0].label, sizeof(sd.parts[0].label), "Main");
    sd.parts[1] = {};
    sd.parts[1].number = 2u;
    sd.parts[1].startLba = 500u;
    sd.parts[1].state = core::PartitionState::kMounted;
    sd.parts[1].totalBytes = 2u * 1024u * 1024u;
    sd.parts[1].freeBytes = 512u * 1024u;
    std::snprintf(sd.parts[1].path, sizeof(sd.parts[1].path), "/mnt/mmcblk0p2");
    // 5-CJK + 1-ASCII UTF-8 label (16 bytes) verifies no 11-byte UTF-8 truncation.
    std::snprintf(sd.parts[1].label, sizeof(sd.parts[1].label), "我的电子书1");
    sd.parts[2] = {};
    sd.parts[2].number = 3u;
    sd.parts[2].startLba = 1500u;
    sd.parts[2].state = core::PartitionState::kMountFailed;
    std::snprintf(sd.parts[2].path, sizeof(sd.parts[2].path), "/mnt/mmcblk0p3");

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    rt.setSdStorage(&sd);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::FileManagerMode::kSimple),
                            rt.config().fileManagerMode);
    apps::registerAllApps(rt);

    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    rt.start(canvas.bounds(), 1000u);
    rt.commands().push(core::Command::pushApp(core::AppId::kFiles));
    rt.processCommands();
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_STRING("文件", rt.topScreen()->barTitle());
    TEST_ASSERT_EQUAL_UINT(1u, sd.refreshStorageStatsCalls);
    TEST_ASSERT_EQUAL_UINT(1u, flash.storageStatsCalls);

    // Verify internal storage capacity row renders "1/2M" without dangling stack buffer corruption.
    static gfx::StaticFramebuffer<296, 128> expectedFb;
    gfx::Canvas expectedCanvas = expectedFb.makeCanvas();
    expectedCanvas.clear(true);
    const int16_t barH = compositor::SystemBar::heightFor(canvas.bounds());
    const int16_t rowH = uikit::ListView::spaciousRowHeightFor(canvas.bounds());
    uikit::ListView refList;
    refList.configure({0, barH, static_cast<int16_t>(canvas.width()),
                       static_cast<int16_t>(canvas.height() - barH)}, 6u, rowH);
    refList.setSelected(0u);
    const core::Rect row0 = refList.rowRect(0u);
    auto checkCapacity = [&](const char* text) {
        expectedCanvas.clear(true);
        refList.render(expectedCanvas, font, row0, [&](uint16_t idx) -> uikit::ListItemView {
            if (idx == 0u) return {"内部存储", text, gfx::icons::kFolder16, false, true};
            return {"", nullptr, nullptr, false, false};
        });
        for (int16_t y = row0.y; y < row0.bottom(); ++y) {
            for (int16_t x = row0.x; x < row0.right(); ++x) {
                TEST_ASSERT_EQUAL(expectedCanvas.getPixel(x, y), canvas.getPixel(x, y));
            }
        }
    };
    checkCapacity("1/2M");

    uint32_t t = 1100u;
    auto act = [&](core::Action a) {
        t += 50u;
        rt.dispatchEvent(core::Event::makeAction(a, t));
        rt.render(canvas, font, panel);
    };
    auto step = [&](uint16_t n, core::Action a) {
        for (uint16_t i = 0; i < n; ++i) act(a);
    };

    // Root: [internal, p2 (LBA 500), p1 (LBA 1000), p3 (failed)].
    act(core::Action::kNext);
    act(core::Action::kPrev);
    rt.compositor().invalidateFull(true);
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT(1u, flash.storageStatsCalls);
    checkCapacity("1/2M");
    act(core::Action::kConfirm);  // enter internal storage
    TEST_ASSERT_EQUAL_STRING("内部存储", rt.topScreen()->barTitle());
    act(core::Action::kConfirm);  // enter books
    TEST_ASSERT_EQUAL_STRING("书籍", rt.topScreen()->barTitle());
    auto* ws = rt.arena().files();
    TEST_ASSERT_NOT_NULL(ws);
    TEST_ASSERT_EQUAL_UINT(1u, ws->count);
    TEST_ASSERT_EQUAL_STRING("internal.txt", ws->entries.nameAt(0));
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    act(core::Action::kBack);  // resume /books without checking the card
    TEST_ASSERT_EQUAL_STRING("书籍", rt.topScreen()->barTitle());
    TEST_ASSERT_EQUAL_UINT(1u, sd.refreshCalls);
    TEST_ASSERT_EQUAL_UINT(1u, sd.refreshStorageStatsCalls);
    act(core::Action::kBack);     // internal storage, focus on books
    TEST_ASSERT_EQUAL_STRING("内部存储", rt.topScreen()->barTitle());
    flash.overrideUsedBytes = flash.overrideTotalBytes;
    act(core::Action::kBack);     // root, focus internal
    TEST_ASSERT_EQUAL_STRING("文件", rt.topScreen()->barTitle());
    TEST_ASSERT_EQUAL_UINT(2u, flash.storageStatsCalls);
    checkCapacity("0/2M");

    // First SD entry is partition 2 because its start LBA is lower.
    ws = rt.arena().files();
    TEST_ASSERT_NOT_NULL(ws);
    TEST_ASSERT_EQUAL_STRING("SD 卡分区 2 - 我的电子书1", ws->entries.nameAt(1));
    act(core::Action::kNext);
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("SD 卡分区 2 - 我的电子书1", rt.topScreen()->barTitle());
    ws = rt.arena().files();
    TEST_ASSERT_EQUAL_UINT(1u, ws->count);
    TEST_ASSERT_EQUAL_STRING("books", ws->entries.nameAt(0));
    act(core::Action::kConfirm);  // enter SD books
    const auto beforeMenu = sd.refreshCalls;
    act(core::Action::kConfirm);
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    act(core::Action::kBack);
    TEST_ASSERT_EQUAL_UINT(beforeMenu, sd.refreshCalls);
    act(core::Action::kBack);  // back to the partition

    // Simulated card removal while browsing a partition prompts and returns to safe root.
    sd.parts[1].state = core::PartitionState::kMountFailed;
    act(core::Action::kBack);
    TEST_ASSERT_EQUAL_STRING("文件", rt.topScreen()->barTitle());
    TEST_ASSERT_NOT_NULL(rt.topScreen());
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kFiles),
                            static_cast<uint8_t>(rt.topScreen()->appId()));

    // Disabled partition row stays on root and does not enter a directory.
    ws = rt.arena().files();
    TEST_ASSERT_EQUAL_UINT(4u, ws->count);
    step(3u, core::Action::kNext);  // row 3 = failed p3
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("文件", rt.topScreen()->barTitle());

    // Directory mode also shows mounted partition labels with the HardDrive icon at "/".
    sd.parts[1].state = core::PartitionState::kMounted;
    rt.config().fileManagerMode = static_cast<uint8_t>(services::FileManagerMode::kDirectory);
    act(core::Action::kBack);  // pop FilesScreen
    rt.commands().push(core::Command::pushApp(core::AppId::kFiles));
    rt.processCommands();
    rt.render(canvas, font, panel);
    ws = rt.arena().files();
    TEST_ASSERT_NOT_NULL(ws);
    TEST_ASSERT_EQUAL_UINT(4u, ws->count);  // books, fonts, mnt/mmcblk0p2, mnt/mmcblk0p1
    TEST_ASSERT_EQUAL_STRING("mnt/mmcblk0p2", ws->entries.nameAt(2));
    expectedCanvas.clear(true);
    refList.configure({0, barH, static_cast<int16_t>(canvas.width()),
                       static_cast<int16_t>(canvas.height() - barH)}, 6u, rowH);
    refList.setSelected(0u);
    const core::Rect row2 = refList.rowRect(2u);
    refList.render(expectedCanvas, font, row2, [](uint16_t idx) -> uikit::ListItemView {
        if (idx == 2u) return {"mnt/mmcblk0p2", "我的电子书1", gfx::icons::kHardDrive16, false, true};
        return {"", nullptr, nullptr, false, false};
    });
    for (int16_t y = row2.y; y < row2.bottom(); ++y) {
        for (int16_t x = row2.x; x < row2.right(); ++x) {
            TEST_ASSERT_EQUAL(expectedCanvas.getPixel(x, y), canvas.getPixel(x, y));
        }
    }
}

void test_menu_navigation_shares_clean_interval() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.config().fullCleanIntervalPages = 3;
    static gfx::StaticFramebuffer<296, 128> fb, home;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    using Mode = core::RefreshMode;
    rt.start(canvas.bounds(), 1000u);
    auto draw = [&]() { return rt.render(canvas, font, panel); };
    TEST_ASSERT_TRUE(draw() == Mode::kFullClean);
    home = fb;
    auto push = [&](core::AppId id) {
        rt.commands().push(core::Command::pushApp(id));
        rt.processCommands();
    };
    auto pop = [&]() {
        rt.commands().push(core::Command::simple(core::CommandType::kPopScreen));
        rt.processCommands();
    };
    push(core::AppId::kFiles);
    TEST_ASSERT_TRUE(draw() == Mode::kPartialRect);
    pop();
    TEST_ASSERT_TRUE(draw() == Mode::kPartialRect);
    TEST_ASSERT_EQUAL_MEMORY(home.bytes, fb.bytes, sizeof(fb.bytes));
    push(core::AppId::kSettings);
    pop();  // The menu was never displayed.
    TEST_ASSERT_TRUE(draw() == Mode::kNone);
    TEST_ASSERT_EQUAL_UINT16(2u, rt.compositor().scheduler().partialCount());
    push(core::AppId::kSettings);
    TEST_ASSERT_TRUE(draw() == Mode::kFullClean);
    TEST_ASSERT_EQUAL_UINT16(0u, rt.compositor().scheduler().partialCount());
    pop();
    TEST_ASSERT_TRUE(draw() == Mode::kPartialRect);
    push(core::AppId::kClock);
    TEST_ASSERT_TRUE(draw() == Mode::kFullClean);
    TEST_ASSERT_FALSE(rt.compositor().scheduler().periodicFullCleanEnabled());
}

template <int16_t W, int16_t H>
void verify_settings_group_overview() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.config().locale = 1;
    static gfx::StaticFramebuffer<W, H> fb, reference;
    auto canvas = fb.makeCanvas();
    auto full = reference.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    rt.start(canvas.bounds(), 1000u);
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    rt.render(canvas, font, panel);
    const auto initial = fb;
    // Every group, including the wrap back to Reading, fits without scrolling.
    for (unsigned i = 1; i <= 6; ++i) {
        rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 1000u + i));
        TEST_ASSERT_TRUE(rt.render(canvas, font, panel) == core::RefreshMode::kPartialRect);
        TEST_ASSERT_TRUE(panel.lastDirty.w <= 8);
        rt.compositor().invalidateFull(true);
        rt.render(full, font, panel);
        TEST_ASSERT_EQUAL_MEMORY(reference.bytes, fb.bytes, sizeof(fb.bytes));
    }
    TEST_ASSERT_EQUAL_MEMORY(initial.bytes, fb.bytes, sizeof(fb.bytes));
}

void test_settings_group_overview_fits_without_scrolling() {
    verify_settings_group_overview<296, 128>();
    verify_settings_group_overview<400, 300>();
}

template <int16_t W, int16_t H>
void verify_inset_viewport() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    const char* path = "/books/12345678901234567890123456789中文-long-reading-title.txt";
    const char* book = "Chapter 1\nText inside the viewport\nSecond line\n";
    TEST_ASSERT_TRUE(vfs.writeAll(path, reinterpret_cast<const uint8_t*>(book), std::strlen(book)));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi);
    apps::registerAllApps(rt);
    std::strcpy(rt.config().lastBookPath, path);
    rt.config().readerStatusBarEnabled = true;
    static gfx::StaticFramebuffer<W, H> origin;
    static gfx::StaticFramebuffer<W + 16, H + 16> inset;
    auto canvas = origin.makeCanvas();
    auto shifted = inset.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    rt.start(canvas.bounds(), 1000u);
    auto compare = [&](const char* name) {
        rt.render(canvas, font, panel);
        shifted.clear();
        auto& comp = rt.compositor();
        comp.setViewport({8, 8, W, H});
        comp.commit(shifted, font, panel);
        for (int y = 0; y < H; ++y) {
            TEST_ASSERT_EQUAL_MEMORY_MESSAGE(origin.bytes + y * (W / 8),
                inset.bytes + (y + 8) * (W / 8 + 2) + 1, W / 8, name);
        }
        comp.setViewport(canvas.bounds());
    };
    compare("Launcher");
    for (auto id : {core::AppId::kFiles, core::AppId::kSettings, core::AppId::kWeather,
                    core::AppId::kTransfer, core::AppId::kRss, core::AppId::kClock}) {
        rt.commands().push(core::Command::pushApp(id));
        rt.processCommands();
        TEST_ASSERT_TRUE(rt.topScreen()->appId() == id);
        compare(rt.topScreen()->barTitle());
        rt.dispatchEvent(core::Event::makeAction(core::Action::kBack));
    }
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    TEST_ASSERT_TRUE(rt.topScreen()->appId() == core::AppId::kReader);
    char title[32];
    rt.topScreen()->formatBarTitle(title, sizeof(title));
    TEST_ASSERT_EQUAL_STRING("12345678901234567890123456789", title);
    compare("Reader");
}

void test_screen_content_tracks_viewport_origin() {
    verify_inset_viewport<296, 128>();
    verify_inset_viewport<400, 300>();
}

void test_list_scroll_at_view_edges_stays_partial_refresh() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);

    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t t = 1000u;
    rt.start(canvas.bounds(), t);
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    rt.render(canvas, font, panel);

    auto act = [&](core::Action a) {
        t += 50u;
        rt.dispatchEvent(core::Event::makeAction(a, t));
        return rt.render(canvas, font, panel);
    };
    using A = core::Action;
    act(A::kConfirm);  // Enter Reading group (10 items, 5 visible rows on 296x128)

    // Wrapping from top to bottom scrolls the long list and must stay a partial refresh.
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::RefreshMode::kPartialRect),
                            static_cast<uint8_t>(act(A::kPrev)));
    TEST_ASSERT_EQUAL_INT16(16, panel.lastDirty.y);
    TEST_ASSERT_LESS_THAN_INT16(static_cast<int16_t>(canvas.bounds().h), panel.lastDirty.h);

    // Wrapping back from bottom to top scrolls again without a full-screen refresh.
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::RefreshMode::kPartialRect),
                            static_cast<uint8_t>(act(A::kNext)));

    // Moving downward past the viewport edge also stays partial.
    for (int i = 0; i < 5; ++i) {
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::RefreshMode::kPartialRect),
                                static_cast<uint8_t>(act(A::kNext)));
    }
    TEST_ASSERT_EQUAL_INT16(16, panel.lastDirty.y);
    TEST_ASSERT_LESS_THAN_INT16(static_cast<int16_t>(canvas.bounds().h), panel.lastDirty.h);
}

namespace {

class FakeMemoryTelemetry final : public core::IResourceTelemetry {
public:
    core::RuntimeMemoryTelemetry sample(core::RuntimePhase phase) const override {
        core::RuntimeMemoryTelemetry t{};
        t.phase = phase;
        t.heapValid = true;
        t.stackValid = true;
        t.freeHeapBytes = 38u * 1024u;
        t.largestFreeBlockBytes = 20u * 1024u;
        t.minFreeHeapBytes = 31u * 1024u;
        t.stackHeadroomBytes = 2u * 1024u;
        return t;
    }
};

}  // namespace

namespace {

void runHwSwInfoProfile(int profile) {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));

    FakeSdStorage sd;
    sd.count = 1u;
    sd.parts[0].number = 1u;
    sd.parts[0].state = core::PartitionState::kMounted;
    sd.parts[0].totalBytes = 32ull * 1024ull * 1024ull;
    sd.parts[0].freeBytes = 24ull * 1024ull * 1024ull;

    FakeMemoryTelemetry memTelemetry;
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi | core::kCapRtc | core::kCapTempHumi | core::kCapSd);
    rt.setSdStorage(&sd);
    rt.setTelemetry(&memTelemetry);
    rt.setResetReason(services::ResetReason::kPowerOn);
    runtime::BoardInfo bi;
    bi.boardName = "esp8266_gdem029a01";
    bi.mcuName = "ESP8266EX";
    bi.panelDriver = "IL3820";
    bi.buildTime = "Dec 26 2026 12:00";
    bi.flashBytes = 4u * 1024u * 1024u;
    bi.flashSpeedHz = 80u * 1000u * 1000u;
    bi.cpuFreqMhz = 160u;
    bi.panelWidth = 296u;
    bi.panelHeight = 128u;
    bi.panelPhysWidth = 128u;
    bi.panelPhysHeight = 296u;
    bi.hwFeatures = runtime::kHwSdSlot | runtime::kHwRtc;
    rt.setBoardInfo(bi);
    apps::registerAllApps(rt);

    gfx::StaticFramebuffer<296, 128> fbSmallInc, fbSmallFull;
    gfx::StaticFramebuffer<400, 300> fbLargeInc, fbLargeFull;
    gfx::Canvas incCanvas = profile == 0 ? fbSmallInc.makeCanvas() : fbLargeInc.makeCanvas();
    gfx::Canvas fullCanvas = profile == 0 ? fbSmallFull.makeCanvas() : fbLargeFull.makeCanvas();
    incCanvas.clear(true);
    fullCanvas.clear(true);
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panelInc, panelFull;

    uint32_t t = 1000u + static_cast<uint32_t>(profile) * 100000u;
    auto act = [&](core::Action a) {
        t += 50u;
        rt.dispatchEvent(core::Event::makeAction(a, t));
        rt.render(incCanvas, font, panelInc);  // commits only dirty rects into persistent fb
    };
    auto verifyIncremental = [&]() {
        fullCanvas.clear(true);
        rt.compositor().invalidateFull(false);
        rt.render(fullCanvas, font, panelFull);
        TEST_ASSERT_EQUAL_MEMORY(incCanvas.data(), fullCanvas.data(), incCanvas.bufferBytes());
    };
    int cursor = 0;
    int groupCount = 5;
    auto enterItem = [&](int targetIndex, const char* expectedTitle) {
        const int steps = (targetIndex - cursor + groupCount) % groupCount;
        for (int i = 0; i < steps; ++i) act(core::Action::kNext);
        cursor = targetIndex;
        act(core::Action::kConfirm);
        verifyIncremental();
        if (expectedTitle) {
            TEST_ASSERT_EQUAL_STRING(expectedTitle, rt.topScreen()->barTitle());
            TEST_ASSERT_NULL(rt.compositor().activeOverlay());  // page, not the old MessageBox
        }
    };

    rt.start(incCanvas.bounds(), t);
    act(core::Action::kHome);
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    for (int i = 0; i < 4; ++i) act(core::Action::kNext);  // System group (index 4)
    act(core::Action::kConfirm);
    groupCount = 15;        // System group (saved Wi-Fi moved to Network; Diagnostics at 13)
    cursor = 0;
    const uint32_t callsBefore = sd.refreshStorageStatsCalls;
    TEST_ASSERT_EQUAL_UINT(0u, callsBefore);
    TEST_ASSERT_EQUAL_UINT(0u, sd.refreshCalls);
    enterItem(11, "硬件信息");  // item 11 = Hardware Info
    TEST_ASSERT_GREATER_THAN_UINT32(callsBefore, sd.refreshStorageStatsCalls);
    TEST_ASSERT_EQUAL_UINT(1u, sd.refreshCalls);

    for (int step = 0; step < 8; ++step) {
        act(core::Action::kNext);  // info page focus only; list cursor unchanged
        verifyIncremental();
    }

    act(core::Action::kBack);  // back to System settings list (cursor restored to item 11)
    verifyIncremental();
    enterItem(12, "软件信息");  // item 12 = Software Info
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT(1u, sd.refreshCalls);
    TEST_ASSERT_EQUAL_UINT(1u, sd.refreshStorageStatsCalls);

    for (int step = 0; step < 12; ++step) {
        act(core::Action::kNext);
        verifyIncremental();
    }

    // Switch UI language to English and verify localized titles on info pages.
    rt.config().locale = static_cast<uint8_t>(services::i18n::Lang::kEn);
    rt.compositor().invalidateFull(false);
    act(core::Action::kBack);  // returns to item 12 (Software Info)
    cursor = 12;
    enterItem(12, "Software Info");
    act(core::Action::kBack);
    cursor = 12;
    enterItem(11, "Hardware Info");
    act(core::Action::kHome);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kLauncher),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    const auto beforeFonts = sd.refreshCalls;
    act(core::Action::kConfirm);  // Reading group
    act(core::Action::kNext);
    act(core::Action::kConfirm);  // External Font picker
    TEST_ASSERT_NOT_NULL(rt.compositor().activeOverlay());
    TEST_ASSERT_EQUAL_UINT(beforeFonts + 1u, sd.refreshCalls);
    act(core::Action::kBack);
    act(core::Action::kHome);
}

}  // namespace

static void runDiagnosticsPageProfile(int profile) {
    struct Spy {
        uint32_t passiveCalls = 0;
        uint32_t probeCalls = 0;
        uint16_t batMv = 3980u;
        uint8_t rtcStatus = static_cast<uint8_t>(telemetry::RtcStatus::NoMarker);
    } spy;

    SimBackend flash;
    vfs::MountTable vfs;
    vfs.mount("/", &flash, false);
    FakeSdStorage sd;
    sd.count = 1u;
    sd.parts[0].number = 1u;
    sd.parts[0].state = core::PartitionState::kMounted;
    sd.parts[0].totalBytes = 32ull * 1024ull * 1024ull;
    sd.parts[0].freeBytes = 24ull * 1024ull * 1024ull;
    runtime::AppRuntime rt;
    runtime::RuntimeHooks hooks{};
    hooks.userData = &spy;
    hooks.onSampleDiagnostics = [](void* user, services::DiagnosticsSnapshot& out, bool probe) {
        auto* s = static_cast<Spy*>(user);
        if (probe) ++s->probeCalls;
        else ++s->passiveCalls;
        out.rtcStatus = s->rtcStatus;
        out.rtcI2cErr = 0u;
        out.rtcMarker = 0x00u;
        out.rtcFlags = 0x02u;
        out.rtcControl = 0x40u;
        out.sdMountHz = 4000000u;
        out.panelTimeouts = 2u;
        out.rightKeyPin = 3u;
        out.keyDownMask = 0x01u;
        out.probeTempTenths = 235;
        out.probeHumiPct = 48u;
        out.probeBatMv = s->batMv;
        out.diagFlags = services::kDiagShtOk | services::kDiagAdcOk | services::kDiagPanelBusy;
        out.staleEventsDropped = 3u;
    };
    rt.init(&vfs, core::kCapWifi | core::kCapRtc | core::kCapTempHumi | core::kCapSd, hooks);
    rt.setSdStorage(&sd);
    apps::registerAllApps(rt);

    gfx::StaticFramebuffer<296, 128> fbSmallInc, fbSmallFull;
    gfx::StaticFramebuffer<400, 300> fbLargeInc, fbLargeFull;
    gfx::Canvas incCanvas = profile == 0 ? fbSmallInc.makeCanvas() : fbLargeInc.makeCanvas();
    gfx::Canvas fullCanvas = profile == 0 ? fbSmallFull.makeCanvas() : fbLargeFull.makeCanvas();
    incCanvas.clear(true);
    fullCanvas.clear(true);
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panelInc, panelFull;
    uint32_t t = 2000u + static_cast<uint32_t>(profile) * 100000u;
    auto act = [&](core::Action a) {
        t += 50u;
        rt.dispatchEvent(core::Event::makeAction(a, t));
        rt.render(incCanvas, font, panelInc);
    };
    auto verifyIncremental = [&]() {
        fullCanvas.clear(true);
        rt.compositor().invalidateFull(false);
        rt.render(fullCanvas, font, panelFull);
        TEST_ASSERT_EQUAL_MEMORY(incCanvas.data(), fullCanvas.data(), incCanvas.bufferBytes());
    };

    rt.start(incCanvas.bounds(), t);
    act(core::Action::kHome);
    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    for (int i = 0; i < 4; ++i) act(core::Action::kNext);  // System group
    act(core::Action::kConfirm);
    // Enter Hardware Info (11) -> passive only.
    for (int i = 0; i < 11; ++i) act(core::Action::kNext);
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(0u, spy.probeCalls);
    TEST_ASSERT_GREATER_THAN_UINT32(0u, spy.passiveCalls);
    act(core::Action::kBack);
    // Move to Diagnostics (13) -> live probe!
    act(core::Action::kNext);
    act(core::Action::kNext);
    const uint32_t sdBefore = sd.refreshCalls;
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("硬件诊断", rt.topScreen()->barTitle());
    TEST_ASSERT_EQUAL_UINT32(1u, spy.probeCalls);
    TEST_ASSERT_GREATER_THAN_UINT32(sdBefore, sd.refreshCalls);
    verifyIncremental();
    for (int step = 0; step < 10; ++step) {
        act(core::Action::kNext);
        verifyIncremental();
    }
    // Confirm triggers fresh re-probe.
    spy.batMv = 4010u;
    spy.rtcStatus = static_cast<uint8_t>(telemetry::RtcStatus::Ok);
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(2u, spy.probeCalls);
    verifyIncremental();
    // Back returns to System group item 13 (kDiagnostics).
    rt.config().locale = static_cast<uint8_t>(services::i18n::Lang::kEn);
    rt.compositor().invalidateFull(false);
    act(core::Action::kBack);
    act(core::Action::kConfirm);
    TEST_ASSERT_EQUAL_STRING("Diagnostics", rt.topScreen()->barTitle());
    TEST_ASSERT_EQUAL_UINT32(3u, spy.probeCalls);
}

void test_settings_diagnostics_page_probes_and_refreshes() {
    runDiagnosticsPageProfile(0);
    runDiagnosticsPageProfile(1);
}

template <uint16_t W, uint16_t H>
static void runPortraitStandbyCheck() {
    SimBackend flash;
    vfs::MountTable vfs;
    vfs.mount("/", &flash, false);
    services::Config cfg{};
    services::configInitDefaults(cfg);
    cfg.locale = static_cast<uint8_t>(services::i18n::Lang::kEn);
    runtime::AppState st{};
    st.batteryValid = true;
    st.batteryPct = 72u;
    st.batteryVolts = 3.92f;
    st.readingRunSeconds = 900u;
    st.readingRunPages = 24u;
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);

    gfx::StaticFramebuffer<W, H> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    canvas.setPortrait(true);
    auto hasInk = [&]() {
        for (uint8_t b : fb.bytes) {
            if (b != 0xFFu) return true;
        }
        return false;
    };

    // Low battery
    canvas.clear(true);
    apps::renderStandbyScreen(canvas, font, cfg, st, vfs, core::SleepReason::kLowBattery);
    TEST_ASSERT_TRUE(hasInk());

    // Progress card
    cfg.standbyMode = static_cast<uint8_t>(services::StandbyMode::kProgressCard);
    canvas.clear(true);
    apps::renderStandbyScreen(canvas, font, cfg, st, vfs, core::SleepReason::kManual);
    TEST_ASSERT_TRUE(hasInk());

    // Memo slip with QR
    services::MemoSlip slip{};
    std::snprintf(slip.title, sizeof(slip.title), "Memo");
    std::snprintf(slip.body, sizeof(slip.body), "Portrait standby check");
    std::snprintf(slip.qrPayload, sizeof(slip.qrPayload), "https://example.org");
    vfs::VfsRecordStore memoStore(vfs, vfs::kMemoSlipStatePath);
    TEST_ASSERT_TRUE(services::MemoSlipStore::save(memoStore, slip));
    cfg.standbyMode = static_cast<uint8_t>(services::StandbyMode::kMemoSlip);
    canvas.clear(true);
    apps::renderStandbyScreen(canvas, font, cfg, st, vfs, core::SleepReason::kManual);
    TEST_ASSERT_TRUE(hasInk());
    // Verify QR occupies the lower half in portrait mode (larger than legacy 42px side-by-side cap).
    uint32_t qrDark = 0u;
    const int16_t qrStartY = static_cast<int16_t>(canvas.height() / 2);
    for (int16_t y = qrStartY; y < canvas.height() - 36; ++y) {
        for (int16_t x = 0; x < canvas.width(); ++x) {
            if (canvas.getPixel(x, y)) ++qrDark;
        }
    }
    TEST_ASSERT_GREATER_THAN_UINT32(400u, qrDark);

    // Freeze mode must not mutate framebuffer.
    gfx::StaticFramebuffer<W, H> before = fb;
    cfg.standbyMode = static_cast<uint8_t>(services::StandbyMode::kFreezePage);
    apps::renderStandbyScreen(canvas, font, cfg, st, vfs, core::SleepReason::kManual);
    TEST_ASSERT_EQUAL_MEMORY(before.bytes, fb.bytes, sizeof(fb.bytes));
}

void test_standby_portrait_and_freeze() {
    runPortraitStandbyCheck<296, 128>();
    runPortraitStandbyCheck<400, 300>();
}

void test_settings_hw_and_sw_info_pages_replace_device_info_dialog() {
    runHwSwInfoProfile(0);
    runHwSwInfoProfile(1);
}

void test_portrait_to_landscape_resyncs_viewport_with_fresh_canvas() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    const char* path = "/books/orient.txt";
    const char* book = "Chapter 1 Orientation\nFresh canvas per frame must restore landscape viewport.\n";
    TEST_ASSERT_TRUE(vfs.writeAll(path, reinterpret_cast<const uint8_t*>(book), std::strlen(book)));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.config().readingOrientation = static_cast<uint8_t>(services::Orientation::kPortrait);

    static gfx::StaticFramebuffer<296, 128> fb, refFb;
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t now = 1000u;

    auto renderFresh = [&]() {
        // Mirror embedded loop(), which constructs a fresh default-landscape Canvas each iteration.
        gfx::Canvas fresh = fb.makeCanvas();
        return rt.render(fresh, font, panel);
    };
    auto act = [&](core::Action a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        renderFresh();
    };

    rt.start({0, 0, 296, 128}, now);
    renderFresh();
    refFb = fb;

    // Open book in portrait: viewport switches to 128x296.
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    renderFresh();
    TEST_ASSERT_EQUAL_INT16(128, rt.compositor().viewport().w);
    TEST_ASSERT_EQUAL_INT16(296, rt.compositor().viewport().h);

    // Toggle Orientation from Portrait -> Landscape in Reader Layout subview.
    act(core::Action::kConfirm);  // Reader menu
    act(core::Action::kNext);     // Jump
    act(core::Action::kNext);     // Type / Layout
    act(core::Action::kConfirm);  // Enter Layout subview
    act(core::Action::kNext);     // Layout preset
    act(core::Action::kNext);     // Orientation
    act(core::Action::kConfirm);  // Portrait -> Landscape

    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(services::Orientation::kLandscape),
                            rt.config().readingOrientation);
    TEST_ASSERT_EQUAL_INT16(296, rt.compositor().viewport().w);
    TEST_ASSERT_EQUAL_INT16(128, rt.compositor().viewport().h);

    // Back to body, verify full redraw consistency in landscape.
    act(core::Action::kBack);
    const auto landBody = fb;
    rt.compositor().invalidateFull(false);
    renderFresh();
    TEST_ASSERT_EQUAL_MEMORY(landBody.bytes, fb.bytes, sizeof(fb.bytes));

    // Switch back to portrait, then press Home to return to landscape Launcher.
    act(core::Action::kConfirm);
    act(core::Action::kNext);
    act(core::Action::kNext);
    act(core::Action::kConfirm);
    act(core::Action::kNext);
    act(core::Action::kNext);
    act(core::Action::kConfirm);  // Landscape -> Portrait
    TEST_ASSERT_EQUAL_INT16(128, rt.compositor().viewport().w);
    TEST_ASSERT_EQUAL_INT16(296, rt.compositor().viewport().h);

    act(core::Action::kHome);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kLauncher),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
    TEST_ASSERT_EQUAL_INT16(296, rt.compositor().viewport().w);
    TEST_ASSERT_EQUAL_INT16(128, rt.compositor().viewport().h);
    const auto homeAfterPortrait = fb;
    rt.compositor().invalidateFull(true);
    renderFresh();
    TEST_ASSERT_EQUAL_MEMORY(homeAfterPortrait.bytes, fb.bytes, sizeof(fb.bytes));
}

template <int16_t W, int16_t H>
void verify_transfer_ap_password_viewport() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi);
    apps::registerAllApps(rt);

    static gfx::StaticFramebuffer<W, H> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency, &emergency);
    NullPanel panel;

    rt.start(canvas.bounds(), 1000u);
    rt.render(canvas, font, panel);

    rt.commands().push(core::Command::pushApp(core::AppId::kTransfer));
    rt.processCommands();
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kTransfer),
                            static_cast<uint8_t>(rt.topScreen()->appId()));

    runtime::TransferWorkspace* ws = rt.arena().transfer();
    TEST_ASSERT_NOT_NULL(ws);
    TEST_ASSERT_TRUE(ws->isApMode);
    TEST_ASSERT_TRUE(ws->apPass[0] != '\0');

    // Render with password A.
    std::snprintf(ws->apSsid, sizeof(ws->apSsid), "InkSlip-1A2B");
    std::snprintf(ws->apPass, sizeof(ws->apPass), "abcd2345");
    std::snprintf(ws->url, sizeof(ws->url), "http://192.168.4.1");
    std::snprintf(ws->pairingPin, sizeof(ws->pairingPin), "123456");
    rt.compositor().invalidateFull(true);
    rt.render(canvas, font, panel);
    const auto framePassA = fb;

    // Changing apPass must visibly update the framebuffer in AP mode.
    std::snprintf(ws->apPass, sizeof(ws->apPass), "wxyz6789");
    rt.compositor().invalidate(rt.compositor().contentRect());
    rt.render(canvas, font, panel);
    TEST_ASSERT_TRUE(std::memcmp(framePassA.bytes, fb.bytes, sizeof(fb.bytes)) != 0);

    // Partial redraw of contentRect must match full redraw byte-for-byte.
    const auto framePassBPartial = fb;
    rt.compositor().invalidateFull(true);
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_MEMORY(framePassBPartial.bytes, fb.bytes, sizeof(fb.bytes));

    // Toggling Wi-Fi QR via kNext must also match full redraw byte-for-byte.
    rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, 1100u));
    TEST_ASSERT_TRUE(rt.render(canvas, font, panel) == core::RefreshMode::kPartialRect);
    TEST_ASSERT_TRUE(panel.lastDirty.w * panel.lastDirty.h * 5 < W * H * 2);
    TEST_ASSERT_TRUE(panel.lastDirty.right() < W / 2);
    const auto frameQrPartial = fb;
    TEST_ASSERT_TRUE(std::memcmp(framePassBPartial.bytes, fb.bytes, sizeof(fb.bytes)) != 0);
    rt.compositor().invalidateFull(true);
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_MEMORY(frameQrPartial.bytes, fb.bytes, sizeof(fb.bytes));

    // In STA mode, apPass is never displayed even if non-empty.
    ws->isApMode = false;
    std::snprintf(ws->staSsid, sizeof(ws->staSsid), "HomeWiFi");
    std::snprintf(ws->staIp, sizeof(ws->staIp), "192.168.1.42");
    std::snprintf(ws->url, sizeof(ws->url), "http://192.168.1.42");
    std::snprintf(ws->apPass, sizeof(ws->apPass), "wxyz6789");
    rt.compositor().invalidateFull(true);
    rt.render(canvas, font, panel);
    const auto frameStaWithPass = fb;

    ws->apPass[0] = '\0';
    rt.compositor().invalidateFull(true);
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_MEMORY(frameStaWithPass.bytes, fb.bytes, sizeof(fb.bytes));

    // In STA mode, the network line displays staSsid instead of duplicating staIp.
    std::snprintf(ws->staSsid, sizeof(ws->staSsid), "Office-5G");
    rt.compositor().invalidate(rt.compositor().contentRect());
    rt.render(canvas, font, panel);
    TEST_ASSERT_TRUE(std::memcmp(frameStaWithPass.bytes, fb.bytes, sizeof(fb.bytes)) != 0);
    const auto frameStaSsidPartial = fb;
    rt.compositor().invalidateFull(true);
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_MEMORY(frameStaSsidPartial.bytes, fb.bytes, sizeof(fb.bytes));

    std::snprintf(ws->staIp, sizeof(ws->staIp), "10.0.0.99");
    rt.compositor().invalidateFull(true);
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_MEMORY(frameStaSsidPartial.bytes, fb.bytes, sizeof(fb.bytes));
}

void test_transfer_screen_displays_ap_password_on_dual_viewports() {
    verify_transfer_ap_password_viewport<296, 128>();
    verify_transfer_ap_password_viewport<400, 300>();
}

void test_ux_bookmarks_clock_rss_portrait_and_single_image() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    (void)vfs.mkdir("/books");
    char body[1600]{};
    size_t bodyLen = 0;
    for (int i = 0; i < 60 && bodyLen + 32 < sizeof(body); ++i) {
        bodyLen += static_cast<size_t>(std::snprintf(body + bodyLen, sizeof(body) - bodyLen,
                                                     "Line %d hello reader text.\n", i));
    }
    TEST_ASSERT_TRUE(vfs.writeAll("/books/bm.txt", reinterpret_cast<const uint8_t*>(body), bodyLen));

    // 1. Reader full 10-bookmark SubView scrolling & jump (>8 old OptionPicker limit)
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<296, 128> fb, ref;
    auto canvas = fb.makeCanvas();
    auto full = ref.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel, fullPanel;
    uint32_t now = 1000;
    auto act = [&](core::Action a) { rt.dispatchEvent(core::Event::makeAction(a, ++now)); rt.processCommands(); rt.render(canvas, font, panel); };

    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::openBook("/books/bm.txt"));
    rt.processCommands();
    rt.render(canvas, font, panel);
    auto* ws = rt.arena().reader();
    TEST_ASSERT_NOT_NULL(ws);
    uint32_t tenthOff = 0;
    for (uint8_t i = 0; i < 10; ++i) {
        const uint32_t off = static_cast<uint32_t>(i * 60 + 20);
        ws->state.toggleBookmark(off);
        if (i == 9) tenthOff = off;
    }
    TEST_ASSERT_EQUAL_UINT8(10, ws->state.bookmarkCount());
    // Open Reader menu -> Jump -> Bookmarks SubView
    act(core::Action::kConfirm);
    act(core::Action::kNext);
    act(core::Action::kConfirm);
    act(core::Action::kNext);
    act(core::Action::kNext);
    act(core::Action::kConfirm);
    // Navigate to 10th bookmark (index 9) and verify partial == full redraw
    for (int i = 0; i < 9; ++i) act(core::Action::kNext);
    rt.compositor().invalidateFull(false);
    rt.render(full, font, fullPanel);
    TEST_ASSERT_EQUAL_MEMORY(full.data(), canvas.data(), canvas.bufferBytes());
    act(core::Action::kConfirm);
    auto* rdr = static_cast<apps::ReaderScreen*>(rt.topScreen());
    TEST_ASSERT_EQUAL_UINT32(tenthOff, rdr->currentOffset());

    // 2. ClockScreen kPrev toggles minimal layout; kNext shows sync Toast
    rt.commands().push(core::Command::pushApp(core::AppId::kClock));
    rt.processCommands();
    const bool beforeMin = rt.config().clockMinimalEnabled;
    act(core::Action::kPrev);
    TEST_ASSERT_TRUE(rt.config().clockMinimalEnabled != beforeMin);
    act(core::Action::kNext);
    // Toast is active (no Wi-Fi configured -> kWeatherErrNoWifi)
    const auto withToast = fb;
    now += 4000;
    rt.tick(now);
    rt.render(canvas, font, panel);
    TEST_ASSERT_TRUE(std::memcmp(withToast.bytes, fb.bytes, sizeof(fb.bytes)) != 0);

    // 3. RssScreen respects readingOrientation in article reading only
    seedRss(vfs);
    rt.config().readingOrientation = static_cast<uint8_t>(services::Orientation::kPortrait);
    rt.commands().push(core::Command::pushApp(core::AppId::kRss));
    rt.processCommands();
    rt.render(canvas, font, panel);
    TEST_ASSERT_FALSE(rt.topScreen()->wantsPortrait());
    act(core::Action::kConfirm);  // open feed
    TEST_ASSERT_FALSE(rt.topScreen()->wantsPortrait());
    act(core::Action::kConfirm);  // open article 1
    TEST_ASSERT_TRUE(rt.topScreen()->wantsPortrait());
    act(core::Action::kBack);     // back to article list
    TEST_ASSERT_FALSE(rt.topScreen()->wantsPortrait());
}

void test_reader_long_book_io_budget() {
    struct Cost {
        unsigned calls = 0, bytes = 0, ticks = 0, slices = 0, replay = 0;
    };
    struct BookCard final : SimBackend {
        std::string book;
        bool failRead = false;
        mutable Cost cost;
        core::VfsStat stat(const char* p) const override {
            if (std::strcmp(p, "/long.txt")) return SimBackend::stat(p);
            return {static_cast<uint32_t>(book.size()), true, false, true};
        }
        size_t readAt(const char* p, uint32_t off, uint8_t* dst, size_t len) const override {
            if (std::strcmp(p, "/long.txt") || off >= book.size()) return 0;
            ++cost.calls;
            if (failRead) return 0;
            const size_t n = book.copy(reinterpret_cast<char*>(dst), len, off);
            cost.bytes += n;
            return n;
        }
    } card;
    card.readOnly = true;
    // Three 16-byte lines per page at 24 px. Fixed offsets are independent of PageIndex.
    constexpr unsigned pages = 512 * 48, pageBytes = 48;
    card.book.reserve(pages * pageBytes);
    for (unsigned ch = 1; ch <= 512; ++ch) {
        char heading[20];
        std::snprintf(heading, sizeof(heading), "Chapter %03u abc\n", ch);
        card.book += heading;
        for (unsigned i = 1; i < 48 * 3; ++i) card.book += "一二三四五\n";
    }
    TEST_ASSERT_EQUAL_UINT32(pages * pageBytes, card.book.size());
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    TEST_ASSERT_TRUE(fs.mount("/mnt/mmcblk0p1", &card, true));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapSd);
    apps::registerAllApps(rt);
    rt.config().readingFontSizePx = 24;
    gfx::StaticFramebuffer<296, 128> fb{};
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 1;
    rt.start(canvas.bounds(), now);
    auto render = [&] { rt.render(canvas, font, panel); };
    auto check = [](const char* phase, Cost c, Cost max) {
        std::printf("long-book %s: %u reads, %u bytes, %u ticks, %u slices, %u replay\n",
                    phase, c.calls, c.bytes, c.ticks, c.slices, c.replay);
        TEST_ASSERT_LESS_OR_EQUAL_UINT_MESSAGE(max.calls, c.calls, phase);
        TEST_ASSERT_LESS_OR_EQUAL_UINT_MESSAGE(max.bytes, c.bytes, phase);
        TEST_ASSERT_LESS_OR_EQUAL_UINT_MESSAGE(max.ticks, c.ticks, phase);
    };
    TEST_ASSERT_TRUE(rt.commands().push(core::Command::openBook("/mnt/mmcblk0p1/long.txt")));
    rt.processCommands();
    render();
    TEST_ASSERT_NOT_NULL(rt.arena().reader());
    auto& ws = *rt.arena().reader();
    auto* screen = static_cast<apps::ReaderScreen*>(rt.topScreen());
    auto tick = [&] {
        const auto before = screen->replayedPagesForTest;
        rt.tick(++now);
        ++card.cost.ticks;
        const unsigned replay = screen->replayedPagesForTest - before;
        TEST_ASSERT_LESS_OR_EQUAL_UINT(4, replay);
        if (replay) ++card.cost.slices;
        card.cost.replay += replay;
    };
    TEST_ASSERT_EQUAL_UINT32(pageBytes, ws.pageIndex.nextOffset());
    check("open", card.cost, {4, 1024, 0});
    card.cost = {};
    Cost scan;
    // Only one task can advance per Tick. Separate chapter reads from pagination.
    while (rt.tasks().hasPendingWork() && card.cost.ticks < pages) {
        const uint32_t cursor = ws.chapters.cursor(), indexed = ws.pageIndex.indexedPages();
        const Cost before = card.cost;
        tick();
        if (ws.chapters.cursor() != cursor) {
            scan.calls += card.cost.calls - before.calls;
            scan.bytes += card.cost.bytes - before.bytes;
            ++scan.ticks;
        }
        TEST_ASSERT_LESS_OR_EQUAL_UINT32(indexed + 4, ws.pageIndex.indexedPages());
        if (card.cost.ticks == 2) {
            const Cost background = card.cost;
            card.cost = {};
            rt.dispatchEvent(core::Event::makeAction(core::Action::kNext, ++now));
            render();
            TEST_ASSERT_EQUAL_UINT32(pageBytes, screen->currentOffset());
            check("turn", card.cost, {2, 257, 0});
            card.cost = background;
        }
    }
    TEST_ASSERT_TRUE(ws.pageIndex.isComplete() && ws.chapters.isComplete());
    TEST_ASSERT_EQUAL_UINT32(pages, ws.pageIndex.indexedPages());
    TEST_ASSERT_EQUAL_UINT16(64, ws.chapters.count());
    TEST_ASSERT_EQUAL_UINT32(63 * 48 * pageBytes + 16, ws.chapters.cursor());
    check("group", scan, {568, 145408, 284});
    check("background", card.cost, {6712, 1718160, 6428});

    // Outside both the 128-page ring and the first chapter group.
    constexpr unsigned target = 136 * 48; // Chapter 137, zero-based page.
    auto jump = [&](unsigned number) {
        card.cost = {};
        rt.dispatchEvent(core::Event::makeDialogResult(306, true, number, rt.activeScreenGeneration()));
    };
    jump(target + 1);
    tick(); tick();
    TEST_ASSERT_TRUE(rt.tasks().hasPendingWork());
    check("before-back", card.cost, {2, 512, 2});
    TEST_ASSERT_EQUAL_UINT(8, card.cost.replay);
    card.cost = {};
    rt.dispatchEvent(core::Event::makeAction(core::Action::kBack, ++now));
    render();
    check("back", card.cost, {0, 0, 0});
    tick();
    TEST_ASSERT_EQUAL_UINT(0, card.cost.calls);
    TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
    TEST_ASSERT_EQUAL_UINT32(pageBytes, screen->currentOffset());
    jump(target + 1);
    while (screen->currentOffset() == pageBytes && card.cost.ticks < 200) tick();
    render();
    TEST_ASSERT_EQUAL_UINT32(target, screen->currentPage());
    TEST_ASSERT_EQUAL_UINT32(target * pageBytes, screen->currentOffset());
    check("jump", card.cost, {35, 8705, 33});
    TEST_ASSERT_EQUAL_UINT(129, card.cost.replay);
    TEST_ASSERT_EQUAL_UINT(33, card.cost.slices);
    card.cost = {};
    while (ws.chapters.cursor() < screen->currentOffset() + 16 && card.cost.ticks < 32) tick();
    TEST_ASSERT_GREATER_THAN_UINT16(0, ws.chapters.count());
    TEST_ASSERT_EQUAL_STRING("Chapter 137 abc", ws.chapters.entry(ws.chapters.count() - 1).title);
    check("follow", card.cost, {34, 8704, 17});
    TEST_ASSERT_EQUAL_UINT32(pages, ws.pageIndex.indexedPages());
    TEST_ASSERT_EQUAL_UINT32(target * pageBytes, screen->currentOffset());

    // Let the chapter task finish between jumps; its cost is measured separately above.
    auto settle = [&] {
        for (unsigned i = 0; rt.tasks().hasPendingWork() && i < 1024; ++i) tick();
        TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
    };
    auto visit = [&](unsigned number, unsigned expectedReplay) {
        settle();
        jump(number);
        const unsigned offset = (number - 1) * pageBytes;
        while (screen->currentOffset() != offset && card.cost.ticks < 200) tick();
        render();
        TEST_ASSERT_EQUAL_UINT32(offset, screen->currentOffset());
        TEST_ASSERT_EQUAL_UINT32(number - 1, screen->currentPage());
        const auto& index = rt.arena().reader()->pageIndex;
        TEST_ASSERT_TRUE(index.isComplete());
        TEST_ASSERT_EQUAL_UINT32(pages, index.indexedPages());
        char label[48];
        std::snprintf(label, sizeof(label), "page %u at %u", number, offset);
        const unsigned slices = (expectedReplay + 3) / 4;
        const unsigned drawBytes = number == pages ? pageBytes + 1 : 257;
        check(label, card.cost, {slices + 2, slices * 256 + drawBytes, slices});
        TEST_ASSERT_EQUAL_UINT(slices, card.cost.slices);
        TEST_ASSERT_EQUAL_UINT(expectedReplay, card.cost.replay);
    };
    // Repeat via page 2 so both jumps include the same navigation and drawing work.
    for (unsigned number : {6529u, 6145u, 6146u, 6401u, 6656u, 6657u, 24448u, 24449u, 24576u}) {
        for (unsigned i = 0; i < 2; ++i) {
            visit(2, 2);
            visit(number, number > pages - 128 ? 0 : (number - 1) % 256 + 1);
        }
    }
    // Crossing directly into the window, including EOF, must not start another replay.
    visit(24448, 128);
    visit(24449, 0);
    visit(pages, 0);
    visit(2, 2);
    settle();
    jump(target + 1);
    tick(); tick();
    card.failRead = true;
    tick();
    card.failRead = false;
    TEST_ASSERT_TRUE(rt.lastError().code == core::ErrorCode::kIoError);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    TEST_ASSERT_EQUAL_UINT32(pageBytes, screen->currentOffset());
    tick();
    TEST_ASSERT_EQUAL_UINT32(pageBytes, screen->currentOffset());

    // A suspended jump cannot commit on resume. The v5 file has no midpoints;
    // the first full replay learns one, with no extra index publication.
    jump(target + 1);
    tick(); tick();
    TEST_ASSERT_EQUAL_UINT(8, card.cost.replay);
    TEST_ASSERT_TRUE(rt.commands().push(core::Command::pushApp(core::AppId::kFiles)));
    rt.processCommands();
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kPopScreen));
    rt.processCommands();
    render();
    TEST_ASSERT_EQUAL_PTR(screen, rt.topScreen());
    TEST_ASSERT_TRUE(rt.arena().reader()->pageIndex.loadedFromCache());
    settle();
    TEST_ASSERT_EQUAL_UINT32(pageBytes, screen->currentOffset());
    visit(target + 1, 385);
    visit(2, 2);
    visit(target + 1, 129);
    TEST_ASSERT_EQUAL_UINT(1, flash.indexWrites);

    // 20% lands inside a page. A jump to its page number must use the real start.
    settle();
    rt.dispatchEvent(core::Event::makeDialogResult(305, true, 20, rt.activeScreenGeneration()));
    render();
    settle();
    TEST_ASSERT_NOT_EQUAL(0, screen->currentOffset() % pageBytes);
    TEST_ASSERT_EQUAL_UINT32(pages / 5, screen->currentPage());
    visit(pages / 5 + 1, (pages / 5) % 256 + 1);
    rt.dispatchEvent(core::Event::makeAction(core::Action::kHome, ++now));
    TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
}

void test_reader_follows_chapters_across_groups_and_cancels_pending_jump() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    constexpr auto path = "/books/groups.txt";
    char book[4096];
    uint32_t offsets[138]{};
    size_t n = 0;
    for (unsigned ch = 1; ch <= 137; ++ch) {
        offsets[ch] = n;
        n += std::snprintf(book + n, sizeof(book) - n, "Chapter %u\nline\nbody\n", ch);
    }
    TEST_ASSERT_TRUE(fs.writeAll(path, reinterpret_cast<uint8_t*>(book), n));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapNone);
    apps::registerAllApps(rt);
    rt.config().readingFontSizePx = 24;
    static gfx::StaticFramebuffer<296,128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 1;
    rt.start(canvas.bounds(), now);
    auto open = [&] {
        rt.commands().push(core::Command::openBook(path));
        rt.processCommands();
        rt.render(canvas, font, panel);
    };
    open();
    auto* screen = static_cast<apps::ReaderScreen*>(rt.topScreen());
    using A = core::Action;
    auto act = [&](A a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++now));
        rt.render(canvas, font, panel);
    };
    auto finish = [&] {
        for (int i = 0; i < 100; ++i) rt.tick(++now);
        rt.render(canvas, font, panel);
        TEST_ASSERT_FALSE(rt.tasks().hasPendingWork());
    };
    auto adjacent = [&](bool next) {
        act(A::kConfirm); act(A::kNext); act(A::kConfirm);
        for (int i = 0; i < (next ? 4 : 3); ++i) act(A::kNext);
        act(A::kConfirm);
    };
    finish();
    for (int i = 1; i < 64; ++i) act(A::kNext);
    TEST_ASSERT_EQUAL_UINT32(offsets[64], screen->currentOffset());
    TEST_ASSERT_EQUAL_UINT16(64, rt.arena().reader()->chapters.count());
    adjacent(true);
    act(A::kBack);
    TEST_ASSERT_TRUE(rt.arena().reader() != nullptr);
    finish();
    TEST_ASSERT_EQUAL_UINT32(offsets[64], screen->currentOffset());
    adjacent(true);
    finish();
    TEST_ASSERT_EQUAL_UINT32(offsets[65], screen->currentOffset());
    adjacent(false);
    finish();
    TEST_ASSERT_EQUAL_UINT32(offsets[64], screen->currentOffset());
    for (int i = 64; i < 132; ++i) act(A::kNext);
    finish();
    auto checkToc = [&] {
        const auto& chapters = rt.arena().reader()->chapters;
        TEST_ASSERT_TRUE(chapters.cursor() > offsets[132]);
        TEST_ASSERT_TRUE(chapters.startOffset() > 0);
        act(A::kConfirm); act(A::kConfirm); act(A::kConfirm);
        TEST_ASSERT_EQUAL_UINT32(offsets[132], screen->currentOffset());
        adjacent(false);
        finish();
        TEST_ASSERT_EQUAL_UINT32(offsets[131], screen->currentOffset());
        adjacent(true);
        finish();
        TEST_ASSERT_EQUAL_UINT32(offsets[132], screen->currentOffset());
    };
    checkToc();
    act(A::kHome);
    open();
    // Enter the TOC before the very first scan slice on resume.
    act(A::kConfirm); act(A::kConfirm);
    finish();
    act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(offsets[132], screen->currentOffset());
    TEST_ASSERT_NULL(rt.compositor().activeOverlay());
    checkToc();
    act(A::kHome);
    open();
    rt.tick(++now);
    // A partially populated first group must follow the saved position too.
    TEST_ASSERT_TRUE(rt.arena().reader()->chapters.count() > 1);
    act(A::kConfirm); act(A::kConfirm);
    finish();
    act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(offsets[132], screen->currentOffset());
    checkToc();
    act(A::kHome);
    open();
    rt.tick(++now);
    act(A::kConfirm); act(A::kConfirm);
    act(A::kNext);  // Manually select chapter 2, even if a new header row appears.
    finish();
    TEST_ASSERT_EQUAL_UINT32(0, rt.arena().reader()->chapters.startOffset());
    act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(offsets[2], screen->currentOffset());
    act(A::kConfirm); act(A::kNext); act(A::kConfirm);
    act(A::kPrev); act(A::kConfirm);  // Return to the saved position.
    finish();
    TEST_ASSERT_EQUAL_UINT32(offsets[132], screen->currentOffset());
    for (int i = 132; i > 60; --i) act(A::kPrev);
    finish();
    TEST_ASSERT_EQUAL_UINT32(offsets[60], screen->currentOffset());
    TEST_ASSERT_EQUAL_UINT32(0, rt.arena().reader()->chapters.startOffset());
    adjacent(true);
    finish();
    TEST_ASSERT_EQUAL_UINT32(offsets[61], screen->currentOffset());
    act(A::kHome);
}

void test_reader_pending_chapter_jump_releases_tasks_on_io_error_and_suspend() {
    SimBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    constexpr auto path = "/books/split.txt";
    char book[1400];
    std::memset(book, 'a', sizeof(book));
    std::memcpy(book, "Chapter 1\n", 10);
    std::memcpy(book + 506, "\nChapter 2\n", 11);
    std::memcpy(book + 1200, "\nChapter 3\n", 11);
    auto restore = [&] { TEST_ASSERT_TRUE(fs.writeAll(path, reinterpret_cast<uint8_t*>(book), sizeof(book))); };
    restore();
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<296,128> fb;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont fallback;
    gfx::FontRenderer font(&fallback);
    NullPanel panel;
    uint32_t now = 100;
    rt.start(canvas.bounds(), now);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    auto* screen = static_cast<apps::ReaderScreen*>(rt.topScreen());
    using A = core::Action;
    auto act = [&](A action) {
        rt.dispatchEvent(core::Event::makeAction(action, ++now));
        rt.render(canvas, font, panel);
    };
    auto nextChapter = [&] {
        act(A::kConfirm); act(A::kNext); act(A::kConfirm);
        for (int i = 0; i < 4; ++i) act(A::kNext);
        act(A::kConfirm);
    };
    rt.render(canvas, font, panel);
    nextChapter();
    TEST_ASSERT_EQUAL_UINT(2, rt.tasks().activeCount());
    TEST_ASSERT_TRUE(fs.remove(path));  // Chapter task gets the first failed read.
    rt.tick(++now);
    TEST_ASSERT_TRUE(rt.lastError().code == core::ErrorCode::kIoError);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    restore();
    rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(0, screen->currentOffset());
    nextChapter();
    rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(0, screen->currentOffset());
    for (int i = 0; i < 12; ++i) rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(507, screen->currentOffset());
    rt.render(canvas, font, panel);
    act(A::kHome);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    rt.render(canvas, font, panel);
    const auto& chapters = rt.arena().reader()->chapters;
    for (int i = 0; i < 2 && !chapters.cursor(); ++i) rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(512, chapters.cursor());
    TEST_ASSERT_EQUAL_UINT32(507, chapters.scannedThrough());
    nextChapter();  // Chapter 2 is split across slices. Do not jump back to itself.
    TEST_ASSERT_EQUAL_UINT32(507, screen->currentOffset());
    rt.commands().push(core::Command::simple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    TEST_ASSERT_TRUE(rt.state().transferActive);
    TEST_ASSERT_EQUAL_UINT(0, rt.tasks().activeCount());
    rt.commands().push(core::Command::simple(core::CommandType::kExitTransfer));
    rt.processCommands();
    rt.render(canvas, font, panel);
    for (int i = 0; i < 20; ++i) rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(507, screen->currentOffset());
    // Reopen once more and let a jump started mid-heading actually finish.
    act(A::kHome);
    rt.commands().push(core::Command::openBook(path));
    rt.processCommands();
    rt.render(canvas, font, panel);
    for (int i = 0; i < 2 && !rt.arena().reader()->chapters.cursor(); ++i) rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(507, rt.arena().reader()->chapters.scannedThrough());
    nextChapter();
    for (int i = 0; i < 8; ++i) rt.tick(++now);
    TEST_ASSERT_EQUAL_UINT32(1201, screen->currentOffset());
    act(A::kHome);
}

template <uint16_t W, uint16_t H>
static void verify_toc_window_navigation() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    static char book[3072];
    size_t len = 0u;
    uint32_t offsets[136]{};
    for (int i = 1; i <= 135; ++i) {
        offsets[i] = static_cast<uint32_t>(len);
        len += static_cast<size_t>(std::snprintf(book + len, sizeof(book) - len, "Chapter %d\nbody\n", i));
    }
    TEST_ASSERT_TRUE(vfs.writeAll("/books/many.txt", reinterpret_cast<const uint8_t*>(book), len));

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapNone);
    apps::registerAllApps(rt);
    static gfx::StaticFramebuffer<W, H> fb, snapshot;
    auto canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t t = 1000;
    rt.start(canvas.bounds(), t);
    rt.commands().push(core::Command::openBook("/books/many.txt"));
    rt.processCommands();
    auto* rdr = static_cast<apps::ReaderScreen*>(rt.topScreen());
    auto& ws = *rt.arena().reader();
    for (int i = 0; i < 32 && !ws.chapters.isComplete(); ++i) rt.tick(++t);
    TEST_ASSERT_EQUAL_UINT16(64u, ws.chapters.count());
    TEST_ASSERT_TRUE(ws.chapters.hasMoreAfter(ws.doc.size()));

    using A = core::Action;
    auto act = [&](A a) {
        rt.dispatchEvent(core::Event::makeAction(a, ++t));
        rt.render(canvas, font, panel);
    };
    auto finishGroup = [&] {
        for (int i = 0; i < 32 && !ws.chapters.isComplete(); ++i) rt.tick(++t);
        TEST_ASSERT_TRUE(ws.chapters.isComplete());
        rt.render(canvas, font, panel);
        snapshot = fb;
        rt.compositor().invalidateFull(true);
        rt.render(canvas, font, panel);
        TEST_ASSERT_EQUAL_MEMORY(snapshot.bytes, fb.bytes, sizeof(fb.bytes));
    };
    // Open TOC (item 0 of Reader menu)
    act(A::kConfirm);
    act(A::kConfirm);
    // Page steps depend on the viewport and clamp to the final "Next Chapters" row.
    act(A::kQuickHold);
    for (int i = 0; i < 18; ++i) act(A::kNext);
    // Toggle back to single-step mode and press Confirm on "Next Chapters".
    act(A::kQuickHold);
    act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT16(0, ws.chapters.count());
    act(A::kConfirm); // A queued second press must not activate Scan Here.
    TEST_ASSERT_TRUE(ws.chapters.hasPrevWindow());
    act(A::kNext); // Explicitly select Previous Chapters before any heading arrives.
    finishGroup();
    act(A::kConfirm);
    finishGroup();
    TEST_ASSERT_FALSE(ws.chapters.hasPrevWindow());
    act(A::kPrev); act(A::kConfirm); // Wrap from Chapter 1 to Next Chapters.
    finishGroup();
    TEST_ASSERT_EQUAL_UINT16(64u, ws.chapters.count());
    TEST_ASSERT_TRUE(ws.chapters.hasPrevWindow());
    TEST_ASSERT_EQUAL_STRING("Chapter 65", ws.chapters.entry(0).title);
    TEST_ASSERT_EQUAL_STRING("Chapter 128", ws.chapters.entry(63).title);

    // Both Scan Here and Previous Chapters precede the first heading.
    TEST_ASSERT_EQUAL_UINT32(offsets[1], rdr->currentOffset());
    act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(offsets[65], rdr->currentOffset());
    act(A::kConfirm); act(A::kConfirm); // Reopen on Chapter 65.
    act(A::kPrev); act(A::kConfirm);    // Previous Chapters
    finishGroup();
    TEST_ASSERT_FALSE(ws.chapters.hasPrevWindow());
    TEST_ASSERT_EQUAL_STRING("Chapter 1", ws.chapters.entry(0).title);
    TEST_ASSERT_EQUAL_UINT32(offsets[65], rdr->currentOffset());
    act(A::kConfirm); // A late Scan Here header must not steal Chapter 1.
    TEST_ASSERT_EQUAL_UINT32(offsets[1], rdr->currentOffset());

    // Jump by percent to ~75% (past chapter 64), open TOC -> "Scan From Here" is row 0
    act(A::kConfirm); // reader menu
    act(A::kNext);    // Jump
    act(A::kConfirm); // Jump menu
    act(A::kConfirm); // Jump by percent
    for (int i = 0; i < 15; ++i) act(A::kNext); // 0% -> 75%
    act(A::kConfirm);
    const uint32_t deepOff = rdr->currentOffset();
    TEST_ASSERT_TRUE(deepOff > ws.chapters.cursor());

    // Open TOC -> row 0 is auto-selected "Scan From Here" -> Confirm scans around deepOff
    act(A::kConfirm);
    act(A::kConfirm);
    act(A::kConfirm);
    for (int i = 0; i < 32 && !ws.chapters.isComplete(); ++i) rt.tick(++t);
    TEST_ASSERT_TRUE(ws.chapters.startOffset() > 0u);
    TEST_ASSERT_TRUE(ws.chapters.count() > 0u);
    TEST_ASSERT_TRUE(ws.chapters.entry(0).byteOffset >= offsets[90]);
    const auto firstScanned = ws.chapters.entry(0).byteOffset;
    act(A::kConfirm);
    TEST_ASSERT_EQUAL_UINT32(firstScanned, rdr->currentOffset());
    act(A::kHome);
}

void test_toc_fast_paging_and_window_navigation() {
    verify_toc_window_navigation<296, 128>();
    verify_toc_window_navigation<400, 300>();
}

void test_files_delete_on_readonly_sd_and_active_reading_book() {
    SimBackend flash;
    SimBackend sdBackend;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &sdBackend, false));
    TEST_ASSERT_TRUE(vfs.mkdir("/books"));
    TEST_ASSERT_TRUE(vfs.mkdir("/fonts"));
    TEST_ASSERT_TRUE(vfs.mkdir("/etc"));
    TEST_ASSERT_TRUE(vfs.mkdir("/var"));
    TEST_ASSERT_TRUE(vfs.mkdir("/var/state"));
    TEST_ASSERT_TRUE(vfs.mkdir("/var/state/books"));
    TEST_ASSERT_TRUE(vfs.mkdir("/var/cache"));
    TEST_ASSERT_TRUE(vfs.mkdir("/var/cache/idx"));
    const uint8_t novel[] = "Chapter 1\nThe quick brown fox jumps over the lazy dog.\n";
    TEST_ASSERT_TRUE(vfs.writeAll("/mnt/mmcblk0p1/novel.txt", novel, sizeof(novel) - 1u));
    // Mirror hardware policy: MicroSD is mounted strictly read-only during reading.
    sdBackend.readOnly = true;

    FakeSdStorage sd;
    sd.count = 1u;
    sd.boundBackend = &sdBackend;
    sd.parts[0] = {};
    sd.parts[0].number = 1u;
    sd.parts[0].startLba = 2048u;
    sd.parts[0].state = core::PartitionState::kMounted;
    sd.parts[0].totalBytes = 4u * 1024u * 1024u;
    sd.parts[0].freeBytes = 2u * 1024u * 1024u;
    sd.parts[0].readOnly = true;
    std::snprintf(sd.parts[0].path, sizeof(sd.parts[0].path), "/mnt/mmcblk0p1");
    std::snprintf(sd.parts[0].label, sizeof(sd.parts[0].label), "Books");

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapSd);
    rt.setSdStorage(&sd);
    apps::registerAllApps(rt);

    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t nowMs = 1000u;
    rt.start(canvas.bounds(), nowMs);

    // Open the SD book in ReaderScreen so it becomes the currently reading book.
    rt.commands().push(core::Command::openBook("/mnt/mmcblk0p1/novel.txt"));
    rt.processCommands();
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kReader),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
    TEST_ASSERT_EQUAL_STRING("/mnt/mmcblk0p1/novel.txt", rt.config().lastBookPath);
    TEST_ASSERT_TRUE(sdBackend.readOnly);

    const char* path = rt.config().lastBookPath;
    auto* readerWs = rt.arena().reader();
    TEST_ASSERT_NOT_NULL(readerWs);
    const auto id = readerWs->doc.identity();
    reader::BookRepository repo(vfs);
    readerWs->state.setResume(5u);
    TEST_ASSERT_TRUE(repo.saveBookState(path, readerWs->state, id));
    readerWs->state.setResume(10u);
    TEST_ASSERT_TRUE(readerWs->state.toggleBookmark(12u));
    TEST_ASSERT_TRUE(repo.saveBookState(path, readerWs->state, id));
    char statePath[64], indexPath[64];
    TEST_ASSERT_TRUE(vfs::bookStatePathByIdentity(id.contentKey(), id.fileSize, statePath, sizeof(statePath)));
    TEST_ASSERT_TRUE(vfs::pageIndexPathByIdentity(id.contentKey(), id.fileSize, indexPath, sizeof(indexPath)));
    const auto backup = std::string(statePath) + ".bak";
    TEST_ASSERT_TRUE(vfs.exists(backup.c_str()));
    rt.config().lastBookOffset = 10u;

    // Push FilesScreen on top of ReaderScreen (as from Reader menu -> Books).
    rt.commands().push(core::Command::pushApp(core::AppId::kFiles));
    rt.processCommands();
    rt.render(canvas, font, panel);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kFiles),
                            static_cast<uint8_t>(rt.topScreen()->appId()));

    auto act = [&](core::Action a) {
        nowMs += 100u;
        rt.dispatchEvent(core::Event::makeAction(a, nowMs));
        rt.render(canvas, font, panel);
    };

    // Simple mode root: row 0 = Internal, row 1 = SD Partition 1.
    act(core::Action::kNext);
    act(core::Action::kConfirm);  // enter /mnt/mmcblk0p1
    TEST_ASSERT_TRUE(vfs.writeAll(indexPath, novel, 4u));
    auto confirmDelete = [&]() {
        act(core::Action::kConfirm);  // open ActionSheet for novel.txt (row 0)
        act(core::Action::kNext);     // select Delete (item 1)
        act(core::Action::kConfirm);  // open ConfirmDialog
        act(core::Action::kNext);     // focus Delete confirm button
        act(core::Action::kConfirm);  // confirm deletion
    };
    sdBackend.failRemove = true;
    confirmDelete();
    TEST_ASSERT_TRUE(sdBackend.readOnly);
    TEST_ASSERT_EQUAL_STRING("/mnt/mmcblk0p1/novel.txt", rt.config().lastBookPath);
    TEST_ASSERT_EQUAL_UINT32(10u, rt.config().lastBookOffset);
    TEST_ASSERT_TRUE(vfs.exists(path));
    TEST_ASSERT_TRUE(vfs.exists(statePath));
    TEST_ASSERT_TRUE(vfs.exists(backup.c_str()));
    TEST_ASSERT_TRUE(vfs.exists(indexPath));
    reader::BookState recovered;
    reader::TxtDocument doc;
    TEST_ASSERT_TRUE(repo.openBook(path, doc, recovered));
    TEST_ASSERT_EQUAL_UINT32(10u, recovered.resumeOffset());
    TEST_ASSERT_TRUE(recovered.containsBookmark(12u));
    doc.close();

    sdBackend.failRemove = false;
    confirmDelete();
    TEST_ASSERT_FALSE(vfs.exists(statePath));
    TEST_ASSERT_FALSE(vfs.exists(backup.c_str()));
    TEST_ASSERT_FALSE(vfs.exists(indexPath));
    services::Config saved{};
    TEST_ASSERT_TRUE(services::ConfigStore::load(vfs, saved));
    TEST_ASSERT_EQUAL_STRING("", saved.lastBookPath);
    TEST_ASSERT_EQUAL_UINT32(0u, saved.lastBookOffset);

    // The currently reading book on read-only SD must be deleted, readOnly restored, and lastBookPath cleared.
    TEST_ASSERT_FALSE(vfs.exists("/mnt/mmcblk0p1/novel.txt"));
    TEST_ASSERT_TRUE(sdBackend.readOnly);
    TEST_ASSERT_EQUAL_STRING("", rt.config().lastBookPath);
    TEST_ASSERT_EQUAL_UINT32(0u, rt.config().lastBookOffset);

    // Popping FilesScreen back to ReaderScreen must unwind cleanly to Launcher instead of leaving a dead reader.
    act(core::Action::kBack);  // back to simple root
    act(core::Action::kBack);  // pop FilesScreen -> ReaderScreen::onResume -> pop ReaderScreen
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kLauncher),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
}

void test_files_open_long_utf8_book_path_and_config_roundtrip() {
    SimBackend internal;
    SimBackend sdBackend;
    internal.mkdir("/etc");
    internal.mkdir("/books");
    internal.mkdir("/fonts");
    internal.mkdir("/var");
    internal.mkdir("/var/state");
    internal.mkdir("/var/state/books");
    internal.mkdir("/var/cache");
    internal.mkdir("/var/cache/idx");

    // Exercise the last usable byte, including the mount prefix and extension.
    std::string name;
    for (int i = 0; i < 71; ++i) name += "书";
    name += ".txt";
    const std::string relative = "/小说/" + name;
    const std::string absolute = "/mnt/mmcblk0p1" + relative;
    const char* kLongName = name.c_str();
    const char* kRelPath = relative.c_str();
    const char* kFullPath = absolute.c_str();
    TEST_ASSERT_EQUAL_UINT(vfs::MountTable::kMaxPathLen - 1u, absolute.size());
    TEST_ASSERT_GREATER_THAN_UINT(150u, std::strlen(kLongName));
    TEST_ASSERT_GREATER_THAN_UINT(180u, std::strlen(kFullPath));

    sdBackend.mkdir("/小说");
    const char* bookText = "Chapter 1\nLong UTF-8 filename book body on MicroSD.\n";
    TEST_ASSERT_TRUE(sdBackend.writeAll(
        kRelPath, reinterpret_cast<const uint8_t*>(bookText), std::strlen(bookText)));
    sdBackend.readOnly = true;

    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &internal));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &sdBackend));

    FakeSdStorage sd;
    sd.count = 1u;
    sd.boundBackend = &sdBackend;
    sd.parts[0] = {};
    sd.parts[0].number = 1u;
    sd.parts[0].startLba = 2048u;
    sd.parts[0].state = core::PartitionState::kMounted;
    sd.parts[0].totalBytes = 4u * 1024u * 1024u;
    sd.parts[0].freeBytes = 2u * 1024u * 1024u;
    sd.parts[0].readOnly = true;
    std::snprintf(sd.parts[0].path, sizeof(sd.parts[0].path), "/mnt/mmcblk0p1");

    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapSd);
    rt.setSdStorage(&sd);
    apps::registerAllApps(rt);

    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    NullPanel panel;
    uint32_t nowMs = 1000u;
    rt.start(canvas.bounds(), nowMs);

    rt.commands().push(core::Command::pushApp(core::AppId::kFiles));
    rt.processCommands();
    rt.render(canvas, font, panel);

    auto act = [&](core::Action a) {
        nowMs += 100u;
        rt.dispatchEvent(core::Event::makeAction(a, nowMs));
        rt.render(canvas, font, panel);
    };

    // Simple root: row 0 = Internal, row 1 = SD Partition 1.
    act(core::Action::kNext);
    act(core::Action::kConfirm);  // enter /mnt/mmcblk0p1
    act(core::Action::kConfirm);  // enter /mnt/mmcblk0p1/小说
    const auto* fws = rt.arena().files();
    TEST_ASSERT_NOT_NULL(fws);
    TEST_ASSERT_EQUAL_UINT(1u, fws->count);
    TEST_ASSERT_EQUAL_STRING(kLongName, fws->entries.nameAt(0));

    act(core::Action::kConfirm);  // open file ActionSheet
    act(core::Action::kConfirm);  // choose Open (item 0)

    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(core::AppId::kReader),
                            static_cast<uint8_t>(rt.topScreen()->appId()));
    const auto* rws = rt.arena().reader();
    TEST_ASSERT_NOT_NULL(rws);
    TEST_ASSERT_TRUE(rws->doc.isOpen());
    TEST_ASSERT_EQUAL_STRING(kFullPath, rws->doc.vfsPath());
    TEST_ASSERT_EQUAL_STRING(kFullPath, rt.config().lastBookPath);

    // ConfigStore must round-trip the full path without line overflow.
    services::Config loaded{};
    TEST_ASSERT_TRUE(services::ConfigStore::load(vfs, loaded));
    TEST_ASSERT_EQUAL_STRING(kFullPath, loaded.lastBookPath);
    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    TEST_ASSERT_TRUE(rt.state().transferActive);
    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kExitTransfer));
    rt.processCommands();
    TEST_ASSERT_TRUE(sdBackend.readOnly);
    TEST_ASSERT_NOT_NULL(rt.arena().reader());
    TEST_ASSERT_EQUAL_STRING(kFullPath, rt.arena().reader()->doc.vfsPath());
    act(core::Action::kBack);
    TEST_ASSERT_NOT_NULL(rt.arena().files());
    TEST_ASSERT_EQUAL_STRING(kLongName, rt.arena().files()->entries.nameAt(0));

    // Exercise the same mutations as the HTTP handlers while Reader is suspended.
    act(core::Action::kConfirm);
    act(core::Action::kConfirm);
    auto* readerWs = rt.arena().reader();
    TEST_ASSERT_NOT_NULL(readerWs);
    reader::BookRepository repo(vfs);
    TEST_ASSERT_TRUE(readerWs->state.toggleBookmark(8u));
    TEST_ASSERT_TRUE(repo.saveBookState(kFullPath, readerWs->state, readerWs->doc.identity()));
    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    TEST_ASSERT_TRUE(rt.state().transferActive);
    const std::string moved = std::string("/mnt/mmcblk0p1/小说/新") + name.substr(sizeof("书") - 1u);
    TEST_ASSERT_TRUE(vfs.rename(kFullPath, moved.c_str()));
    TEST_ASSERT_TRUE(services::updateFileReferences(rt.config(), kFullPath, moved.c_str()));
    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kSaveConfig));
    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kExitTransfer));
    rt.processCommands();
    TEST_ASSERT_TRUE(sdBackend.readOnly);
    TEST_ASSERT_NOT_NULL(rt.arena().reader());
    TEST_ASSERT_EQUAL_STRING(moved.c_str(), rt.arena().reader()->doc.vfsPath());
    TEST_ASSERT_TRUE(rt.arena().reader()->state.containsBookmark(8u));
    TEST_ASSERT_TRUE(services::ConfigStore::load(vfs, loaded));
    TEST_ASSERT_EQUAL_STRING(moved.c_str(), loaded.lastBookPath);

    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kEnterTransfer));
    rt.processCommands();
    TEST_ASSERT_TRUE(rt.state().transferActive);
    TEST_ASSERT_TRUE(repo.removeFile(moved.c_str()));
    TEST_ASSERT_TRUE(services::updateFileReferences(rt.config(), moved.c_str(), nullptr));
    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kSaveConfig));
    TEST_ASSERT_TRUE(rt.commands().pushSimple(core::CommandType::kExitTransfer));
    rt.processCommands();
    TEST_ASSERT_TRUE(sdBackend.readOnly);
    TEST_ASSERT_NOT_NULL(rt.arena().files());
    TEST_ASSERT_EQUAL_UINT(0u, rt.arena().files()->count);
    TEST_ASSERT_TRUE(services::ConfigStore::load(vfs, loaded));
    TEST_ASSERT_EQUAL_STRING("", loaded.lastBookPath);
}

void test_settings_startup_screen_direct_options() {
    SimBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    runtime::AppRuntime rt;
    rt.init(&vfs, core::kCapWifi);
    apps::registerAllApps(rt);
    rt.start({0, 0, 296, 128}, 1000u);
    auto act = [&](core::Action a) {
        rt.dispatchEvent(core::Event::makeAction(a, 1000u));
        rt.processCommands();
    };

    rt.commands().push(core::Command::pushApp(core::AppId::kSettings));
    rt.processCommands();
    // Group 4: System & Hardware -> item 1: StartupScreen
    for (int i = 0; i < 4; ++i) act(core::Action::kNext);
    act(core::Action::kConfirm);
    act(core::Action::kNext);

    const services::StartupScreen targets[] = {
        services::StartupScreen::kClock,
        services::StartupScreen::kWeather,
        services::StartupScreen::kFiles,
    };
    const services::i18n::StrId expectedLabels[] = {
        services::i18n::StrId::kClockTitle,
        services::i18n::StrId::kWeatherTitle,
        services::i18n::StrId::kFilesTitle,
    };
    for (size_t idx = 0; idx < 3u; ++idx) {
        const auto target = targets[idx];
        act(core::Action::kConfirm);  // open OptionPicker
        auto* ov = rt.compositor().activeOverlay();
        TEST_ASSERT_NOT_NULL(ov);
        // Move from current selection to target index (3, 4, or 5)
        const uint8_t cur = rt.config().startupScreen < 6u ? rt.config().startupScreen : 0u;
        for (int step = cur; step < static_cast<int>(target); ++step) act(core::Action::kNext);
        act(core::Action::kConfirm);
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(target), rt.config().startupScreen);
        services::Config loaded{};
        services::configInitDefaults(loaded);
        TEST_ASSERT_TRUE(services::ConfigStore::load(vfs, loaded));
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(target), loaded.startupScreen);

        gfx::StaticFramebuffer<296, 128> fb;
        gfx::Canvas canvas = fb.makeCanvas();
        gfx::EmergencyFont font;
        gfx::FontRenderer renderer(&font, &font);
        rt.topScreen()->render(canvas, renderer, {0, 0, 296, 128}, {0, 0, 296, 128});
        const char* expected = services::i18n::tr(
            services::i18n::langFromConfig(rt.config().locale), expectedLabels[idx]);
        TEST_ASSERT_TRUE(expected != nullptr && expected[0] != '\0');
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_toc_fast_paging_and_window_navigation);
    RUN_TEST(test_settings_startup_screen_direct_options);
    RUN_TEST(test_reader_long_book_io_budget);
    RUN_TEST(test_reader_follows_chapters_across_groups_and_cancels_pending_jump);
    RUN_TEST(test_reader_pending_chapter_jump_releases_tasks_on_io_error_and_suspend);
    RUN_TEST(test_ux_bookmarks_clock_rss_portrait_and_single_image);
    RUN_TEST(test_rss_offline_reading_navigation_and_redraw);
    RUN_TEST(test_boot_rss_visits_each_feed_once_and_yields_to_foreground);
    RUN_TEST(test_boot_rss_releases_writer_for_visible_rss_config_and_sleep);
    RUN_TEST(test_boot_rss_foreground_visit_ends_pass_even_when_radio_is_busy);
    RUN_TEST(test_rss_download_shares_writer_with_deferred_last_app_and_sleep);
    RUN_TEST(test_rss_update_validation_preserves_previous_feed);
    RUN_TEST(test_rss_config_validation_backup_and_write_only_key);
    RUN_TEST(test_all_8_apps_navigation_and_standby_on_dual_viewports);
    RUN_TEST(test_settings_hw_and_sw_info_pages_replace_device_info_dialog);
    RUN_TEST(test_settings_diagnostics_page_probes_and_refreshes);
    RUN_TEST(test_standby_portrait_and_freeze);
    RUN_TEST(test_portrait_to_landscape_resyncs_viewport_with_fresh_canvas);
    RUN_TEST(test_transfer_screen_displays_ap_password_on_dual_viewports);
    RUN_TEST(test_files_delete_on_readonly_sd_and_active_reading_book);
    RUN_TEST(test_files_open_long_utf8_book_path_and_config_roundtrip);
    RUN_TEST(test_i18n_ui_switching_and_reader_experience_features);
    RUN_TEST(test_settings_wifi_pages_and_failed_save);
    RUN_TEST(test_settings_screen_exposes_all_configurable_options);
    RUN_TEST(test_clock_regions_manual_sync_and_refresh);
    RUN_TEST(test_clock_layouts_and_partial_redraw);
    RUN_TEST(test_utility_screen_numeric_formatting);
    RUN_TEST(test_weather_layout_and_partial_redraw_consistency);
    RUN_TEST(test_jump_chapters_and_cancel_incremental_pagination);
    RUN_TEST(test_reader_full_index_preserves_total_and_early_position_across_reopens);
    RUN_TEST(test_reader_upgrades_a_wrapped_v4_index_and_reuses_the_nearest_checkpoint);
    RUN_TEST(test_reader_index_history_during_scan_and_failed_eof_retry);
    RUN_TEST(test_reader_sd_index_resumes_after_removal_and_cold_wake);
    RUN_TEST(test_reader_publishes_single_page_index_after_layout_change);
    RUN_TEST(test_reader_index_cancel_reflow_and_cache_failure_preserve_book_state);
    RUN_TEST(test_jump_rebuilds_old_window_and_preserves_position_on_read_failure);
    RUN_TEST(test_open_book_path_is_scoped_to_reader_entry);
    RUN_TEST(test_reader_cold_reset_without_leaving_reader);
    RUN_TEST(test_reader_cold_resume_across_chapter_groups_with_complete_index);
    RUN_TEST(test_reader_reset_during_index_and_cancelled_page_jump_on_read_only_sd);
    RUN_TEST(test_reader_checkpoint_coalesces_busy_turns_and_retries_failed_write);
    RUN_TEST(test_reader_turns_during_panel_busy_match_individual_turns);
    RUN_TEST(test_reader_menu_redraw_and_freeze);
    RUN_TEST(test_sleep_from_settings_and_battery_values);
    RUN_TEST(test_ui_font_and_reading_font_are_independent_with_fallbacks);
    RUN_TEST(test_sd_book_and_fonts_load_only_on_demand);
    RUN_TEST(test_bundled_sarasa_is_a_reading_default_not_a_ui_override);
    RUN_TEST(test_ui_font_default_uses_system_external_and_falls_back);
    RUN_TEST(test_files_screen_assigns_reading_and_ui_fonts_independently);
    RUN_TEST(test_sd_program_validation_and_bounded_execution);
    RUN_TEST(test_inkapp_package_reads_and_mount_identity);
    RUN_TEST(test_inkapp_central_storage_identity_and_recovery);
    RUN_TEST(test_inkapp_data_policy_and_capacity);
    RUN_TEST(test_inkapp_get_session_timeout_and_removal);
    RUN_TEST(test_files_sd_program_launch_recovery_and_redraw);
    RUN_TEST(test_files_bmp_navigation_cancellation_and_redraw);
    RUN_TEST(test_files_recent_image_persists_only_successful_previews);
    RUN_TEST(test_files_jpeg_preview_navigation_and_cancel);
    RUN_TEST(test_files_jpeg_removed_sd_and_retry);
    RUN_TEST(test_files_bmp_bad_file_removed_sd_and_retry);
    RUN_TEST(test_files_simple_mode_and_multi_partition_navigation);
    RUN_TEST(test_list_scroll_at_view_edges_stays_partial_refresh);
    RUN_TEST(test_settings_group_overview_fits_without_scrolling);
    RUN_TEST(test_screen_content_tracks_viewport_origin);
    RUN_TEST(test_menu_navigation_shares_clean_interval);
    return UNITY_END();
}
