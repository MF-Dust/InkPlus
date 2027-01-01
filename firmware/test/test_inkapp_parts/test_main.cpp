#include <unity.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <cstring>
#include <string>
#include <vector>

#include "inkapp_host.h"
#include "inkapp_program.h"
#include "mount_table.h"

using namespace runtime::inkapp;
using core::Action;

namespace {

constexpr char kRoot[] = "/mnt/mmcblk0p1";

// In-memory SD backend for the host snapshot flow. It never opens a FAT stream;
// tests exercise ForegroundHost publish/verify and fsRead, not driver streams.
class Card final : public core::IVfsBackend {
public:
    static constexpr size_t kMaxNodes = 32;
    static constexpr size_t kMaxFileBytes = 2048;

    bool mounted = true;
    bool readOnly = false;
    bool failSaveWrite = false;    // Fails writeAll/writeNew without touching stored bytes.
    bool failWriteNewOnly = false; // Fails writeNew only.
    bool failAfterPublish = false; // Rename succeeded but backup cleanup failed.
    bool shortSaveWrite = false;   // Stores a truncated .sav yet reports success.
    unsigned savWrites = 0;        // Successful .sav writes.
    unsigned writeNewCalls = 0;    // writeNew attempts on .sav.
    unsigned writeAllCalls = 0;    // writeAll entries on .sav, including those reached via writeNew.
    mutable unsigned savStats = 0; // stat() calls on .sav paths.
    mutable unsigned savReadCalls = 0;
    mutable size_t savReadBytes = 0;
    mutable size_t maxSavReadLen = 0;
    unsigned mkdirCalls = 0;

    void resetIo() {
        savWrites = writeNewCalls = writeAllCalls = savStats = savReadCalls = mkdirCalls = 0;
        savReadBytes = maxSavReadLen = 0;
    }

    bool isMounted() const override { return mounted; }
    bool isReadOnly() const override { return readOnly; }

    core::VfsStat stat(const char* p) const override {
        const char* rel = relPath(p);
        if (std::strstr(rel, ".sav")) ++savStats;
        if (std::strcmp(rel, "/") == 0) return {0u, true, true, readOnly};
        const int i = find(rel);
        return i < 0 ? core::VfsStat{} : core::VfsStat{nodes_[i].size, true, nodes_[i].isDir, readOnly};
    }

    size_t readAt(const char* p, uint32_t off, uint8_t* dst, size_t len) const override {
        const char* rel = relPath(p);
        const int i = find(rel);
        size_t n = 0;
        if (i >= 0 && !nodes_[i].isDir && off < nodes_[i].size) {
            const size_t avail = nodes_[i].size - off;
            n = len < avail ? len : avail;
            std::memcpy(dst, nodes_[i].data + off, n);
        }
        if (std::strstr(rel, ".sav")) {
            ++savReadCalls;
            savReadBytes += n;
            if (len > maxSavReadLen) maxSavReadLen = len;
        }
        return n;
    }

    bool writeAll(const char* p, const uint8_t* data, size_t len) override {
        const char* rel = relPath(p);
        const bool sav = std::strstr(rel, ".sav") != nullptr;
        if (sav) ++writeAllCalls;
        if (sav && (failSaveWrite || readOnly)) return false;
        size_t stored = len;
        if (sav && shortSaveWrite && len > 8) stored = len - 7; // Simulate a short write reported as ok.
        if (stored > kMaxFileBytes) return false;
        int i = find(rel);
        if (i < 0) {
            i = alloc();
            if (i < 0) return false;
            std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", rel);
        }
        nodes_[i].used = true;
        nodes_[i].isDir = false;
        nodes_[i].size = static_cast<uint32_t>(stored);
        if (stored) std::memcpy(nodes_[i].data, data, stored);
        if (sav) ++savWrites;
        return !sav || !failAfterPublish;
    }

    bool writeNew(const char* p, const uint8_t* data, size_t len) override {
        const char* rel = relPath(p);
        if (std::strstr(rel, ".sav")) ++writeNewCalls;
        if (find(rel) >= 0) return false;
        if (std::strstr(rel, ".sav") && failWriteNewOnly) return false;
        return writeAll(rel, data, len);
    }

    core::IStreamWriter* openWriteStream(const char*) override { return nullptr; }

    bool mkdir(const char* p) override {
        ++mkdirCalls;
        const char* rel = relPath(p);
        if (find(rel) >= 0) return true;
        const int i = alloc();
        if (i < 0) return false;
        nodes_[i].used = true;
        nodes_[i].isDir = true;
        std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", rel);
        return true;
    }

    // The host snapshot flow never lists, removes, or renames.
    bool remove(const char*) override { return false; }
    bool rename(const char*, const char*) override { return false; }
    size_t listDir(const char*, core::VfsDirEntry*, size_t) const override { return 0; }
    size_t listDirStream(const char*, core::DirEntryVisitor, void*, size_t) const override { return 0; }
    core::StorageStats storageStats() const override { return {kMaxNodes * kMaxFileBytes, 0, true, readOnly}; }

    bool writeAll(const std::string& rel, const std::string& content) {
        return writeAll(rel.c_str(), reinterpret_cast<const uint8_t*>(content.data()), content.size());
    }

private:
    struct Node {
        bool used = false;
        bool isDir = false;
        uint32_t size = 0;
        char path[vfs::MountTable::kMaxPathLen]{};
        uint8_t data[kMaxFileBytes]{};
    };

    // MountTable passes backend-relative paths to writeAll and full VFS paths to writeNew.
    static const char* relPath(const char* p) {
        if (!p) return "";
        if (!std::strncmp(p, "/mnt/mmcblk0p", 12)) {
            const char* slash = std::strchr(p + 12, '/');
            if (slash) return slash;
        }
        return p;
    }

    int find(const char* p) const {
        for (size_t i = 0; i < kMaxNodes; ++i)
            if (nodes_[i].used && std::strcmp(nodes_[i].path, p) == 0) return static_cast<int>(i);
        return -1;
    }

    int alloc() const {
        for (size_t i = 0; i < kMaxNodes; ++i)
            if (!nodes_[i].used) return static_cast<int>(i);
        return -1;
    }

    Node nodes_[kMaxNodes]{};
};

Text textOf(const char* s) { return {s, static_cast<uint32_t>(std::strlen(s))}; }

FsWritePart makePart(Text path, const uint8_t* data, uint32_t size, uint32_t offset, bool final, bool replace) {
    FsWritePart part{};
    part.path = path;
    part.data = {data, size};
    part.offset = offset;
    part.final = final;
    part.replace = replace;
    return part;
}

// Small program manifest with explicit optional data grants.
std::string dataDoc(const char* format = "INKAPP 2.2", const char* id = "org.test.parts") {
    return std::string(R"({"format":")") + format + R"(","id":")" + id + R"(","name":"Parts","version":"1.0.0",)"
        R"("requires":[],"optional":["data.read","data.write"],"origins":[],"minimum":{},)" +
        R"("vars":{},"pages":{"p":["ok"]},"start":"p","on":{}})";
}

std::vector<uint8_t> pattern(size_t n, unsigned seed = 1) {
    std::vector<uint8_t> out(n);
    uint32_t x = seed * 2654435761u + 17u;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1664525u + 1013904223u;
        out[i] = static_cast<uint8_t>(x >> 24);
    }
    return out;
}

std::string ascii(size_t n, unsigned seed = 0) {
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) out += static_cast<char>('a' + ((i + seed) % 26));
    return out;
}

