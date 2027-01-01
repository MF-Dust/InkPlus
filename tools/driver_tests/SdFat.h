#pragma once
#include "FS.h"
#include "SDFS.h"
#include "utf8.h"
#include <set>
#include <cstdint>
#include <cstring>

using oflag_t = int;
enum {
    O_RDONLY = 0,
    O_WRONLY = 1,
    O_CREAT = 0x10,
    O_EXCL = 0x40,
};
enum { SHARED_SPI = 1 };

struct SdSpiConfig {
    static inline uint32_t lastFrequencyHz = 0u;
    SdSpiConfig(int, int, uint32_t frequencyHz) { lastFrequencyHz = frequencyHz; }
};

struct cid_t {
    uint8_t raw[16]{};
};

struct BlockDeviceInterface {
    virtual ~BlockDeviceInterface() {}
    virtual bool isBusy() = 0;
    virtual bool readSector(uint32_t sector, uint8_t* dst) = 0;
    virtual bool readSectors(uint32_t sector, uint8_t* dst, size_t ns) = 0;
    virtual uint32_t sectorCount() = 0;
    virtual bool syncDevice() = 0;
    virtual bool writeSector(uint32_t sector, const uint8_t* src) = 0;
    virtual bool writeSectors(uint32_t sector, const uint8_t* src, size_t ns) = 0;
};

inline void putLe32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

struct SdSpiCard {
    static inline uint32_t readSectorCalls = 0u;
    static inline uint32_t readCidCalls = 0u;
    static inline uint8_t cardId = 0x42;
    static inline bool fat32Mode = false;
    static inline uint32_t fsInfoFreeClusters = 700u;
    bool begin(SdSpiConfig) { return SPI.present; }
    bool readSector(uint32_t sector, uint8_t* dst) {
        if (!SPI.present) return false;
        ++readSectorCalls;
        std::memset(dst, 0, 512);
        if (sector == 0) {
            // MBR primary partition 1: type 0x0B/0x0C, start LBA 2048.
            dst[446 + 4] = fat32Mode ? 0x0Cu : 0x0Bu;
            putLe32(dst + 446 + 8, 2048u);
            putLe32(dst + 446 + 12, fat32Mode ? 200000u : 20000u);
            dst[510] = 0x55;
            dst[511] = 0xAA;
        } else if (sector == 2048u) {
            dst[0] = 0xEB;
            dst[11] = 0x00; dst[12] = 0x02;  // 512 bytes/sector
            dst[13] = 1;                     // sectors/cluster
            dst[21] = 0xF8;
            if (fat32Mode) {
                dst[14] = 32; dst[15] = 0;   // reserved
                dst[16] = 2;                 // FAT count
                putLe32(dst + 32, 200000u);  // total sectors
                putLe32(dst + 36, 1600u);    // FAT32 size
                putLe32(dst + 44, 2u);       // root cluster
                dst[48] = 1; dst[49] = 0;    // BPB_FSInfo = 1
            } else {
                dst[14] = 1; dst[15] = 0;    // reserved
                dst[16] = 1;                 // FAT count
                dst[17] = 0x00; dst[18] = 0x02;  // 512 root entries
                dst[22] = 20; dst[23] = 0;       // FAT size (16-bit)
                putLe32(dst + 32, 20000u);       // total sectors
            }
            dst[510] = 0x55;
            dst[511] = 0xAA;
        } else if (fat32Mode && sector == 2049u) {
            putLe32(dst + 0, 0x41615252u);
            putLe32(dst + 484, 0x61417272u);
            putLe32(dst + 488, fsInfoFreeClusters);
            putLe32(dst + 508, 0xAA550000u);
        } else if (!fat32Mode && sector == 2069u) {
            std::memcpy(dst, "TESTVOL    ", 11);
            dst[11] = 0x08;
        } else if (fat32Mode && sector == 2048u + 32u + 3200u) {
            std::memcpy(dst, "FAT32VOL   ", 11);
            dst[11] = 0x08;
        }
        return true;
    }
    bool readSectors(uint32_t sector, uint8_t* dst, size_t ns) {
        for (size_t i = 0; i < ns; ++i) {
            if (!readSector(sector + i, dst + i * 512)) return false;
        }
        return true;
    }
    uint32_t sectorCount() { return SPI.present ? 20000u : 0u; }
    bool writeSector(uint32_t, const uint8_t*) { return SPI.present; }
    bool writeSectors(uint32_t, const uint8_t*, size_t ns) { return SPI.present && ns > 0; }
    bool syncDevice() { return SPI.present; }
    bool isBusy() { return !SPI.present; }
    bool readCID(cid_t* cid) {
        ++readCidCalls;
        if (!SPI.present || !cid) return false;
        std::memset(cid, cardId, sizeof(*cid));
        return true;
    }
};

