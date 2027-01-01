#include <unity.h>

#include <array>
#include <cstring>
#include <map>

#include "fhs_paths.h"
#include "file_browser.h"
#include "mount_table.h"
#include "partition_table.h"
#include "record_store.h"

namespace {

// In-memory IVfsBackend test adapter (zero heap, fixed slots).
class MemoryVfsBackend final : public core::IVfsBackend {
public:
    static constexpr size_t kMaxNodes = 24;
    static constexpr size_t kMaxFileBytes = 512;

    bool mounted = true;
    bool readOnly = false;
    bool failPublish = false;

    bool isMounted() const override { return mounted; }
    bool isReadOnly() const override { return readOnly; }

    core::VfsStat stat(const char* relPath) const override {
        if (!mounted) return {};
        if (std::strcmp(relPath, "/") == 0) {
            return {0u, true, true, readOnly};
        }
        const int idx = find(relPath);
        if (idx < 0) return {};
        return {nodes_[idx].size, true, nodes_[idx].isDir, readOnly};
    }

    size_t readAt(const char* relPath, uint32_t offset, uint8_t* dst, size_t len) const override {
        const int idx = find(relPath);
        if (idx < 0 || nodes_[idx].isDir || offset >= nodes_[idx].size) return 0u;
        const size_t avail = nodes_[idx].size - offset;
        const size_t toCopy = len < avail ? len : avail;
        std::memcpy(dst, nodes_[idx].data + offset, toCopy);
        return toCopy;
    }

    bool writeAll(const char* relPath, const uint8_t* data, size_t len) override {
        if (!mounted || readOnly || len > kMaxFileBytes) return false;
        int idx = find(relPath);
        if (idx < 0) {
            idx = alloc();
            if (idx < 0) return false;
            std::snprintf(nodes_[idx].path, sizeof(nodes_[idx].path), "%s", relPath);
        }
        nodes_[idx].used = true;
        nodes_[idx].isDir = false;
        nodes_[idx].size = static_cast<uint32_t>(len);
        if (len > 0u) std::memcpy(nodes_[idx].data, data, len);
        return true;
    }

    core::IStreamWriter* openWriteStream(const char* relPath) override {
        if (!mounted || readOnly) return nullptr;
        writer_.reset(this, relPath);
        return &writer_;
    }

    bool mkdir(const char* relPath) override {
        if (!mounted || readOnly) return false;
        if (find(relPath) >= 0) return true;
        const int idx = alloc();
        if (idx < 0) return false;
        nodes_[idx].used = true;
        nodes_[idx].isDir = true;
        nodes_[idx].size = 0;
        std::snprintf(nodes_[idx].path, sizeof(nodes_[idx].path), "%s", relPath);
        return true;
    }

    bool remove(const char* relPath) override {
        if (!mounted || readOnly) return false;
        const int idx = find(relPath);
        if (idx < 0) return false;
        nodes_[idx] = {};
        return true;
    }

    bool rename(const char* oldRelPath, const char* newRelPath) override {
        if (!mounted || readOnly) return false;
        if (failPublish && std::strstr(oldRelPath, ".tmp")) return false;
        const int idx = find(oldRelPath);
        if (idx < 0) return false;
        const int dstIdx = find(newRelPath);
        if (dstIdx >= 0 && dstIdx != idx) nodes_[dstIdx] = {};
        std::snprintf(nodes_[idx].path, sizeof(nodes_[idx].path), "%s", newRelPath);
        return true;
    }

    size_t listDir(const char* relPath, core::VfsDirEntry* out, size_t maxEntries) const override {
        if (!mounted || !out || maxEntries == 0u) return 0u;
        const size_t dirLen = std::strlen(relPath);
        const bool isRoot = (dirLen == 1u && relPath[0] == '/');
        size_t count = 0;
        for (size_t i = 0; i < kMaxNodes && count < maxEntries; ++i) {
            if (!nodes_[i].used) continue;
            const char* p = nodes_[i].path;
            const char* child = nullptr;
            if (isRoot) {
                if (p[0] != '/' || p[1] == '\0') continue;
                child = p + 1;
            } else {
                if (std::strncmp(p, relPath, dirLen) != 0 || p[dirLen] != '/') continue;
                child = p + dirLen + 1;
            }
            if (std::strchr(child, '/') != nullptr) continue;  // Direct children only
            out[count] = {};
            std::snprintf(out[count].name, sizeof(out[count].name), "%s", child);
            out[count].size = nodes_[i].size;
            out[count].isDir = nodes_[i].isDir;
            ++count;
        }
        return count;
    }

    size_t listDirStream(const char* relPath, core::DirEntryVisitor visitor, void* user,
                         size_t maxEntries) const override {
        if (!mounted || !visitor || maxEntries == 0u) return 0u;
        const size_t dirLen = std::strlen(relPath);
        const bool isRoot = (dirLen == 1u && relPath[0] == '/');
        size_t count = 0;
        for (size_t i = 0; i < kMaxNodes && count < maxEntries; ++i) {
            if (!nodes_[i].used) continue;
            const char* p = nodes_[i].path;
            const char* child = nullptr;
            if (isRoot) {
                if (p[0] != '/' || p[1] == '\0') continue;
                child = p + 1;
            } else {
                if (std::strncmp(p, relPath, dirLen) != 0 || p[dirLen] != '/') continue;
                child = p + dirLen + 1;
            }
            if (std::strchr(child, '/') != nullptr) continue;
            ++count;
            if (!visitor(user, child, nodes_[i].size, nodes_[i].isDir, false)) break;
        }
        return count;
    }

    core::StorageStats storageStats() const override {
        uint64_t used = 0;
        for (size_t i = 0; i < kMaxNodes; ++i) {
            if (nodes_[i].used) used += nodes_[i].size;
        }
        return {kMaxNodes * kMaxFileBytes, used, mounted, readOnly};
    }

private:
    struct Node {
        bool used = false;
        bool isDir = false;
        uint32_t size = 0;
        char path[vfs::MountTable::kMaxPathLen]{};
        uint8_t data[kMaxFileBytes]{};
    };

    class StreamWriter final : public core::IStreamWriter {
    public:
        void reset(MemoryVfsBackend* owner, const char* path) {
            owner_ = owner;
            len_ = 0;
            active_ = true;
            std::snprintf(path_, sizeof(path_), "%s", path);
        }
        bool write(const uint8_t* data, size_t len) override {
            if (!active_ || len_ + len > kMaxFileBytes) return false;
            std::memcpy(buf_ + len_, data, len);
            len_ += len;
            return true;
        }
        bool commit() override {
            if (!active_ || !owner_) return false;
            active_ = false;
            return owner_->writeAll(path_, buf_, len_);
        }
        void abort() override {
            active_ = false;
            len_ = 0;
        }
    private:
        MemoryVfsBackend* owner_ = nullptr;
        char path_[vfs::MountTable::kMaxPathLen]{};
        uint8_t buf_[kMaxFileBytes]{};
        size_t len_ = 0;
        bool active_ = false;
    };