struct HostRun {
    vfs::MountTable& fs;
    vfs::VfsReadStream source; // Must outlive host: bindPackage borrows its path storage.
    ForegroundHost host;       // Construct host before app: app closes its host on destruction.
    Program app;
    uint32_t now;
    uint32_t seq = 0;

    HostRun(vfs::MountTable& fs_, const char* vfsPath, uint32_t id, uint32_t grant = ForegroundHost::kData,
            uint32_t nowMs = 10000)
        : fs(fs_), host(id), now(nowMs) {
        host.advance(now);
        TEST_ASSERT_TRUE(source.open(fs, vfsPath));
        const auto status = host.prepare(app, fs, source);
        TEST_ASSERT_TRUE_MESSAGE(status.ok(), "ForegroundHost::prepare failed");
        TEST_ASSERT_TRUE(app.prepared());
        TEST_ASSERT_TRUE(host.hasStorage());
        host.allowData(grant);
        TEST_ASSERT_TRUE(app.start().ok());
        TEST_ASSERT_TRUE(app.active());
    }

    ~HostRun() { app.close(); }
};

Ticket nextTicket(HostRun& s) {
    const uint32_t id = s.host.info().id;
    return {id, ++s.seq};
}

Reply finishTicket(HostRun& s, Ticket t, uint32_t budget = ForegroundHost::kReadBytes, uint32_t* steps = nullptr) {
    Reply r{};
    uint32_t used = 0;
    for (unsigned i = 0; i < 4000; ++i) {
        ++used;
        s.host.step({budget, 0});
        r = s.host.poll();
        if (r.ticket.sequence == t.sequence) break;
        r = {};
    }
    if (steps) *steps = used;
    TEST_ASSERT_EQUAL_UINT32(t.sequence, r.ticket.sequence);
    TEST_ASSERT_EQUAL_UINT32(t.session, r.ticket.session);
    s.now += 1000; // Keep every submission outside the previous 1 s rate window.
    s.host.advance(s.now);
    return r;
}

Reply okPart(HostRun& s, const char* path, const uint8_t* data, uint32_t len, uint32_t offset,
             bool final, bool replace, uint32_t expectedStagedSize) {
    const FsWritePart part = makePart(textOf(path), data, len, offset, final, replace);
    const Ticket t = nextTicket(s);
    TEST_ASSERT_TRUE(s.host.fsWritePart(t, part) == Code::kOk);
    Reply r = finishTicket(s, t);
    TEST_ASSERT_TRUE(r.code == Code::kOk);
    TEST_ASSERT_EQUAL_UINT32(expectedStagedSize, r.size);
    return r;
}

Code partCode(HostRun& s, const FsWritePart& part) {
    const Ticket t = nextTicket(s);
    const Code code = s.host.fsWritePart(t, part);
    if (code != Code::kOk) return code;
    const Reply r = finishTicket(s, t);
    TEST_ASSERT_EQUAL_UINT32(t.sequence, r.ticket.sequence);
    return r.code;
}

void expectPartCode(HostRun& s, const FsWritePart& part, Code expected) {
    TEST_ASSERT_EQUAL_UINT8(static_cast<unsigned>(expected), static_cast<unsigned>(partCode(s, part)));
}

std::vector<uint8_t> readSlice(HostRun& s, const char* path, uint32_t offset, uint32_t length,
                              uint32_t expectedBytes) {
    const Ticket t = nextTicket(s);
    const FsRead args{textOf(path), offset, length};
    TEST_ASSERT_TRUE(s.host.fsRead(t, args) == Code::kOk);
    const Reply r = finishTicket(s, t);
    TEST_ASSERT_TRUE(r.code == Code::kOk);
    TEST_ASSERT_EQUAL_UINT32(expectedBytes, r.data.size);
    if (expectedBytes) TEST_ASSERT_NOT_NULL(r.data.data);
    return std::vector<uint8_t>(r.data.data, r.data.data + r.data.size);
}

std::vector<uint8_t> readWhole(HostRun& s, const char* path, uint32_t expectedSize) {
    const Ticket t = nextTicket(s);
    TEST_ASSERT_TRUE(s.host.fsStat(t, {textOf(path)}) == Code::kOk);
    const Reply st = finishTicket(s, t);
    TEST_ASSERT_TRUE(st.code == Code::kOk);
    TEST_ASSERT_EQUAL_UINT32(expectedSize, st.size);
    std::vector<uint8_t> out;
    for (uint32_t offset = 0; offset < expectedSize; offset += 96) {
        const uint32_t n = std::min<uint32_t>(96, expectedSize - offset);
        const auto part = readSlice(s, path, offset, n, n);
        out.insert(out.end(), part.begin(), part.end());
    }
    TEST_ASSERT_EQUAL_UINT32(expectedSize, out.size());
    return out;
}

void expectReadCode(HostRun& s, const char* path, uint32_t offset, uint32_t length, Code expected) {
    const Ticket t = nextTicket(s);
    const Code submitted = s.host.fsRead(t, {textOf(path), offset, length});
    if (submitted != Code::kOk) {
        TEST_ASSERT_TRUE(submitted == expected);
        return;
    }
    TEST_ASSERT_TRUE(finishTicket(s, t).code == expected);
}

void writeTwoPart(HostRun& s, const char* path, const std::vector<uint8_t>& bytes, bool replace = true) {
    const uint32_t split = static_cast<uint32_t>(bytes.size() / 2);
    okPart(s, path, bytes.data(), split, 0, false, replace, split);
    okPart(s, path, bytes.data() + split, static_cast<uint32_t>(bytes.size()) - split, split, true, replace,
           static_cast<uint32_t>(bytes.size()));
}

void installProgram(Card& card, const char* relPath, const std::string& doc) {
    TEST_ASSERT_TRUE(card.writeAll(relPath, reinterpret_cast<const uint8_t*>(doc.data()), doc.size()));
}

void pumpProgram(HostRun& s) {
    for (unsigned i = 0; i < 8000 && s.app.pending() && s.app.active(); ++i) {
        s.host.step({ForegroundHost::kReadBytes, 0});
        s.app.tick();
        s.now += 1;
        s.host.advance(s.now);
    }
    TEST_ASSERT_TRUE(s.app.active());
    TEST_ASSERT_FALSE(s.app.pending());
}