struct FatVolume;
struct FatFile {
    static inline bool full = false, failSync = false, failClose = false;
    static inline size_t maxWrite = SIZE_MAX;
    static inline int handles = 0;
    static inline std::set<String> directories{"/"};
    String name;
    uint32_t pos = 0u;
    uint16_t index = 0u;
    bool writable = false;
    explicit operator bool() const { return !name.empty(); }
    String child(const char* leaf) const { return (name == "/" ? name : name + "/") + leaf; }
    bool open(FatVolume* vol, const char* path, int flags);
    bool open(FatFile* parent, const char* leaf, int flags) {
        return parent->isDir() && open(static_cast<FatVolume*>(nullptr), parent->child(leaf).c_str(), flags);
    }
    bool openRoot(FatVolume* vol) { return open(vol, "/", O_RDONLY); }
    bool openNext(FatFile* parent, int flags) {
        if (!SPI.present || !parent->isDir()) return false;
        uint16_t i = 0u;
        for (const auto& item : files) {
            const String& path = item.first;
            if (path.substr(0, path.rfind('/') + 1) != parent->child("")) continue;
            if (i++ < parent->pos) continue;
            index = i - 1;
            parent->pos = i;
            name = path;
            pos = 0u;
            writable = flags & O_WRONLY;
            ++handles;
            return true;
        }
        return false;
    }
    uint16_t dirIndex() const { return index; }
    void rewind() { pos = 0u; }
    bool isLFN() const { return gfx::isValidUtf8(name.data(), name.size()); }
    bool isDir() const { return directories.count(name) != 0; }
    bool mkdir(FatFile* parent, const char* leaf, bool) {
        return parent->isDir() && directories.insert(parent->child(leaf)).second;
    }
    bool rmdir() { return isDir() && name != "/" && directories.erase(name); }
    bool remove() { return writable && SDFS.remove(name.c_str()); }
    bool rename(FatFile* parent, const char* leaf);
    bool isSystem() const { return false; }
    bool isHidden() const { return false; }
    bool contiguousRange(uint32_t*, uint32_t*) { return false; }
    uint32_t curPosition() const { return pos; }
    uint32_t fileSize() const { return files.count(name) ? static_cast<uint32_t>(files.at(name).size()) : 0u; }
    bool seekSet(uint32_t p) { pos = p; return true; }
    int read(void* dst, size_t n) {
        if (!SPI.present || !files.count(name)) return -1;
        const String& data = files.at(name);
        if (pos >= data.size()) return 0;
        const size_t avail = data.size() - pos;
        const size_t len = n < avail ? n : avail;
        if (len > 0) std::memcpy(dst, data.data() + pos, len);
        pos += static_cast<uint32_t>(len);
        return static_cast<int>(len);
    }
    size_t write(const uint8_t* data, size_t n) {
        if (full || !SPI.present || n > maxWrite) return 0;
        files.at(name).append(reinterpret_cast<const char*>(data), n);
        return n;
    }
    bool sync() { return !failSync; }
    bool close() {
        if (name.empty()) return true;
        --handles;
        name.clear();
        return !failClose;
    }
    size_t getName(char* out, size_t cap) const {
        const String leaf = name.substr(name.rfind('/') + 1);
        const size_t len = leaf.size();
        if (out && cap > 0) {
            const size_t copy = len < cap - 1 ? len : cap - 1;
            std::memcpy(out, leaf.data(), copy);
            out[copy] = '\0';
        }
        return len;
    }
};

struct FatVolume {
    static inline uint32_t beginCalls = 0u;
    bool begin(BlockDeviceInterface*, bool = true, uint8_t = 1) {
        ++beginCalls;
        return SPI.present;
    }
    bool exists(const char* path) { return files.count(path) != 0; }
    bool mkdir(const char*) { return false; }
    bool rmdir(const char*) { return false; }
    bool remove(const char* path) {
        if (SDFS.failRemove) return false;
        return files.erase(path) != 0;
    }
    bool rename(const char* from, const char* to) {
        if (!exists(from) || exists(to)) return false;
        if (SDFS.failPublish && String(from).find(".part") != String::npos) return false;
        if (SDFS.failRollback && String(from).find(".old") != String::npos) return false;
        files[to] = files.at(from);
        const bool savedFail = SDFS.failRemove;
        SDFS.failRemove = false;
        const bool ok = remove(from);
        SDFS.failRemove = savedFail;
        return ok;
    }
    static inline uint32_t freeClusterCountCalls = 0u;
    uint32_t bytesPerCluster() const { return 512u; }
    uint32_t clusterCount() const { return 1000u; }
    int32_t freeClusterCount() {
        ++freeClusterCountCalls;
        return 500;
    }
};

inline bool FatFile::open(FatVolume*, const char* path, int flags) {
    if (!SPI.present || !path || !gfx::isValidUtf8(path, std::strlen(path))) return false;
    if (flags & O_CREAT) {
        if (!(flags & O_EXCL) || directories.count(path) || !files.emplace(path, "").second) return false;
    } else if (!files.count(path) && !directories.count(path)) {
        return false;
    }
    name = path;
    pos = 0u;
    writable = flags & O_WRONLY;
    ++handles;
    return true;
}

inline bool FatFile::rename(FatFile* parent, const char* leaf) {
    return parent->isDir() && FatVolume{}.rename(name.c_str(), parent->child(leaf).c_str());
}