    int find(const char* path) const {
        for (size_t i = 0; i < kMaxNodes; ++i) {
            if (nodes_[i].used && std::strcmp(nodes_[i].path, path) == 0) return static_cast<int>(i);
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
    StreamWriter writer_{};
};

}  // namespace

void setUp() {}
void tearDown() {}

void test_fhs_path_normalization_and_isolation() {
    char out[128] = {};
    TEST_ASSERT_TRUE(vfs::normalizePath("//books/./novel.txt/", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("/books/novel.txt", out);
    TEST_ASSERT_TRUE(vfs::isUserVisiblePath(out));
    TEST_ASSERT_FALSE(vfs::isProtectedSystemPath(out));

    // Reject path traversal and non-rooted paths
    TEST_ASSERT_FALSE(vfs::normalizePath("/books/../etc/config.cfg", out, sizeof(out)));
    TEST_ASSERT_FALSE(vfs::normalizePath("books/a.txt", out, sizeof(out)));
    TEST_ASSERT_FALSE(vfs::normalizePath("/books\\a.txt", out, sizeof(out)));

    // Verify protected FHS boundaries
    TEST_ASSERT_TRUE(vfs::isProtectedSystemPath("/etc/config.cfg"));
    TEST_ASSERT_TRUE(vfs::isProtectedSystemPath("/usr/fonts/fusion12.rfnt"));
    TEST_ASSERT_TRUE(vfs::isProtectedSystemPath("/var/state/weather.bin"));
    TEST_ASSERT_FALSE(vfs::isUserVisiblePath("/etc/config.cfg"));
    TEST_ASSERT_FALSE(vfs::isUserVisiblePath("/usr/fonts/fusion12.rfnt"));
    TEST_ASSERT_FALSE(vfs::isUserVisiblePath("/var/cache/idx/1234.ridx"));

    // Verify deterministic hash paths for BookState & PageIndex
    char statePath[64] = {};
    char idxPath[64] = {};
    TEST_ASSERT_TRUE(vfs::bookStatePath("/mnt/mmcblk0p1/books/demo.txt", statePath, sizeof(statePath)));
    TEST_ASSERT_TRUE(vfs::pageIndexPath("/mnt/mmcblk0p1/books/demo.txt", idxPath, sizeof(idxPath)));
    TEST_ASSERT_TRUE(vfs::pathHasPrefix(statePath, vfs::kBookStateDir));
    TEST_ASSERT_TRUE(vfs::pathHasPrefix(idxPath, vfs::kPageIndexDir));
}

void test_mount_table_longest_prefix_and_readonly_sd() {
    MemoryVfsBackend flash;
    MemoryVfsBackend sd;
    vfs::MountTable vfs;

    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &sd, true));  // SD strictly read-only during reading

    const uint8_t flashData[] = "hello flash";
    const uint8_t sdData[] = "hello sd";
    TEST_ASSERT_TRUE(vfs.writeAll("/books/a.txt", flashData, sizeof(flashData) - 1u));
    // Direct SD write through read-only mount fails
    TEST_ASSERT_FALSE(vfs.writeAll("/mnt/mmcblk0p1/books/b.txt", sdData, sizeof(sdData) - 1u));

    // Seed file directly on SD backend, then read through VFS
    TEST_ASSERT_TRUE(sd.writeAll("/books/b.txt", sdData, sizeof(sdData) - 1u));
    uint8_t buf[32] = {};
    TEST_ASSERT_EQUAL_UINT(8u, vfs.readAt("/mnt/mmcblk0p1/books/b.txt", 0u, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_MEMORY(sdData, buf, 8u);

    // Cross-mount rename rejected even if SD becomes writable
    TEST_ASSERT_TRUE(vfs.setReadOnly("/mnt/mmcblk0p1", false));
    TEST_ASSERT_FALSE(vfs.rename("/books/a.txt", "/mnt/mmcblk0p1/books/a.txt"));

    sd.mounted = false;
    TEST_ASSERT_FALSE(vfs.writeAll("/mnt/mmcblk0p1/books/b.txt", sdData, sizeof(sdData)));
    TEST_ASSERT_FALSE(flash.stat("/mnt/mmcblk0p1/books/b.txt").exists);
    sd.mounted = true;
    TEST_ASSERT_EQUAL_UINT(8u, vfs.readAt("/mnt/mmcblk0p1/books/b.txt", 0u, buf, sizeof(buf)));

    // Cache directory clear deletes only cache files
    const uint8_t idx[] = {1, 2, 3, 4};
    TEST_ASSERT_TRUE(vfs.writeAll("/var/cache/idx/001.ridx", idx, sizeof(idx)));
    TEST_ASSERT_TRUE(vfs.writeAll("/var/cache/idx/002.ridx", idx, sizeof(idx)));
    TEST_ASSERT_EQUAL_UINT(2u, vfs.clearDirectoryFiles("/var/cache/idx"));
    TEST_ASSERT_FALSE(vfs.exists("/var/cache/idx/001.ridx"));
    TEST_ASSERT_TRUE(vfs.exists("/books/a.txt"));
}

void test_sd_image_path_never_reads_internal_file_when_card_is_absent() {
    MemoryVfsBackend flash, card;
    vfs::MountTable vfs;
    constexpr char path[] = "/mnt/mmcblk0p1/pics/a.bmp";
    const uint8_t internal[] = {0x11, 0x22};
    const uint8_t external[] = {0x33, 0x44};
    TEST_ASSERT_TRUE(vfs.mount("/", &flash));
    // Seed the same absolute path directly on LittleFS to expose accidental root fallback.
    TEST_ASSERT_TRUE(flash.writeAll(path, internal, sizeof(internal)));
    TEST_ASSERT_TRUE(card.writeAll("/pics/a.bmp", external, sizeof(external)));

    vfs::VfsReadStream stream;
    TEST_ASSERT_FALSE(stream.open(vfs, path));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &card, true));
    TEST_ASSERT_TRUE(stream.open(vfs, "//mnt/mmcblk0p1/./pics//a.bmp"));
    TEST_ASSERT_EQUAL_STRING(path, stream.path());
    uint8_t data[sizeof(external)]{};
    TEST_ASSERT_EQUAL_UINT(1u, stream.readAt(0u, data, 1u));
    TEST_ASSERT_EQUAL_UINT8(external[0], data[0]);

    card.mounted = false;
    TEST_ASSERT_EQUAL_UINT(0u, stream.readAt(1u, data, 1u));
    TEST_ASSERT_TRUE(vfs.unmount("/mnt/mmcblk0p1"));
    TEST_ASSERT_EQUAL_UINT(0u, stream.readAt(1u, data, 1u));
    stream.close();
    TEST_ASSERT_FALSE(stream.open(vfs, path));

    card.mounted = true;
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &card, true));
    TEST_ASSERT_TRUE(stream.open(vfs, path));
    TEST_ASSERT_EQUAL_UINT(sizeof(data), stream.readAt(0u, data, sizeof(data)));
    TEST_ASSERT_EQUAL_MEMORY(external, data, sizeof(data));
    TEST_ASSERT_TRUE(vfs.isReadOnly("/mnt/mmcblk0p1"));
    TEST_ASSERT_FALSE(stream.open(vfs, "/mnt/mmcblk0p1/pics/../a.bmp"));
    TEST_ASSERT_FALSE(stream.isOpen());
    TEST_ASSERT_EQUAL_STRING("", stream.path());
    TEST_ASSERT_EQUAL_UINT32(0, stream.size());
    TEST_ASSERT_FALSE(stream.open(vfs, "/mnt/mmcblk0p1/"));
    TEST_ASSERT_EQUAL_STRING("", stream.path());
    TEST_ASSERT_TRUE(stream.open(vfs, path));
}