void expectLine(const Program& app, uint8_t index, const std::string& expected) {
    char line[128];
    app.formatLine(index, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING(expected.c_str(), line);
}

void test_parts_multi_part_readback_and_reopen() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    const std::string doc = dataDoc();
    installProgram(card, "/apps/a.inkapp", doc);
    const std::vector<uint8_t> payload = pattern(150, 3);
    const std::vector<uint8_t> bigger = pattern(192, 9);

    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 101);
        TEST_ASSERT_EQUAL_UINT32(192, s.host.info().limits.dataBytes);
        TEST_ASSERT_EQUAL_UINT32(96, s.host.info().limits.responseBytes);

        okPart(s, "data:/blob", payload.data(), 96, 0, false, true, 96);
        TEST_ASSERT_EQUAL_UINT(0, card.savWrites); // Staging a non-final part never publishes.
        okPart(s, "data:/blob", payload.data() + 96, 54, 96, true, true, 150);
        TEST_ASSERT_EQUAL_UINT(1, card.savWrites);
        TEST_ASSERT_TRUE(card.writeNewCalls > 0); // Unverified slot published via writeNew.

        const auto first = readSlice(s, "data:/blob", 0, 96, 96);
        TEST_ASSERT_TRUE(first == std::vector<uint8_t>(payload.begin(), payload.begin() + 96));
        const auto tail = readSlice(s, "data:/blob", 96, 96, 54); // Read clamps to remaining bytes.
        TEST_ASSERT_TRUE(tail == std::vector<uint8_t>(payload.begin() + 96, payload.end()));
        const auto middle = readSlice(s, "data:/blob", 13, 40, 40);
        TEST_ASSERT_TRUE(middle == std::vector<uint8_t>(payload.begin() + 13, payload.begin() + 53));

        // fsRead never serves more than 96 B per call.
        expectReadCode(s, "data:/blob", 0, 97, Code::kQuota);
        expectReadCode(s, "data:/blob", 0, 192, Code::kQuota);
        expectReadCode(s, "data:/blob", 0, 0, Code::kInvalid);
        expectReadCode(s, "data:/blob", 151, 4, Code::kInvalid);
        expectReadCode(s, "data:/missing", 0, 4, Code::kNotFound);

        // Replace with a full 192 B file staged in three parts.
        okPart(s, "data:/blob", bigger.data(), 64, 0, false, true, 64);
        okPart(s, "data:/blob", bigger.data() + 64, 64, 64, false, true, 128);
        okPart(s, "data:/blob", bigger.data() + 128, 64, 128, true, true, 192);
        TEST_ASSERT_TRUE(readWhole(s, "data:/blob", 192) == bigger);
        TEST_ASSERT_FALSE(fs.isReadOnly(kRoot)); // No leftover write-policy override on a writable mount.
    }

    {
        HostRun reopened(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 102, ForegroundHost::kDataRead);
        TEST_ASSERT_TRUE(readWhole(reopened, "data:/blob", 192) == bigger);
        expectReadCode(reopened, "data:/blob", 0, 97, Code::kQuota);
    }
}

void test_parts_sizes_offsets_and_matching() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    installProgram(card, "/apps/a.inkapp", dataDoc());
    const auto firstBytes = pattern(40, 11);
    const auto tailBytes = pattern(20, 12);

    HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 201);

    expectPartCode(s, makePart(textOf("data:/f"), firstBytes.data(), 0, 0, false, true), Code::kInvalid);
    expectPartCode(s, makePart(textOf("data:/f"), firstBytes.data(), 97, 0, false, true), Code::kQuota);
    // Non-zero first offset without active staging is invalid.
    expectPartCode(s, makePart(textOf("data:/f"), firstBytes.data(), 10, 10, false, true), Code::kInvalid);

    okPart(s, "data:/f", firstBytes.data(), 40, 0, false, true, 40);
    // Continuations must match offset, name and replace policy.
    for (const uint32_t badOffset : {30u, 41u, 80u}) {
        expectPartCode(s, makePart(textOf("data:/f"), tailBytes.data(), 20, badOffset, true, true), Code::kInvalid);
    }
    expectPartCode(s, makePart(textOf("data:/other"), tailBytes.data(), 20, 40, true, true), Code::kInvalid);
    expectPartCode(s, makePart(textOf("data:/f"), tailBytes.data(), 20, 40, true, false), Code::kInvalid);

    // Rejected continuations neither published nor destroyed the matching staging.
    okPart(s, "data:/f", tailBytes.data(), 20, 40, true, true, 60);
    std::vector<uint8_t> combined = firstBytes;
    combined.insert(combined.end(), tailBytes.begin(), tailBytes.end());
    TEST_ASSERT_TRUE(readWhole(s, "data:/f", 60) == combined);

    // Once published, staging is consumed and offset 0 resets or starts a new sequence.
    expectPartCode(s, makePart(textOf("data:/f"), tailBytes.data(), 20, 60, true, true), Code::kInvalid);
    const std::vector<uint8_t> oldStaged(50, static_cast<uint8_t>('X'));
    const std::vector<uint8_t> newHead(30, static_cast<uint8_t>('Y'));
    const std::vector<uint8_t> newTail(10, static_cast<uint8_t>('Z'));
    okPart(s, "data:/f", oldStaged.data(), 50, 0, false, true, 50);
    okPart(s, "data:/f", newHead.data(), 30, 0, false, true, 30); // Offset 0 restarts and drops old staging.
    okPart(s, "data:/f", newTail.data(), 10, 30, true, true, 40);
    std::vector<uint8_t> restarted = newHead;
    restarted.insert(restarted.end(), newTail.begin(), newTail.end());
    TEST_ASSERT_TRUE(readWhole(s, "data:/f", 40) == restarted);
}

void test_parts_quota_192_and_total_archive_quota() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    installProgram(card, "/apps/a.inkapp", dataDoc());
    const auto p96 = pattern(96, 21);
    const auto p64 = pattern(64, 22);

    HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 301);

    // A non-final part may not end at the 192 B installation ceiling.
    okPart(s, "data:/big", p96.data(), 96, 0, false, true, 96);
    expectPartCode(s, makePart(textOf("data:/big"), p96.data(), 96, 96, false, true), Code::kQuota);
    okPart(s, "data:/big", p96.data(), 96, 96, true, true, 192); // Final part completes 192 B.

    // More than 192 B cumulative staged bytes is quota-rejected before publishing.
    okPart(s, "data:/big2", p96.data(), 96, 0, false, true, 96);
    okPart(s, "data:/big2", p64.data(), 64, 96, false, true, 160);
    expectPartCode(s, makePart(textOf("data:/big2"), p64.data(), 40, 160, true, true), Code::kQuota);
    expectReadCode(s, "data:/big2", 0, 10, Code::kNotFound); // Never partially published.
    TEST_ASSERT_TRUE(readWhole(s, "data:/big", 192).size() == 192);

    // Total persisted content across logical files of one installation is also bounded by 192 B.
    installProgram(card, "/apps/qfiles.inkapp", dataDoc());
    HostRun multi(fs, "/mnt/mmcblk0p1/apps/qfiles.inkapp", 302);
    const auto f80 = pattern(80, 31);
    const auto f40 = pattern(40, 32);
    okPart(multi, "data:/a", f80.data(), 80, 0, true, true, 80);
    okPart(multi, "data:/b", f80.data(), 80, 0, true, true, 80); // 160 B across two files.
    expectPartCode(multi, makePart(textOf("data:/c"), f40.data(), 40, 0, true, true), Code::kQuota);
    TEST_ASSERT_TRUE(readWhole(multi, "data:/a", 80) == f80);
    TEST_ASSERT_TRUE(readWhole(multi, "data:/b", 80) == f80);
    expectReadCode(multi, "data:/c", 0, 40, Code::kNotFound);
}

void test_parts_replace_policy() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    installProgram(card, "/apps/a.inkapp", dataDoc());
    const auto a = pattern(100, 41);
    const auto b = pattern(100, 42);

    HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 401);
    writeTwoPart(s, "data:/doc", a, true);

    // replace=false on an existing logical name fails at publish and keeps A.
    okPart(s, "data:/doc", b.data(), 60, 0, false, false, 60);
    expectPartCode(s, makePart(textOf("data:/doc"), b.data() + 60, 40, 60, true, false), Code::kExists);
    TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 100) == a);

    // replace=false on a fresh name publishes normally.
    const auto c = pattern(90, 43);
    okPart(s, "data:/new", c.data(), 50, 0, false, false, 50);
    okPart(s, "data:/new", c.data() + 50, 40, 50, true, false, 90);
    TEST_ASSERT_TRUE(readWhole(s, "data:/new", 90) == c);

    // Shrinking via replace=true leaves no stale tail.
    const auto small = pattern(37, 44);
    writeTwoPart(s, "data:/doc", small, true);
    TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 37) == small);
}

void test_parts_authorization_tickets_paths_and_version_gate() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    installProgram(card, "/apps/a.inkapp", dataDoc());
    installProgram(card, "/apps/v20.inkapp", dataDoc("INKAPP 2.0"));
    installProgram(card, "/apps/v21.inkapp", dataDoc("INKAPP 2.1"));
    const auto bytes = pattern(20, 51);
    const Text file = textOf("data:/auth");

    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 501, 0);
        const FsWritePart part = makePart(file, bytes.data(), 20, 0, true, true);
        TEST_ASSERT_TRUE(s.host.fsWritePart(nextTicket(s), part) == Code::kDenied);

        s.host.allowData(ForegroundHost::kDataWrite); // Write does not imply read.
        const Ticket writeTicket = nextTicket(s);
        TEST_ASSERT_TRUE(s.host.fsWritePart(writeTicket, part) == Code::kOk);
        TEST_ASSERT_TRUE(finishTicket(s, writeTicket).code == Code::kOk);
        TEST_ASSERT_TRUE(s.host.fsRead(nextTicket(s), {file, 0, 20}) == Code::kDenied);

        s.host.allowData(ForegroundHost::kDataRead);
        TEST_ASSERT_EQUAL_UINT32(20, readWhole(s, "data:/auth", 20).size());

        // Ticket checks: foreign session, zero sequence, and reused sequence are stale.
        FsWritePart fresh = makePart(textOf("data:/other"), bytes.data(), 20, 0, true, true);
        const uint32_t sessionId = s.host.info().id;
        TEST_ASSERT_TRUE(s.host.fsWritePart({sessionId + 1, nextTicket(s).sequence + 100}, fresh) == Code::kStale);
        TEST_ASSERT_TRUE(s.host.fsWritePart({sessionId, 0}, fresh) == Code::kStale);
        TEST_ASSERT_TRUE(s.host.fsWritePart({sessionId, writeTicket.sequence}, fresh) == Code::kStale);

        for (const char* badPath : {"pkg:/x", "user:/x"}) {
            expectPartCode(s, makePart(textOf(badPath), bytes.data(), 20, 0, true, true), Code::kDenied);
        }
        for (const char* badPath : {"data:/", "data:/a/b", "data:/a.", "data:/ x", "data:/a:b", "data:/.."}) {
            expectPartCode(s, makePart(textOf(badPath), bytes.data(), 20, 0, true, true), Code::kInvalid);
        }
        FsWritePart nullData = makePart(file, nullptr, 5, 0, true, true);
        expectPartCode(s, nullData, Code::kInvalid);

        s.app.close();
        TEST_ASSERT_TRUE(s.host.fsWritePart(nextTicket(s), part) != Code::kOk);
    }

    for (const char* path : {"/mnt/mmcblk0p1/apps/v20.inkapp", "/mnt/mmcblk0p1/apps/v21.inkapp"}) {
        HostRun s(fs, path, 510);
        TEST_ASSERT_EQUAL_UINT32(96, s.host.info().limits.dataBytes);
        const FsWritePart part = makePart(file, bytes.data(), 20, 0, true, true);
        TEST_ASSERT_TRUE(s.host.fsWritePart(nextTicket(s), part) == Code::kUnsupported);
        // Legacy fs.write and 96 B archive behavior remain intact.
        const Ticket t = nextTicket(s);
        TEST_ASSERT_TRUE(s.host.fsWrite(t, {file, {bytes.data(), 20}, true}) == Code::kOk);
        TEST_ASSERT_TRUE(finishTicket(s, t).code == Code::kOk);
        TEST_ASSERT_TRUE(readWhole(s, "data:/auth", 20) == std::vector<uint8_t>(bytes.begin(), bytes.begin() + 20));
    }
}

// Recording IHost for interpreter -> host marshalling and preflight tests.
struct RecordingHost final : IHost {
    runtime::inkapp::Session session{17, 0xff, {Program::kMaxBytes, static_cast<uint32_t>(sizeof(Program)), 16, 4, 32, 2,
                               239, 239, 512, 192, 10000}};
    Ticket last{};
    Code accept = Code::kOk;
    Reply reply{};
    unsigned calls = 0, partCalls = 0;
    std::string partPath, partData;
    uint32_t partOffset = 0;
    bool partFinal = false, partReplace = false;

    runtime::inkapp::Session info() const override { return session; }
    Code submit(Ticket t, Code code) {
        TEST_ASSERT_EQUAL_UINT32(session.id, t.session);
        ++calls;
        last = t;
        reply = {};
        if (code == Code::kOk) {
            reply.ticket = t;
            reply.code = code;
        }
        return code;
    }
    Code fsStat(Ticket t, const FsStat&) override { return submit(t, accept); }
    Code fsList(Ticket t, const FsList&) override { return submit(t, accept); }
    Code fsRead(Ticket t, const FsRead&) override { return submit(t, accept); }
    Code fsWrite(Ticket t, const FsWrite&) override { return submit(t, accept); }
    Code fsMkdir(Ticket t, const FsMkdir&) override { return submit(t, accept); }
    Code fsMove(Ticket t, const FsMove&) override { return submit(t, accept); }
    Code fsRemove(Ticket t, const FsRemove&) override { return submit(t, accept); }
    Code httpRequest(Ticket t, const HttpRequest&) override { return submit(t, accept); }
    Code timerAfter(Ticket t, const TimerAfter&) override { return submit(t, accept); }
    Code fsWritePart(Ticket t, const FsWritePart& w) override {
        ++partCalls;
        partPath.assign(w.path.data ? w.path.data : "", w.path.size);
        partData.assign(w.data.data ? reinterpret_cast<const char*>(w.data.data) : "", w.data.size);
        partOffset = w.offset;
        partFinal = w.final;
        partReplace = w.replace;
        const Code code = submit(t, accept);
        reply.size = w.offset + w.data.size;
        return code;
    }
    Reply poll() override { Reply out = reply; reply = {}; return out; }
    Code cancel(Ticket) override { return Code::kStale; }
    void close() override {}
};

struct Source : core::IReadStream {
    explicit Source(const std::string& s) : bytes(s) {}
    uint32_t size() const override { return static_cast<uint32_t>(bytes.size()); }
    size_t readAt(uint32_t offset, uint8_t* dst, size_t len) const override {
        if (offset >= bytes.size()) return 0;
        const size_t n = std::min<size_t>(len, bytes.size() - offset);
        std::memcpy(dst, bytes.data() + offset, n);
        return n;
    }
    const std::string& bytes;
};