namespace {

class FakeSectorReader final : public vfs::ISectorReader {
public:
    static constexpr uint32_t kSectors = 40000u;
    std::map<uint32_t, std::array<uint8_t, 512>> sectors;
    uint32_t sectorCount() const override { return kSectors; }
    bool readSector(uint32_t lba, uint8_t* dst512) const override {
        std::memset(dst512, 0, 512);
        const auto it = sectors.find(lba);
        if (it != sectors.end()) std::memcpy(dst512, it->second.data(), 512);
        return true;
    }
    uint8_t* sector(uint32_t lba) {
        auto result = sectors.emplace(lba, std::array<uint8_t, 512>{});
        if (result.second) result.first->second.fill(0);
        return result.first->second.data();
    }
    void putLe32(uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>(v);
        p[1] = static_cast<uint8_t>(v >> 8);
        p[2] = static_cast<uint8_t>(v >> 16);
        p[3] = static_cast<uint8_t>(v >> 24);
    }
    void mbrEntry(uint32_t lba, unsigned slot, uint8_t type, uint32_t start, uint32_t count) {
        uint8_t* s = sector(lba);
        uint8_t* e = s + 446 + slot * 16;
        e[4] = type;
        putLe32(e + 8, start);
        putLe32(e + 12, count);
        s[510] = 0x55;
        s[511] = 0xAA;
    }
    void fatBoot(uint32_t lba, const char* label, uint32_t total = 20000u) {
        uint8_t* s = sector(lba);
        s[0] = 0xEB;
        s[11] = 0x00; s[12] = 0x02;
        s[13] = 1;
        s[14] = 1;
        s[16] = 1;
        s[17] = 16; s[18] = 0;
        s[21] = 0xF8;
        s[22] = 10;
        putLe32(s + 32, total);
        s[510] = 0x55;
        s[511] = 0xAA;
        const uint32_t rootSector = lba + 1u + 10u;
        uint8_t* root = sector(rootSector);
        if (label) {
            std::memset(root, ' ', 11);
            std::memcpy(root, label, std::strlen(label) < 11u ? std::strlen(label) : 11u);
            root[11] = 0x08;
        }
    }
    void fat32Boot(uint32_t lba, const char* rootLabel, const char* bpbLabel = nullptr,
                   uint32_t rootCluster = 2u, uint8_t spc = 1u, uint32_t fatSize = 600u,
                   uint32_t total = 70000u) {
        uint8_t* s = sector(lba);
        s[0] = 0xEB;
        s[11] = 0x00; s[12] = 0x02;  // 512 B/sector
        s[13] = spc;
        s[14] = 32; s[15] = 0;       // reserved = 32
        s[16] = 2;                   // 2 FATs
        s[17] = 0; s[18] = 0;        // rootEntryCount = 0 for FAT32
        s[21] = 0xF8;
        s[22] = 0; s[23] = 0;        // fat16 = 0
        putLe32(s + 32, total);
        putLe32(s + 36, fatSize);
        putLe32(s + 44, rootCluster);
        if (bpbLabel) {
            s[66] = 0x29u;
            std::memset(s + 71, ' ', 11);
            const size_t n = std::strlen(bpbLabel) < 11u ? std::strlen(bpbLabel) : 11u;
            std::memcpy(s + 71, bpbLabel, n);
        }
        s[510] = 0x55;
        s[511] = 0xAA;
        // Mark rootCluster EOC in FAT0 by default (matches real single-cluster FAT32 root dirs).
        uint8_t* fat0 = sector(lba + 32u + (rootCluster * 4u) / 512u);
        putLe32(fat0 + (rootCluster * 4u) % 512u, 0x0FFFFFFFu);
        if (rootLabel) {
            const uint32_t dataStart = lba + 32u + 2u * fatSize;
            uint8_t* root = sector(dataStart + (rootCluster - 2u) * spc);
            std::memset(root, ' ', 11);
            const size_t n = std::strlen(rootLabel) < 11u ? std::strlen(rootLabel) : 11u;
            std::memcpy(root, rootLabel, n);
            root[11] = 0x08u;
        }
    }
};

}  // namespace