std::string writePartDoc(const std::string& opJson, const char* format = "INKAPP 2.2",
                         const char* optionalCaps = R"(["data.write"])",
                         const std::string& vars = R"({"msg":"ready"})") {
    return std::string(R"({"format":")") + format + R"(","id":"org.test.parts","name":"P","version":"1.0.0",)"
        R"("requires":[],"optional":)" + optionalCaps + R"(,"origins":[],"minimum":{},"vars":)" + vars +
        R"(,"pages":{"p":["{msg}"]},"start":"p","on":{"next":[)" + opJson +
        R"(],"done:w":[{"op":"set","var":"msg","value":"done"}],"fail:w":[{"op":"set","var":"msg","value":"$reply.code"}]}})";
}

void test_parts_program_preflight_and_marshalling() {
    const std::string validOp = R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":"abc","offset":0,"final":true,"replace":true}})";

    RecordingHost host;
    Program p;
    const auto loadsOk = [&](const std::string& doc) {
        TEST_ASSERT_TRUE(p.prepare(Source(doc), &host, host.session.grants).ok());
        TEST_ASSERT_TRUE(p.prepared());
        p.close();
    };
    const auto loadsBad = [&](const std::string& doc) {
        TEST_ASSERT_FALSE(p.prepare(Source(doc), &host, host.session.grants).ok());
        TEST_ASSERT_FALSE(p.prepared() || p.active() || p.pending());
    };

    loadsOk(writePartDoc(validOp));
    TEST_ASSERT_EQUAL_UINT(0, host.calls);
    loadsBad(writePartDoc(validOp, "INKAPP 2.0"));
    loadsBad(writePartDoc(validOp, "INKAPP 2.1"));
    loadsBad(writePartDoc(validOp, "INKAPP 2.2", "[]"));
    loadsBad(writePartDoc(validOp, "INKAPP 2.2", R"(["data.read"])"));

    const char* badOps[] = {
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":"abc","offset":0,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":"abc","offset":0,"final":true,"replace":true,"extra":1}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":"abc","offset":-1,"final":true,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":"abc","offset":"0","final":true,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":"abc","offset":0,"final":1,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":"abc","offset":0,"final":true,"replace":0}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":12,"offset":0,"final":true,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a","data":"","offset":0,"final":true,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"pkg:/a","data":"abc","offset":0,"final":true,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"user:/a","data":"abc","offset":0,"final":true,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/sub/a","data":"abc","offset":0,"final":true,"replace":true}})",
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/a.","data":"abc","offset":0,"final":true,"replace":true}})",
    };
    for (const char* bad : badOps) loadsBad(writePartDoc(bad));
    TEST_ASSERT_EQUAL_UINT(0, host.partCalls);

    // Dynamic argument values reach fsWritePart in the declared field order/types.
    const std::string dynOp =
        R"({"op":"fs.writePart","as":"w","args":{"path":"data:/dyn","data":"$part","offset":"$off","final":"$fin","replace":"$rep"}})";
    const auto dynDoc = writePartDoc(dynOp, "INKAPP 2.2", R"(["data.write"])",
                                     R"({"msg":"ready","part":"chunk-data","off":37,"fin":true,"rep":false})");
    host.session.grants = ForegroundHost::kDataWrite;
    ++host.session.id;
    TEST_ASSERT_TRUE(p.load(Source(dynDoc), &host).ok());
    TEST_ASSERT_TRUE(p.handle(Action::kNext) == Program::Effect::kNone);
    TEST_ASSERT_EQUAL_UINT(1, host.partCalls);
    TEST_ASSERT_EQUAL_STRING("data:/dyn", host.partPath.c_str());
    TEST_ASSERT_EQUAL_STRING("chunk-data", host.partData.c_str());
    TEST_ASSERT_EQUAL_UINT32(37, host.partOffset);
    TEST_ASSERT_TRUE(host.partFinal);
    TEST_ASSERT_FALSE(host.partReplace);
    TEST_ASSERT_TRUE(p.tick() == Program::Effect::kRedraw);
    expectLine(p, 0, "done");
    p.close();

    // Declared but ungranted data.write is rejected by the interpreter without calling host.
    host.session.grants = ForegroundHost::kDataRead;
    ++host.session.id;
    const unsigned beforeCalls = host.partCalls;
    TEST_ASSERT_TRUE(p.load(Source(writePartDoc(validOp)), &host).ok());
    p.handle(Action::kNext);
    TEST_ASSERT_TRUE(p.tick() == Program::Effect::kRedraw);
    expectLine(p, 0, "denied");
    TEST_ASSERT_EQUAL_UINT(beforeCalls, host.partCalls);
    p.close();
}

void test_parts_program_end_to_end_write_read_and_reopen() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    const std::string s1 = ascii(96, 0);
    const std::string s2 = ascii(44, 7);

    const std::string doc = std::string(
        R"json({"format":"INKAPP 2.2","id":"org.test.parts","name":"Parts","version":"1.0.0",)json"
        R"json("requires":[],"optional":["data.read","data.write"],"origins":[],"minimum":{"dataBytes":192},)json"
        R"json("vars":{"msg":"idle","v1":"","v2":""},"pages":{"p":["{msg}","{v1}","{v2}"]},"start":"p","on":{)json"
        R"json("next":[{"op":"fs.writePart","as":"w","args":{"path":"data:/doc","data":")json" + s1 +
        R"json(","offset":0,"final":false,"replace":true}}],)json"
        R"json("done:w":[{"op":"fs.writePart","as":"x","args":{"path":"data:/doc","data":")json" + s2 +
        R"json(","offset":96,"final":true,"replace":true}}],)json"
        R"json("fail:w":[{"op":"set","var":"msg","value":"$reply.code"}],"fail:x":[{"op":"set","var":"msg","value":"$reply.code"}],)json"
        R"json("done:x":[{"op":"set","var":"msg","value":"written"}],)json"
        R"json("ok":[{"op":"fs.read","as":"r","args":{"path":"data:/doc","offset":0,"length":96}}],)json"
        R"json("done:r":[{"op":"utf8","var":"v1","value":"$reply.data"},{"op":"fs.read","as":"s","args":{"path":"data:/doc","offset":96,"length":96}}],)json"
        R"json("done:s":[{"op":"utf8","var":"v2","value":"$reply.data"},{"op":"set","var":"msg","value":"read"}],)json"
        R"json("fail:r":[{"op":"set","var":"msg","value":"$reply.code"}],"fail:s":[{"op":"set","var":"msg","value":"$reply.code"}]}})json");
    installProgram(card, "/apps/e2e.inkapp", doc);

    // Without user data grants the program fails cleanly on fail:w.
    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/e2e.inkapp", 601, 0);
        s.app.handle(Action::kNext);
        pumpProgram(s);
        expectLine(s.app, 0, "denied");
        TEST_ASSERT_EQUAL_UINT(0, card.savWrites);
    }

    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/e2e.inkapp", 602);
        TEST_ASSERT_EQUAL_UINT32(192, s.host.info().limits.dataBytes);
        s.app.handle(Action::kNext);
        pumpProgram(s);
        expectLine(s.app, 0, "written");

        s.app.handle(Action::kConfirm);
        pumpProgram(s);
        expectLine(s.app, 0, "read");
        expectLine(s.app, 1, s1);
        expectLine(s.app, 2, s2);
    }

    // Reopen a brand-new run and only run the fs.read chain: reads >96 B persisted data in <=96 B reads.
    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/e2e.inkapp", 603, ForegroundHost::kDataRead);
        s.app.handle(Action::kConfirm);
        pumpProgram(s);
        expectLine(s.app, 0, "read");
        expectLine(s.app, 1, s1);
        expectLine(s.app, 2, s2);
    }

    // Runtime empty dynamic part from a program fails through fail handler with invalid, not partial write.
    const auto badDoc = std::string(
        R"json({"format":"INKAPP 2.2","id":"org.test.parts","name":"P","version":"1.0.0",)json"
        R"json("requires":[],"optional":["data.write"],"origins":[],"minimum":{},"vars":{"msg":"r","part":""},)json"
        R"json("pages":{"p":["{msg}"]},"start":"p","on":{"next":[{"op":"fs.writePart","as":"w","args":)json"
        R"json({"path":"data:/doc","data":"$part","offset":0,"final":true,"replace":true}}],"done:w":[{"op":"set","var":"msg","value":"ok"}],)json"
        R"json("fail:w":[{"op":"set","var":"msg","value":"$reply.code"}]}})json");
    installProgram(card, "/apps/empty.inkapp", badDoc);
    HostRun s(fs, "/mnt/mmcblk0p1/apps/empty.inkapp", 604, ForegroundHost::kDataWrite);
    s.app.handle(Action::kNext);
    pumpProgram(s);
    expectLine(s.app, 0, "invalid");
}