void test_fat32_and_fat16_volume_labels() {
    uint8_t scratch[512]{};

    // 1. FAT32 single-cluster root (FAT[2] == EOC) with an LFN entry before the volume label.
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 0u, 0x0Cu, 2048u, 70000u);
        r.fat32Boot(2048u, nullptr, "NO NAME");
        const uint32_t rootLba = 2048u + 32u + 2u * 600u;
        uint8_t* root = r.sector(rootLba);
        // Entry 0: LFN entry (attr = 0x0F) with printable ASCII bytes that must be ignored.
        std::memcpy(root, "LFNENTRYTXT", 11);
        root[11] = 0x0Fu;
        // Entry 1: Volume label with archive bit set (0x28).
        std::memset(root + 32, ' ', 11);
        std::memcpy(root + 32, "MYBOOKS", 7);
        root[32 + 11] = 0x28u;
        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_UINT8(1u, scan.count);
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(vfs::PartitionFsKind::kFat32),
                                static_cast<uint8_t>(scan.parts[0].fs));
        TEST_ASSERT_EQUAL_STRING("MYBOOKS", scan.parts[0].label);
    }

    // 2. FAT32 multi-cluster root: cluster 2 full of normal files, label in cluster 3.
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 0u, 0x0Cu, 2048u, 70000u);
        r.fat32Boot(2048u, nullptr, nullptr, 2u, 1u);
        uint8_t* fat0 = r.sector(2048u + 32u);
        r.putLe32(fat0 + 2u * 4u, 3u);           // cluster 2 -> cluster 3
        r.putLe32(fat0 + 3u * 4u, 0x0FFFFFFFu);  // cluster 3 -> EOC
        const uint32_t dataStart = 2048u + 32u + 2u * 600u;
        uint8_t* c2 = r.sector(dataStart);
        for (int i = 0; i < 16; ++i) {
            std::memcpy(c2 + i * 32, "FILE    TXT", 11);
            c2[i * 32 + 11] = 0x20u;
        }
        uint8_t* c3 = r.sector(dataStart + 1u);
        std::memset(c3, ' ', 11);
        std::memcpy(c3, "NOVELS", 6);
        c3[11] = 0x08u;
        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_STRING("NOVELS", scan.parts[0].label);
    }

    // 3. FAT32 BPB fallback when root has no label; "NO NAME" in BPB is ignored.
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 0u, 0x0Cu, 2048u, 70000u);
        r.fat32Boot(2048u, nullptr, "BPB_LABEL");
        r.mbrEntry(0u, 1u, 0x0Cu, 75000u, 70000u);
        r.fat32Boot(75000u, nullptr, "NO NAME");
        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_UINT8(2u, scan.count);
        TEST_ASSERT_EQUAL_STRING("BPB_LABEL", scan.parts[0].label);
        TEST_ASSERT_EQUAL_STRING("", scan.parts[1].label);
    }

    // 4. UTF-8 and Windows GBK/CP936 Chinese labels (including 2-byte UTF-8 collisions
    //    like "小说"/"学习", max 5-CJK+1-ASCII 11-byte GBK, and 0x05 lead-byte escape);
    //    invalid raw bytes are still rejected cleanly.
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 0u, 0x0Cu, 2048u, 70000u);
        r.fat32Boot(2048u, "\xE4\xB9\xA6\xE5\xBA\x93");  // "书库" in UTF-8 (6 bytes)

        r.mbrEntry(0u, 1u, 0x0Cu, 75000u, 70000u);
        r.fat32Boot(75000u, nullptr);
        uint8_t* gbkRoot1 = r.sector(75000u + 32u + 2u * 600u);
        std::memset(gbkRoot1, ' ', 11);
        // "我的电子书1" in GBK (11 raw bytes -> 16 UTF-8 bytes)
        const uint8_t gbkMax[11] = {0xCEu, 0xD2u, 0xB5u, 0xC4u, 0xB5u, 0xE7u,
                                    0xD7u, 0xD3u, 0xCAu, 0xE9u, '1'};
        std::memcpy(gbkRoot1, gbkMax, 11);
        gbkRoot1[11] = 0x08u;

        r.mbrEntry(0u, 2u, 0x0Cu, 150000u, 70000u);
        r.fat32Boot(150000u, nullptr);
        uint8_t* gbkRoot2 = r.sector(150000u + 32u + 2u * 600u);
        std::memset(gbkRoot2, ' ', 11);
        // "小说学习" in GBK: D0 A1 CB B5 D1 A7 CF B0 (also valid 2-byte UTF-8, must decode as GBK)
        const uint8_t gbkCollide[8] = {0xD0u, 0xA1u, 0xCBu, 0xB5u, 0xD1u, 0xA7u, 0xCFu, 0xB0u};
        std::memcpy(gbkRoot2, gbkCollide, 8);
        gbkRoot2[11] = 0x08u;

        r.mbrEntry(0u, 3u, 0x0Cu, 225000u, 70000u);
        r.fat32Boot(225000u, nullptr);
        uint8_t* badRoot = r.sector(225000u + 32u + 2u * 600u);
        std::memset(badRoot, ' ', 11);
        badRoot[0] = 0xFFu; badRoot[1] = 0xFEu; badRoot[2] = 0x80u; badRoot[3] = 0x81u;
        badRoot[11] = 0x08u;

        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_UINT8(4u, scan.count);
        TEST_ASSERT_EQUAL_STRING("\xE4\xB9\xA6\xE5\xBA\x93", scan.parts[0].label);
        TEST_ASSERT_EQUAL_STRING("\xE6\x88\x91\xE7\x9A\x84\xE7\x94\xB5\xE5\xAD\x90\xE4\xB9\xA6" "1",
                                 scan.parts[1].label);
        TEST_ASSERT_EQUAL_STRING("\xE5\xB0\x8F\xE8\xAF\xB4\xE5\xAD\xA6\xE4\xB9\xA0",
                                 scan.parts[2].label);
        TEST_ASSERT_EQUAL_STRING("", scan.parts[3].label);
    }

    // 4b. FAT root 0x05 lead-byte escape (literal 0xE5) and GBK BPB fallback.
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 0u, 0x0Cu, 2048u, 70000u);
        r.fat32Boot(2048u, nullptr);
        uint8_t* root = r.sector(2048u + 32u + 2u * 600u);
        std::memset(root, ' ', 11);
        // UTF-8 "图书" = E5 9B BE E4 B9 A6, stored with FAT 0x05 escape for byte 0
        const uint8_t escaped[6] = {0x05u, 0x9Bu, 0xBEu, 0xE4u, 0xB9u, 0xA6u};
        std::memcpy(root, escaped, 6);
        root[11] = 0x08u;

        r.mbrEntry(0u, 1u, 0x0Cu, 75000u, 70000u);
        r.fat32Boot(75000u, nullptr, "\xCA\xE9\xBF\xE2");  // GBK "书库" in BPB BS_VolLab

        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_UINT8(2u, scan.count);
        TEST_ASSERT_EQUAL_STRING("\xE5\x9B\xBE\xE4\xB9\xA6", scan.parts[0].label);
        TEST_ASSERT_EQUAL_STRING("\xE4\xB9\xA6\xE5\xBA\x93", scan.parts[1].label);
    }

    // 5. FAT16 multi-sector root directory: label placed in sector 1 (entry #16).
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 0u, 0x06u, 2048u, 20000u);
        r.fatBoot(2048u, nullptr);
        uint8_t* boot = r.sector(2048u);
        boot[17] = 64u; boot[18] = 0u;  // 64 root entries = 4 sectors
        const uint32_t rootLba = 2048u + 1u + 10u;
        uint8_t* sec0 = r.sector(rootLba);
        for (int i = 0; i < 16; ++i) {
            std::memcpy(sec0 + i * 32, "BOOK    TXT", 11);
            sec0[i * 32 + 11] = 0x20u;
        }
        uint8_t* sec1 = r.sector(rootLba + 1u);
        std::memset(sec1, ' ', 11);
        std::memcpy(sec1, "FAT16LAB", 8);
        sec1[11] = 0x08u;
        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_STRING("FAT16LAB", scan.parts[0].label);
    }
}

void test_partition_table_mbr_ebr_superfloppy_gpt_and_limit() {
    uint8_t scratch[512]{};
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 1u, 0x0B, 2048u, 20000u);   // p2 (gap at p1)
        r.mbrEntry(0u, 3u, 0x05, 1000u, 5000u);     // extended container skipped
        r.fatBoot(2048u, "DEMO");
        r.mbrEntry(1000u, 0u, 0x0B, 50u, 20000u);   // logical p5 at 1050
        r.fatBoot(1050u, "LOGIC");
        r.mbrEntry(1000u, 1u, 0x05, 0u, 0u);
        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(vfs::PartitionTableKind::kMbr),
                                static_cast<uint8_t>(scan.table));
        TEST_ASSERT_EQUAL_UINT8(2u, scan.count);
        TEST_ASSERT_EQUAL_UINT8(2u, scan.parts[0].number);
        TEST_ASSERT_EQUAL_STRING("DEMO", scan.parts[0].label);
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(vfs::PartitionFsKind::kFat16),
                                static_cast<uint8_t>(scan.parts[0].fs));
        TEST_ASSERT_EQUAL_UINT8(5u, scan.parts[1].number);
        TEST_ASSERT_TRUE(scan.parts[1].logical);
        TEST_ASSERT_EQUAL_UINT32(1050u, scan.parts[1].startLba);
        TEST_ASSERT_EQUAL_STRING("LOGIC", scan.parts[1].label);
        TEST_ASSERT_FALSE(scan.moreBeyondLimit);
    }
    {
        FakeSectorReader r;
        r.fatBoot(0u, "SUPER");
        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(vfs::PartitionTableKind::kSuperfloppy),
                                static_cast<uint8_t>(scan.table));
        TEST_ASSERT_EQUAL_UINT8(1u, scan.count);
        TEST_ASSERT_EQUAL_UINT8(1u, scan.parts[0].number);
        TEST_ASSERT_EQUAL_UINT32(0u, scan.parts[0].startLba);
        TEST_ASSERT_EQUAL_STRING("SUPER", scan.parts[0].label);
    }
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 0u, 0xEEu, 1u, 100u);
        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(vfs::PartitionTableKind::kGptUnsupported),
                                static_cast<uint8_t>(scan.table));
        TEST_ASSERT_EQUAL_UINT8(0u, scan.count);
    }
    {
        FakeSectorReader r;
        r.mbrEntry(0u, 0u, 0x07u, 2048u, 20000u);  // p1 exFAT
        uint8_t* boot = r.sector(2048u);
        std::memcpy(boot + 3, "EXFAT   ", 8);
        boot[510] = 0x55; boot[511] = 0xAA;
        r.mbrEntry(0u, 1u, 0x0Bu, 4096u, 20000u);  // p2 FAT
        r.fatBoot(4096u, "FAT2");
        r.mbrEntry(0u, 2u, 0x0Bu, 8192u, 20000u);  // p3
        r.mbrEntry(0u, 3u, 0x05u, 12000u, 5000u);  // extended
        r.fatBoot(8192u, "P3");
        r.mbrEntry(12000u, 0u, 0x0Bu, 100u, 20000u);  // p5
        r.fatBoot(12100u, "P5");
        r.mbrEntry(12000u, 1u, 0x05u, 200u, 5000u);   // next EBR at 12200
        r.mbrEntry(12200u, 0u, 0x0Bu, 100u, 20000u);  // p6 -> limit exceeded descriptor
        r.fatBoot(12300u, "P6");
        vfs::PartitionScan scan{};
        TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
        TEST_ASSERT_EQUAL_UINT8(5u, scan.count);
        TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(vfs::PartitionFsKind::kExFat),
                                static_cast<uint8_t>(scan.parts[0].fs));
        TEST_ASSERT_EQUAL_UINT8(1u, scan.parts[0].number);
        TEST_ASSERT_EQUAL_UINT8(2u, scan.parts[1].number);
        TEST_ASSERT_EQUAL_UINT8(3u, scan.parts[2].number);
        TEST_ASSERT_EQUAL_UINT8(5u, scan.parts[3].number);
        TEST_ASSERT_EQUAL_UINT8(6u, scan.parts[4].number);
        TEST_ASSERT_TRUE(scan.moreBeyondLimit);
    }
}

namespace {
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
        for (uint8_t i = 0; i < count; ++i) {
            if (parts[i].state == core::PartitionState::kMounted) return true;
        }
        return false;
    }
    uint32_t refreshCalls = 0u;
    void refresh() override {
        ++refreshCalls;
        state = core::SdTableState::kReady;
    }
    void refreshStorageStats() override {}
    void setReadOnly(bool) override {}
};
}  // namespace

void test_file_browser_lists_mounted_partitions_in_lba_order() {
    MemoryVfsBackend flash;
    MemoryVfsBackend p1;
    MemoryVfsBackend p2;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    // Mounted in reverse LBA order to verify browser sorting.
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p2", &p2, true));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &p1, true));
    FakeSdStorage sd;
    sd.count = 2u;
    sd.parts[0].number = 1u;
    sd.parts[0].startLba = 9000u;
    sd.parts[0].state = core::PartitionState::kMounted;
    std::snprintf(sd.parts[0].path, sizeof(sd.parts[0].path), "/mnt/mmcblk0p1");
    sd.parts[1].number = 2u;
    sd.parts[1].startLba = 1000u;
    sd.parts[1].state = core::PartitionState::kMounted;
    std::snprintf(sd.parts[1].path, sizeof(sd.parts[1].path), "/mnt/mmcblk0p2");

    sd.state = core::SdTableState::kUnprobed;
    vfs.setSdStorage(&sd);
    vfs::FileBrowser browser(vfs);
    core::VfsDirEntry entries[8]{};
    TEST_ASSERT_EQUAL_UINT(2u, browser.list("/", entries, 2));
    core::DirEntryList<2, 32> roots;
    auto two = roots.view();
    TEST_ASSERT_EQUAL_UINT(2u, browser.list("/", two));
    TEST_ASSERT_EQUAL_UINT(0u, browser.list("/books", entries, 8));
    TEST_ASSERT_EQUAL_UINT(0u, sd.refreshCalls);
    const size_t n = browser.list("/", entries, 8);
    TEST_ASSERT_EQUAL_UINT(1u, sd.refreshCalls);
    TEST_ASSERT_EQUAL_UINT(4u, n);
    TEST_ASSERT_EQUAL_STRING("books", entries[0].name);
    TEST_ASSERT_EQUAL_STRING("fonts", entries[1].name);
    TEST_ASSERT_EQUAL_STRING("mnt/mmcblk0p2", entries[2].name);
    TEST_ASSERT_EQUAL_STRING("mnt/mmcblk0p1", entries[3].name);
    vfs::FileBrowser withStorage(vfs, &sd);
    TEST_ASSERT_EQUAL_UINT(4u, withStorage.list("/", entries, 8));
    TEST_ASSERT_EQUAL_UINT(1u, sd.refreshCalls);

    // Old /mnt/sd paths and forged partition names are never visible or routable.
    TEST_ASSERT_FALSE(vfs::isUserVisiblePath("/mnt/sd/books/x.txt"));
    TEST_ASSERT_FALSE(vfs::isUserVisiblePath("/mnt/mmcblk0p2x/a"));
    TEST_ASSERT_FALSE(browser.remove("/mnt/mmcblk0p1"));
    TEST_ASSERT_TRUE(vfs::isUserVisiblePath("/mnt/mmcblk0p1/books/x"));
}