void test_shipped_notes_reads_across_the_write_boundary() {
    std::ifstream input("../examples/inkapp-v2/notes.inkapp", std::ios::binary);
    const std::string doc{std::istreambuf_iterator<char>(input), {}};
    TEST_ASSERT_FALSE(doc.empty());
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    installProgram(card, "/apps/notes.inkapp", doc);
    const char* path = "/mnt/mmcblk0p1/apps/notes.inkapp";
    {
        HostRun run(fs, path, 610);
        pumpProgram(run);
        expectLine(run.app, 3, "S:0");
        run.app.handle(Action::kConfirm);
        pumpProgram(run);
        expectLine(run.app, 3, "S:Saved");
    }
    HostRun reopened(fs, path, 611);
    pumpProgram(reopened);
    const std::string text = "The quick brown fox jumps over the lazy dog. Pack my box with five dozen "
                             "liquor jugs. 0123456789 abcdefghij KLMNOPQRSTUV";
    TEST_ASSERT_EQUAL_UINT(120, text.size());
    for (unsigned i = 0; i < 3; ++i) expectLine(reopened.app, i, text.substr(40 * i, 40));
    expectLine(reopened.app, 3, "S:120");
    TEST_ASSERT_EQUAL_UINT(1, card.savWrites);
}

void test_parts_identity_and_format_isolation() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    const std::string docA = dataDoc("INKAPP 2.2", "org.test.parts");
    const std::string docOtherId = dataDoc("INKAPP 2.2", "org.test.other");
    std::string docNextVersion = docA;
    docNextVersion.replace(docNextVersion.find("\"1.0.0\""), 7, "\"1.0.1\"");
    const auto payload = pattern(130, 71);

    installProgram(card, "/apps/a.inkapp", docA);
    installProgram(card, "/apps/b.inkapp", docA);
    {
        HostRun a(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 701);
        writeTwoPart(a, "data:/shared", payload, true);
    }
    {
        HostRun b(fs, "/mnt/mmcblk0p1/apps/b.inkapp", 702); // Same bytes, different partition path.
        expectReadCode(b, "data:/shared", 0, 96, Code::kNotFound);
        writeTwoPart(b, "data:/shared", pattern(20, 72), true);
        TEST_ASSERT_EQUAL_UINT32(20, readWhole(b, "data:/shared", 20).size());
    }
    installProgram(card, "/apps/a.inkapp", docOtherId); // Self-reported id does not inherit identity.
    {
        HostRun other(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 703);
        expectReadCode(other, "data:/shared", 0, 96, Code::kNotFound);
    }
    installProgram(card, "/apps/a.inkapp", docNextVersion); // Raw byte change is a new installation.
    {
        HostRun nextVer(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 704);
        expectReadCode(nextVer, "data:/shared", 0, 96, Code::kNotFound);
    }
    installProgram(card, "/apps/a.inkapp", docA); // Original identity still finds its own archive.
    {
        HostRun a(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 705);
        TEST_ASSERT_TRUE(readWhole(a, "data:/shared", 130) == payload);
    }

    // Format change at the same path is a new installation and never migrates 2.0 data.
    const std::string doc20 = dataDoc("INKAPP 2.0", "org.test.parts");
    const auto legacy = pattern(60, 75);
    installProgram(card, "/apps/fmt.inkapp", doc20);
    {
        HostRun v20(fs, "/mnt/mmcblk0p1/apps/fmt.inkapp", 706);
        const Ticket t = nextTicket(v20);
        TEST_ASSERT_TRUE(v20.host.fsWrite(t, {textOf("data:/legacy"), {legacy.data(), 60}, true}) == Code::kOk);
        TEST_ASSERT_TRUE(finishTicket(v20, t).code == Code::kOk);
        TEST_ASSERT_TRUE(readWhole(v20, "data:/legacy", 60) == legacy);
    }
    installProgram(card, "/apps/fmt.inkapp", docA); // Only format/raw bytes differ from doc20 at same path/id.
    {
        HostRun v22(fs, "/mnt/mmcblk0p1/apps/fmt.inkapp", 707);
        TEST_ASSERT_EQUAL_UINT32(192, v22.host.info().limits.dataBytes);
        expectReadCode(v22, "data:/legacy", 0, 96, Code::kNotFound);
    }
    installProgram(card, "/apps/fmt.inkapp", doc20);
    {
        HostRun v20(fs, "/mnt/mmcblk0p1/apps/fmt.inkapp", 708);
        TEST_ASSERT_EQUAL_UINT32(96, v20.host.info().limits.dataBytes);
        TEST_ASSERT_TRUE(readWhole(v20, "data:/legacy", 60) == legacy);
    }
}

void test_parts_cancel_timeout_busy_and_close_discard_staging() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    installProgram(card, "/apps/a.inkapp", dataDoc());
    const auto base = pattern(80, 81);
    const auto chunk = pattern(40, 82);

    HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 801);
    writeTwoPart(s, "data:/doc", base, true);
    const unsigned committedWrites = card.savWrites;

    // Cancel an in-flight part of a staged chain: poll reports cancelled, staging is discarded.
    okPart(s, "data:/doc", chunk.data(), 40, 0, false, true, 40);
    const FsWritePart second = makePart(textOf("data:/doc"), chunk.data(), 40, 40, false, true);
    const Ticket t2 = nextTicket(s);
    TEST_ASSERT_TRUE(s.host.fsWritePart(t2, second) == Code::kOk);
    TEST_ASSERT_TRUE(s.host.cancel(t2) == Code::kOk);
    const Reply cancelled = s.host.poll();
    TEST_ASSERT_EQUAL_UINT32(t2.sequence, cancelled.ticket.sequence);
    TEST_ASSERT_TRUE(cancelled.code == Code::kCancelled);
    TEST_ASSERT_TRUE(s.host.cancel(t2) == Code::kStale);
    expectPartCode(s, makePart(textOf("data:/doc"), chunk.data(), 40, 40, true, true), Code::kInvalid);
    TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 80) == base);
    TEST_ASSERT_EQUAL_UINT(committedWrites, card.savWrites);

    // Staged sequence deadline: a continuation after kMaxDelayMs since offset 0 times out.
    const uint32_t firstDeadlineStart = s.now;
    okPart(s, "data:/doc", chunk.data(), 40, 0, false, true, 40);
    s.now = firstDeadlineStart + ForegroundHost::kMaxDelayMs + 1;
    s.host.advance(s.now);
    expectPartCode(s, makePart(textOf("data:/doc"), chunk.data(), 40, 40, true, true), Code::kTimeout);

    // In-flight part timeout after expiry of the sequence deadline: old data survives.
    const uint32_t stagedStart = s.now;
    okPart(s, "data:/doc", chunk.data(), 40, 0, false, true, 40);
    const Ticket t3 = nextTicket(s);
    TEST_ASSERT_TRUE(s.host.fsWritePart(t3, makePart(textOf("data:/doc"), chunk.data(), 40, 40, true, true)) == Code::kOk);
    s.now = stagedStart + ForegroundHost::kMaxDelayMs + 1;
    s.host.advance(s.now);
    TEST_ASSERT_TRUE(finishTicket(s, t3).code == Code::kTimeout);
    TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 80) == base);
    TEST_ASSERT_EQUAL_UINT(committedWrites, card.savWrites);

    // While another file op is in flight, fsWritePart is busy; an accepted other archive op discards staging.
    okPart(s, "data:/doc", chunk.data(), 40, 0, false, true, 40);
    const Ticket readTicket = nextTicket(s);
    TEST_ASSERT_TRUE(s.host.fsRead(readTicket, {textOf("data:/doc"), 0, 40}) == Code::kOk);
    TEST_ASSERT_TRUE(s.host.fsWritePart(nextTicket(s), makePart(textOf("data:/doc"), chunk.data(), 40, 40, false, true)) == Code::kBusy);
    TEST_ASSERT_TRUE(finishTicket(s, readTicket).code == Code::kOk);
    expectPartCode(s, makePart(textOf("data:/doc"), chunk.data(), 40, 40, true, true), Code::kInvalid);
    TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 80) == base);
    TEST_ASSERT_EQUAL_UINT(committedWrites, card.savWrites);

    // Closing / exiting mid-staging never publishes partial bytes.
    okPart(s, "data:/doc", chunk.data(), 40, 0, false, true, 40);
    TEST_ASSERT_TRUE(s.app.handle(Action::kBack) == Program::Effect::kExit);
    TEST_ASSERT_FALSE(s.app.active());
    TEST_ASSERT_EQUAL_UINT32(0, s.host.info().id);
    TEST_ASSERT_EQUAL_UINT(committedWrites, card.savWrites);

    HostRun fresh(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 802);
    TEST_ASSERT_TRUE(readWhole(fresh, "data:/doc", 80) == base);
}

void test_parts_card_removal_and_swap() {
    Card card1, card2;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card1));
    const std::string doc = dataDoc();
    installProgram(card1, "/apps/a.inkapp", doc);
    installProgram(card2, "/apps/a.inkapp", doc);
    const auto base = pattern(80, 91);
    const auto extra = pattern(40, 92);

    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 901);
        writeTwoPart(s, "data:/doc", base, true);
        const unsigned writesBefore = card1.savWrites;

        okPart(s, "data:/doc", extra.data(), 30, 0, false, true, 30);
        const Ticket t = nextTicket(s);
        TEST_ASSERT_TRUE(s.host.fsWritePart(t, makePart(textOf("data:/doc"), extra.data(), 40, 30, true, true)) == Code::kOk);
        TEST_ASSERT_TRUE(fs.unmount(kRoot)); // Remove card mid-publish before FAT commit step.
        s.host.step({ForegroundHost::kReadBytes, 0});
        const Reply removed = s.host.poll();
        TEST_ASSERT_EQUAL_UINT32(t.sequence, removed.ticket.sequence);
        TEST_ASSERT_TRUE(removed.code == Code::kRemoved);
        TEST_ASSERT_EQUAL_UINT(writesBefore, card1.savWrites);

        // Remounting card1 creates a new generation: the old session must never resume or write.
        TEST_ASSERT_TRUE(fs.mount(kRoot, &card1));
        TEST_ASSERT_FALSE(s.host.current());
        TEST_ASSERT_TRUE(s.host.fsWritePart(nextTicket(s), makePart(textOf("data:/doc"), extra.data(), 40, 0, true, true)) == Code::kRemoved);
    }

    {
        HostRun fresh(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 902);
        TEST_ASSERT_TRUE(readWhole(fresh, "data:/doc", 80) == base); // Old committed slot intact.
    }

    // Swap in a different physical card at the same partition number.
    TEST_ASSERT_TRUE(fs.unmount(kRoot));
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card2));
    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 903);
        TEST_ASSERT_TRUE(s.host.current());
        expectReadCode(s, "data:/doc", 0, 96, Code::kNotFound); // card1 staging never reached card2.
        writeTwoPart(s, "data:/doc", extra, true);
        TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 40) == extra);
    }

    TEST_ASSERT_TRUE(fs.unmount(kRoot));
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card1));
    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 904);
        TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 80) == base); // card2 writes never touched card1.
    }
}

void test_parts_publish_failures_preserve_last_valid_data() {
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    installProgram(card, "/apps/a.inkapp", dataDoc());
    const auto a = pattern(120, 101);
    const auto b = pattern(150, 102);
    const auto c = pattern(140, 103);

    {
        HostRun s(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 1001);
        writeTwoPart(s, "data:/doc", a, true);
        const auto prevBytes = pattern(110, 104);
        writeTwoPart(s, "data:/doc", prevBytes, true); // Both slots hold valid snapshots; prevBytes is newest.
        TEST_ASSERT_EQUAL_UINT(2, card.savWrites);
        const auto committed = readWhole(s, "data:/doc", 110);
        TEST_ASSERT_TRUE(committed == prevBytes);

        // Failing verified-slot writeAll reports uncertain and keeps the last valid snapshot.
        card.failSaveWrite = true;
        okPart(s, "data:/doc", b.data(), 75, 0, false, true, 75);
        expectPartCode(s, makePart(textOf("data:/doc"), b.data() + 75, 75, 75, true, true), Code::kUncertain);
        card.failSaveWrite = false;
        TEST_ASSERT_EQUAL_UINT(2, card.savWrites); // Failed writes never committed.
        TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 110) == prevBytes);

        // Read-only SD policy at publish time reports read_only, leaves A readable, and recovers next write.
        card.readOnly = true;
        okPart(s, "data:/doc", c.data(), 70, 0, false, true, 70);
        expectPartCode(s, makePart(textOf("data:/doc"), c.data() + 70, 70, 70, true, true), Code::kReadOnly);
        card.readOnly = false;
        fs.setReadOnly(kRoot, false); // Clear the forceReadOnly restore flag of ScopedSdWrite.
        TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 110) == prevBytes);

        // A failed commit can leave the complete new bytes visible. The host must
        // neither replay the write nor convert an uncertain sync into success.
        card.failAfterPublish = true;
        const unsigned before = card.savWrites;
        okPart(s, "data:/doc", c.data(), 70, 0, false, true, 70);
        expectPartCode(s, makePart(textOf("data:/doc"), c.data() + 70, 70, 70, true, true), Code::kUncertain);
        card.failAfterPublish = false;
        TEST_ASSERT_EQUAL_UINT(before + 1, card.savWrites);
        TEST_ASSERT_TRUE(readWhole(s, "data:/doc", c.size()) == c);

        // A later healthy multi-part publish succeeds and reads back, also after reopen.
        writeTwoPart(s, "data:/doc", b, true);
        TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 150) == b);
    }

    // On a fresh installation (both .sav slots absent) writeNew is used and its failure preserves nothing partial.
    installProgram(card, "/apps/newinst.inkapp", dataDoc());
    {
        HostRun fresh(fs, "/mnt/mmcblk0p1/apps/newinst.inkapp", 1003);
        const unsigned writesBefore = card.savWrites;
        const unsigned newCallsBefore = card.writeNewCalls;
        card.failWriteNewOnly = true;
        okPart(fresh, "data:/doc", b.data(), 75, 0, false, true, 75);
        expectPartCode(fresh, makePart(textOf("data:/doc"), b.data() + 75, 75, 75, true, true), Code::kUncertain);
        card.failWriteNewOnly = false;
        TEST_ASSERT_TRUE(card.writeNewCalls > newCallsBefore);
        TEST_ASSERT_EQUAL_UINT(writesBefore, card.savWrites);
        expectReadCode(fresh, "data:/doc", 0, 10, Code::kNotFound);

        // Retry after failure succeeds on the healthy writeNew slot.
        writeTwoPart(fresh, "data:/doc", c, true);
        TEST_ASSERT_TRUE(readWhole(fresh, "data:/doc", 140) == c);
    }

    {
        HostRun reopened(fs, "/mnt/mmcblk0p1/apps/a.inkapp", 1004, ForegroundHost::kDataRead);
        TEST_ASSERT_TRUE(readWhole(reopened, "data:/doc", 150) == b);
    }

    // Short writes reported as success are caught by the read-back verification, never accepted as ok.
    Card shortCard;
    vfs::MountTable fs2;
    TEST_ASSERT_TRUE(fs2.mount(kRoot, &shortCard));
    installProgram(shortCard, "/apps/a.inkapp", dataDoc());
    {
        HostRun s(fs2, "/mnt/mmcblk0p1/apps/a.inkapp", 1003);
        writeTwoPart(s, "data:/doc", a, true);
        shortCard.shortSaveWrite = true;
        okPart(s, "data:/doc", c.data(), 70, 0, false, true, 70);
        expectPartCode(s, makePart(textOf("data:/doc"), c.data() + 70, 70, 70, true, true), Code::kUncertain);
        shortCard.shortSaveWrite = false;
        // Target slot was left truncated, but the other valid slot still holds the last complete A.
        TEST_ASSERT_TRUE(readWhole(s, "data:/doc", a.size()) == a);
    }
}