void test_record_store_atomic_replace_and_backup_recovery() {
    MemoryVfsBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));

    vfs::VfsRecordStore store(vfs, "/var/state/test.bin");
    const uint8_t v1[] = {'V', '1', 'O', 'K'};
    const uint8_t v2[] = {'V', '2', 'O', 'K'};
    TEST_ASSERT_TRUE(store.replace(v1, sizeof(v1)));
    TEST_ASSERT_TRUE(store.replace(v2, sizeof(v2)));

    // Corrupt primary record -> loadWithBackup must transparently recover v1 from .bak
    const uint8_t corrupt[] = {'B', 'A', 'D', '!'};
    TEST_ASSERT_TRUE(vfs.writeAll("/var/state/test.bin", corrupt, sizeof(corrupt)));

    uint8_t out[16] = {};
    const bool ok = vfs::loadWithBackup(store, out, sizeof(out), [&](size_t got) {
        return got == 4u && out[0] == 'V' && out[2] == 'O' && out[3] == 'K';
    });
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL_MEMORY(v1, out, 4u);

    // A torn publication must not rotate a corrupt primary over the only good copy.
    flash.failPublish = true;
    TEST_ASSERT_FALSE(store.replace(v2, sizeof(v2)));
    vfs::VfsRecordStore reboot(vfs, "/var/state/test.bin");
    auto valid = [&](size_t n) { return n == 4 && out[0] == 'V'; };
    TEST_ASSERT_TRUE(vfs::loadWithBackup(reboot, out, sizeof(out), valid));
    TEST_ASSERT_EQUAL_MEMORY(v1, out, 4u);
    flash.failPublish = false;
    TEST_ASSERT_TRUE(reboot.replace(v2, sizeof(v2)));
    flash.failPublish = true;
    TEST_ASSERT_FALSE(reboot.replace(v1, sizeof(v1)));
    TEST_ASSERT_TRUE(vfs::loadWithBackup(reboot, out, sizeof(out), valid));
    TEST_ASSERT_EQUAL_MEMORY(v2, out, 4u);
    TEST_ASSERT_TRUE(reboot.remove());
    TEST_ASSERT_FALSE(vfs::loadWithBackup(reboot, out, sizeof(out), valid));
}

void test_record_store_routes_normalized_names_again_after_mount_changes() {
    MemoryVfsBackend flash, card;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    const char* mount = "/mnt/mmcblk0p1";
    TEST_ASSERT_TRUE(fs.mount(mount, &card, true));
    vfs::VfsRecordStore store;
    TEST_ASSERT_TRUE(store.bind(fs, "//mnt/mmcblk0p1//./state.bin/"));
    const uint8_t first = 1, second = 2;
    TEST_ASSERT_FALSE(store.replace(&first, 1));
    TEST_ASSERT_FALSE(card.stat("/state.bin.tmp").exists);
    TEST_ASSERT_TRUE(fs.setReadOnly(mount, false));
    TEST_ASSERT_TRUE(store.replace(&first, 1));
    TEST_ASSERT_TRUE(card.stat("/state.bin").exists);
    TEST_ASSERT_TRUE(fs.unmount(mount));
    TEST_ASSERT_FALSE(store.replace(&second, 1));
    TEST_ASSERT_FALSE(flash.stat("/mnt/mmcblk0p1/state.bin").exists);
    TEST_ASSERT_FALSE(flash.stat("/mnt/mmcblk0p1/state.bin.tmp").exists);
    TEST_ASSERT_TRUE(fs.mount(mount, &card));
    TEST_ASSERT_TRUE(store.replace(&second, 1));
    uint8_t value = 0;
    TEST_ASSERT_EQUAL_UINT(1, card.readAt("/state.bin.bak", 0, &value, 1));
    TEST_ASSERT_EQUAL_UINT8(first, value);
    TEST_ASSERT_EQUAL_UINT(1, card.readAt("/state.bin", 0, &value, 1));
    TEST_ASSERT_EQUAL_UINT8(second, value);
    TEST_ASSERT_FALSE(store.bind(fs, "/var/state/../bad"));
    TEST_ASSERT_FALSE(store.replace(&first, 1));

    // Even an auxiliary name can be a separate mount. Preserve the primary on failure.
    TEST_ASSERT_TRUE(store.bind(fs, "/record"));
    TEST_ASSERT_TRUE(store.replace(&first, 1));
    TEST_ASSERT_TRUE(fs.mount("/record.old", &card));
    TEST_ASSERT_FALSE(store.replace(&second, 1));
    TEST_ASSERT_FALSE(flash.stat("/record.tmp").exists);
    TEST_ASSERT_EQUAL_UINT(1, flash.readAt("/record", 0, &value, 1));
    TEST_ASSERT_EQUAL_UINT8(first, value);
    TEST_ASSERT_TRUE(fs.unmount("/record.old"));
    TEST_ASSERT_TRUE(store.replace(&second, 1));
}