void test_parts_snapshot_io_budget_and_no_replay() {
    static_assert(ForegroundHost::kReadBytes == 96);
    constexpr char path[] = "/mnt/mmcblk0p1/apps/a.inkapp";
    constexpr unsigned identity = 992, record = 232, total = identity + record;
    constexpr unsigned reads = (total + 95) / 96;
    static_assert(reads == 13); // Separating the identity and record needs 14 reads.
    auto doc = dataDoc();
    doc.resize(identity - sizeof(path), ' ');
    Card card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount(kRoot, &card));
    installProgram(card, "/apps/a.inkapp", doc);
    HostRun s(fs, path, 1101);
    const auto a = pattern(120, 1), b = pattern(120, 2);
    auto save = [&](const std::vector<uint8_t>& data, unsigned existing, bool changed, Code expected) {
        card.resetIo();
        const Ticket t = nextTicket(s);
        const auto first = makePart(textOf("data:/doc"), data.data(), 60, 0, false, true);
        TEST_ASSERT_TRUE(s.host.fsWritePart(t, first) == Code::kOk);
        uint32_t steps = 0;
        const auto staged = finishTicket(s, t, 96, &steps);
        TEST_ASSERT_TRUE(staged.code == Code::kOk && staged.size == 60);
        TEST_ASSERT_EQUAL_UINT(1, steps);
        TEST_ASSERT_EQUAL_UINT(0, card.savStats + card.savReadCalls + card.mkdirCalls);
        TEST_ASSERT_EQUAL_UINT(0, card.writeAllCalls + card.writeNewCalls + card.savWrites);

        const Ticket last = nextTicket(s);
        const auto part = makePart(textOf("data:/doc"), data.data() + 60, 60, 60, true, true);
        TEST_ASSERT_TRUE(s.host.fsWritePart(last, part) == Code::kOk);
        const auto r = finishTicket(s, last, 96, &steps);
        TEST_ASSERT_TRUE(r.code == expected);
        if (expected == Code::kOk) TEST_ASSERT_EQUAL_UINT(120, r.size);
        const unsigned dirs = existing ? 0 : 3;
        // A failed replace meets the old sequence in the first slice containing record bytes.
        unsigned verify = changed ? reads : 0;
        unsigned verified = changed ? total : 0;
        if (card.failSaveWrite) {
            verify = identity / 96 + 1;
            verified = verify * 96;
        } else if (card.failWriteNewOnly) {
            verify = 1;
            verified = 0;
        }
        TEST_ASSERT_EQUAL_UINT(2, card.savStats);
        TEST_ASSERT_EQUAL_UINT(existing * reads + verify, card.savReadCalls);
        TEST_ASSERT_EQUAL_UINT(existing * total + verified, card.savReadBytes);
        TEST_ASSERT_TRUE(card.maxSavReadLen <= 96);
        TEST_ASSERT_EQUAL_UINT(dirs, card.mkdirCalls);
        TEST_ASSERT_EQUAL_UINT(changed && existing < 2, card.writeNewCalls);
        TEST_ASSERT_EQUAL_UINT(changed && !card.failWriteNewOnly, card.writeAllCalls);
        TEST_ASSERT_EQUAL_UINT(changed && expected == Code::kOk, card.savWrites);
        TEST_ASSERT_EQUAL_UINT(2 + existing * reads + dirs + changed + verify, steps);
    };
    card.failWriteNewOnly = true;
    save(a, 0, true, Code::kUncertain);
    card.failWriteNewOnly = false;
    expectReadCode(s, "data:/doc", 0, 10, Code::kNotFound);
    TEST_ASSERT_EQUAL_UINT(1, card.writeNewCalls);
    TEST_ASSERT_EQUAL_UINT(0, card.savWrites);
    save(a, 0, true, Code::kOk);
    save(b, 1, true, Code::kOk);
    TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 120) == b);
    save(a, 2, true, Code::kOk);
    save(a, 2, false, Code::kOk);
    card.failSaveWrite = true;
    save(b, 2, true, Code::kUncertain);
    card.failSaveWrite = false;
    card.resetIo();
    for (unsigned i = 0; i < 16; ++i) {
        s.host.step({96, 0});
        TEST_ASSERT_EQUAL_UINT(0, s.host.poll().ticket.sequence);
    }
    TEST_ASSERT_EQUAL_UINT(0, card.writeAllCalls + card.writeNewCalls + card.savWrites);
    TEST_ASSERT_TRUE(readWhole(s, "data:/doc", 120) == a);
}

}  // namespace

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_parts_multi_part_readback_and_reopen);
    RUN_TEST(test_parts_sizes_offsets_and_matching);
    RUN_TEST(test_parts_quota_192_and_total_archive_quota);
    RUN_TEST(test_parts_replace_policy);
    RUN_TEST(test_parts_authorization_tickets_paths_and_version_gate);
    RUN_TEST(test_parts_program_preflight_and_marshalling);
    RUN_TEST(test_parts_program_end_to_end_write_read_and_reopen);
    RUN_TEST(test_shipped_notes_reads_across_the_write_boundary);
    RUN_TEST(test_parts_identity_and_format_isolation);
    RUN_TEST(test_parts_cancel_timeout_busy_and_close_discard_staging);
    RUN_TEST(test_parts_card_removal_and_swap);
    RUN_TEST(test_parts_publish_failures_preserve_last_valid_data);
    RUN_TEST(test_parts_snapshot_io_budget_and_no_replay);
    return UNITY_END();
}