void test_record_store_suffixes_fit_maximum_path_and_failed_rebind_clears_path() {
    MemoryVfsBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    char name[81];
    std::memset(name, 'a', sizeof(name));
    name[0] = '/';
    name[79] = '\0';
    vfs::VfsRecordStore store;
    TEST_ASSERT_TRUE(store.bind(fs, name));
    uint8_t value = 7;
    TEST_ASSERT_TRUE(store.replace(&value, 1));
    ++value;
    TEST_ASSERT_TRUE(store.replace(&value, 1));
    size_t got = 0;
    TEST_ASSERT_TRUE(store.readBackup(&value, 1, got));
    TEST_ASSERT_EQUAL_UINT8(7, value);
    name[79] = 'b';
    name[80] = '\0';
    TEST_ASSERT_FALSE(store.bind(fs, name));
    TEST_ASSERT_FALSE(store.readPrimary(&value, 1, got));
    TEST_ASSERT_FALSE(store.readBackup(&value, 1, got));
    TEST_ASSERT_FALSE(store.remove());
    name[79] = '\0';
    TEST_ASSERT_TRUE(store.bind(fs, name));
    TEST_ASSERT_TRUE(store.readPrimary(&value, 1, got));
    TEST_ASSERT_EQUAL_UINT8(8, value);
    TEST_ASSERT_TRUE(store.remove());
    TEST_ASSERT_FALSE(store.readBackup(&value, 1, got));
}

void test_streamed_directory_keeps_complete_names_beyond_sixteen_entries() {
    MemoryVfsBackend flash;
    vfs::MountTable fs;
    TEST_ASSERT_TRUE(fs.mount("/", &flash));
    TEST_ASSERT_TRUE(fs.mkdir("/books"));
    const uint8_t data[1] = {42};
    for (int i = 19; i >= 0; --i) {
        char path[32];
        std::snprintf(path, sizeof(path), "/books/book%02d.txt", i);
        TEST_ASSERT_TRUE(fs.writeAll(path, data, sizeof(data)));
    }
    vfs::FileBrowser browser(fs);
    core::DirEntryList<48, 3840> entries;
    auto view = entries.view();
    TEST_ASSERT_EQUAL_UINT(20u, browser.list("/books", view));
    entries.syncFrom(view);
    TEST_ASSERT_EQUAL_STRING("book00.txt", entries.nameAt(0));
    TEST_ASSERT_EQUAL_STRING("book19.txt", entries.nameAt(19));
    TEST_ASSERT_EQUAL_UINT(0u, browser.list("/etc", view));
    TEST_ASSERT_EQUAL_UINT(0u, view.count);

    core::DirEntryList<3, 15> tiny;
    auto small = tiny.view();
    TEST_ASSERT_EQUAL_UINT(1u, browser.list("/books", small));
    TEST_ASSERT_EQUAL_STRING("book19.txt", small.nameAt(0));
    TEST_ASSERT_EQUAL_UINT(11u, small.poolUsed);
    TEST_ASSERT_FALSE(small.append("中文", 0u, false, false));
    TEST_ASSERT_EQUAL_UINT(11u, small.poolUsed);
    TEST_ASSERT_EQUAL_UINT(1u, small.count);
}

void test_file_browser_hides_system_dirs_and_sorts() {
    MemoryVfsBackend flash;
    MemoryVfsBackend sd;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs.mount("/mnt/mmcblk0p1", &sd, true));

    const uint8_t body[] = "x";
    TEST_ASSERT_TRUE(vfs.writeAll("/etc/config.cfg", body, 1u));
    TEST_ASSERT_TRUE(vfs.writeAll("/usr/fonts/fusion12.rfnt", body, 1u));
    TEST_ASSERT_TRUE(vfs.writeAll("/books/zeta.txt", body, 1u));
    TEST_ASSERT_TRUE(vfs.writeAll("/books/alpha.txt", body, 1u));
    TEST_ASSERT_TRUE(vfs.writeAll("/books/readme.md", body, 1u));
    TEST_ASSERT_TRUE(vfs.writeAll("/books/.hidden.txt", body, 1u));
    TEST_ASSERT_TRUE(vfs.mkdir("/books/sci-fi"));

    vfs::FileBrowser browser(vfs);
    core::VfsDirEntry entries[8]{};

    // Root lists only /books, /fonts, /mnt/mmcblk0p1 (never /etc, /usr, /var)
    const size_t rootN = browser.list("/", entries, 8);
    TEST_ASSERT_EQUAL_UINT(3u, rootN);
    TEST_ASSERT_EQUAL_STRING("books", entries[0].name);
    TEST_ASSERT_EQUAL_STRING("fonts", entries[1].name);
    TEST_ASSERT_EQUAL_STRING("mnt/mmcblk0p1", entries[2].name);

    // Direct access or mutation on protected system paths is blocked
    TEST_ASSERT_EQUAL_UINT(0u, browser.list("/etc", entries, 8));
    TEST_ASSERT_EQUAL_UINT(0u, browser.list("/usr/fonts", entries, 8));
    TEST_ASSERT_FALSE(browser.remove("/etc/config.cfg"));
    TEST_ASSERT_FALSE(browser.remove("/books"));  // Cannot delete root itself

    // Books directory: directories first, then sorted .txt files, dotfiles hidden
    const size_t bookN = browser.list("/books", entries, 8, ".txt");
    TEST_ASSERT_EQUAL_UINT(3u, bookN);
    TEST_ASSERT_TRUE(entries[0].isDir);
    TEST_ASSERT_EQUAL_STRING("sci-fi", entries[0].name);
    TEST_ASSERT_EQUAL_STRING("alpha.txt", entries[1].name);
    TEST_ASSERT_EQUAL_STRING("zeta.txt", entries[2].name);

    // OS system directories and files (Windows/macOS/Android/Linux) are hidden on user roots & SD
    MemoryVfsBackend sdClean;
    vfs::MountTable vfs2;
    TEST_ASSERT_TRUE(vfs2.mount("/", &flash, false));
    TEST_ASSERT_TRUE(vfs2.mount("/mnt/mmcblk0p1", &sdClean, false));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/System Volume Information"));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/$RECYCLE.BIN"));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/RECYCLER"));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/LOST.DIR"));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/lost+found"));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/__MACOSX"));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/FOUND.000"));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/.Spotlight-V100"));
    TEST_ASSERT_TRUE(vfs2.mkdir("/mnt/mmcblk0p1/Novels"));
    TEST_ASSERT_TRUE(vfs2.writeAll("/mnt/mmcblk0p1/Thumbs.db", body, 1u));
    TEST_ASSERT_TRUE(vfs2.writeAll("/mnt/mmcblk0p1/desktop.ini", body, 1u));
    TEST_ASSERT_TRUE(vfs2.writeAll("/mnt/mmcblk0p1/.DS_Store", body, 1u));
    TEST_ASSERT_TRUE(vfs2.writeAll("/mnt/mmcblk0p1/book.txt", body, 1u));

    vfs::FileBrowser browser2(vfs2);
    core::VfsDirEntry sdEntries[16]{};
    const size_t sdN = browser2.list("/mnt/mmcblk0p1", sdEntries, 16);
    TEST_ASSERT_EQUAL_UINT(2u, sdN);
    TEST_ASSERT_TRUE(sdEntries[0].isDir);
    TEST_ASSERT_EQUAL_STRING("Novels", sdEntries[0].name);
    TEST_ASSERT_FALSE(sdEntries[1].isDir);
    TEST_ASSERT_EQUAL_STRING("book.txt", sdEntries[1].name);

    // When showSystemFiles is enabled, hidden/OS system entries are visible,
    // while protected FHS roots (/etc, /usr, /var) remain isolated.
    const size_t sdAllN = browser2.list("/mnt/mmcblk0p1", sdEntries, 16, nullptr, true);
    TEST_ASSERT_EQUAL_UINT(13u, sdAllN);
    TEST_ASSERT_EQUAL_UINT(0u, browser2.list("/etc", sdEntries, 16, nullptr, true));
    TEST_ASSERT_EQUAL_UINT(0u, browser2.list("/usr/fonts", sdEntries, 16, nullptr, true));
}

void test_fat32_fsinfo_parsing_and_scan_metadata() {
    auto put32 = [](uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>(v);
        p[1] = static_cast<uint8_t>(v >> 8u);
        p[2] = static_cast<uint8_t>(v >> 16u);
        p[3] = static_cast<uint8_t>(v >> 24u);
    };

    uint8_t fsi[512]{};
    put32(fsi + 0u, 0x41615252u);
    put32(fsi + 484u, 0x61417272u);
    put32(fsi + 488u, 12345u);
    put32(fsi + 508u, 0xAA550000u);

    uint32_t out = 0u;
    TEST_ASSERT_TRUE(vfs::parseFat32FsInfoFreeClusters(fsi, 100000u, out));
    TEST_ASSERT_EQUAL_UINT32(12345u, out);

    // Unknown free count (0xFFFFFFFF) must be rejected.
    put32(fsi + 488u, 0xFFFFFFFFu);
    TEST_ASSERT_FALSE(vfs::parseFat32FsInfoFreeClusters(fsi, 100000u, out));

    // Free count exceeding total cluster count must be rejected.
    put32(fsi + 488u, 100001u);
    TEST_ASSERT_FALSE(vfs::parseFat32FsInfoFreeClusters(fsi, 100000u, out));

    // Corrupted signatures must be rejected.
    put32(fsi + 488u, 12345u);
    fsi[0] = 0x00u;
    TEST_ASSERT_FALSE(vfs::parseFat32FsInfoFreeClusters(fsi, 100000u, out));
    put32(fsi + 0u, 0x41615252u);
    fsi[484] = 0x00u;
    TEST_ASSERT_FALSE(vfs::parseFat32FsInfoFreeClusters(fsi, 100000u, out));
    put32(fsi + 484u, 0x61417272u);
    fsi[511] = 0x00u;
    TEST_ASSERT_FALSE(vfs::parseFat32FsInfoFreeClusters(fsi, 100000u, out));

    // scanPartitionTable extracts BPB_FSInfo for FAT32 and leaves 0 for FAT16.
    FakeSectorReader r;
    r.mbrEntry(0u, 0u, 0x0Cu, 2048u, 200000u);
    uint8_t* b32 = r.sector(2048u);
    b32[0] = 0xEB; b32[11] = 0x00; b32[12] = 0x02; b32[13] = 1;
    b32[14] = 32; b32[15] = 0;  // reserved = 32
    b32[16] = 2; b32[21] = 0xF8;
    put32(b32 + 32u, 200000u);
    put32(b32 + 36u, 1600u);    // fatSize32
    put32(b32 + 44u, 2u);       // rootCluster
    b32[48] = 1; b32[49] = 0;   // BPB_FSInfo = 1
    b32[510] = 0x55; b32[511] = 0xAA;

    r.mbrEntry(0u, 1u, 0x06u, 300000u, 20000u);
    r.fatBoot(300000u, "FAT16");

    uint8_t scratch[512]{};
    vfs::PartitionScan scan{};
    TEST_ASSERT_TRUE(vfs::scanPartitionTable(r, scratch, scan));
    TEST_ASSERT_EQUAL_UINT8(2u, scan.count);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(vfs::PartitionFsKind::kFat32),
                            static_cast<uint8_t>(scan.parts[0].fs));
    TEST_ASSERT_EQUAL_UINT16(1u, scan.parts[0].fsInfoSector);
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(vfs::PartitionFsKind::kFat16),
                            static_cast<uint8_t>(scan.parts[1].fs));
    TEST_ASSERT_EQUAL_UINT16(0u, scan.parts[1].fsInfoSector);
}

void test_decode_gb2312_sfn_to_utf8() {
    // "电子书" in GB2312: B5 E7 D7 D3 CA E9
    const char gbkDir[] = "\xB5\xE7\xD7\xD3\xCA\xE9";
    char out[32]{};
    TEST_ASSERT_TRUE(vfs::decodeGb2312ToUtf8(gbkDir, sizeof(gbkDir) - 1u, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("\xE7\x94\xB5\xE5\xAD\x90\xE4\xB9\xA6", out);

    // Mixed GB2312 + ASCII extension: "小说.txt" (D0 A1 CB B5 .txt)
    const char gbkFile[] = "\xD0\xA1\xCB\xB5.txt";
    TEST_ASSERT_TRUE(vfs::decodeGb2312ToUtf8(gbkFile, sizeof(gbkFile) - 1u, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("\xE5\xB0\x8F\xE8\xAF\xB4.txt", out);

    // Pure ASCII returns false (no GB2312 pair needed)
    TEST_ASSERT_FALSE(vfs::decodeGb2312ToUtf8("books", 5u, out, sizeof(out)));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_fhs_path_normalization_and_isolation);
    RUN_TEST(test_mount_table_longest_prefix_and_readonly_sd);
    RUN_TEST(test_sd_image_path_never_reads_internal_file_when_card_is_absent);
    RUN_TEST(test_partition_table_mbr_ebr_superfloppy_gpt_and_limit);
    RUN_TEST(test_fat32_and_fat16_volume_labels);
    RUN_TEST(test_file_browser_lists_mounted_partitions_in_lba_order);
    RUN_TEST(test_record_store_atomic_replace_and_backup_recovery);
    RUN_TEST(test_record_store_routes_normalized_names_again_after_mount_changes);
    RUN_TEST(test_record_store_suffixes_fit_maximum_path_and_failed_rebind_clears_path);
    RUN_TEST(test_streamed_directory_keeps_complete_names_beyond_sixteen_entries);
    RUN_TEST(test_file_browser_hides_system_dirs_and_sorts);
    RUN_TEST(test_fat32_fsinfo_parsing_and_scan_metadata);
    RUN_TEST(test_decode_gb2312_sfn_to_utf8);
    return UNITY_END();
}
