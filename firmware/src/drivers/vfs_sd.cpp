#include "vfs_sd.h"

#include "boards/board_select.h"
#include "fhs_paths.h"
#include "platform/platform_hal.h"

#if INKSLIP_TARGET_EMBEDDED
#include <Arduino.h>
#include <SPI.h>
#if defined(FIRMWARE_TARGET_ESP8266)
#include <SdFat.h>
#else
#include <SD.h>
#endif
#include <cstdio>
#include <cstring>
#include <new>

#include "partition_table.h"
#include "utf8.h"

namespace drivers {

#if defined(FIRMWARE_TARGET_ESP8266)

namespace {

constexpr uint8_t kVolumeCacheSlots = 2u;

uint8_t probeSdCmd0(int8_t csPin) {
    if (csPin < 0) return 0xFFu;
    SPI.beginTransaction(SPISettings(400000, MSBFIRST, SPI_MODE0));
    for (uint8_t i = 0; i < 10; ++i) SPI.transfer(0xFF);
    uint8_t r1 = 0xFF;
    for (uint8_t attempt = 0; attempt < 8; ++attempt) {
        digitalWrite(csPin, LOW);
        SPI.transfer(0xFF);
        SPI.transfer(0x40);
        SPI.transfer(0x00);
        SPI.transfer(0x00);
        SPI.transfer(0x00);
        SPI.transfer(0x00);
        SPI.transfer(0x95);
        r1 = 0xFF;
        for (uint8_t i = 0; i < 16; ++i) {
            r1 = SPI.transfer(0xFF);
            if ((r1 & 0x80u) == 0u) break;
        }
        digitalWrite(csPin, HIGH);
        SPI.transfer(0xFF);
        if (r1 == 0x01u) break;
        delay(5);
    }
    SPI.endTransaction();
    return r1;
}

bool probeSdCmd13(int8_t csPin) {
    if (csPin < 0) return false;
    SPI.beginTransaction(SPISettings(400000u, MSBFIRST, SPI_MODE0));
    digitalWrite(csPin, LOW);
    SPI.transfer(0xFFu);
    SPI.transfer(0x40u | 13u);
    SPI.transfer(0x00u);
    SPI.transfer(0x00u);
    SPI.transfer(0x00u);
    SPI.transfer(0x00u);
    SPI.transfer(0xFFu);
    uint8_t r1 = 0xFFu;
    for (uint8_t i = 0; i < 16u; ++i) {
        r1 = SPI.transfer(0xFFu);
        if ((r1 & 0x80u) == 0u) break;
    }
    if ((r1 & 0x80u) == 0u) (void)SPI.transfer(0xFFu);
    digitalWrite(csPin, HIGH);
    SPI.transfer(0xFFu);
    SPI.endTransaction();
    return (r1 & 0x80u) == 0u;
}

void sendCmd16BlockLen512(uint8_t csPin) {
    SPI.beginTransaction(SPISettings(400000u, MSBFIRST, SPI_MODE0));
    digitalWrite(csPin, LOW);
    SPI.transfer(0xFFu);
    SPI.transfer(0x40u | 16u);
    SPI.transfer(0x00u);
    SPI.transfer(0x00u);
    SPI.transfer(0x02u);
    SPI.transfer(0x00u);
    SPI.transfer(0xFFu);
    for (uint8_t i = 0; i < 16u; ++i) {
        if ((SPI.transfer(0xFFu) & 0x80u) == 0u) break;
    }
    digitalWrite(csPin, HIGH);
    SPI.transfer(0xFFu);
    SPI.endTransaction();
}

bool isFatKind(vfs::PartitionFsKind fs) {
    return fs == vfs::PartitionFsKind::kFat12 || fs == vfs::PartitionFsKind::kFat16 ||
           fs == vfs::PartitionFsKind::kFat32;
}

}  // namespace

struct VfsSd::Impl {
    struct LbaBlockDevice final : public BlockDeviceInterface {
        SdSpiCard* card = nullptr;
        uint32_t startLba = 0u;
        uint32_t count = 0u;

        bool isBusy() override { return card ? card->isBusy() : true; }
        bool readSector(uint32_t sector, uint8_t* dst) override {
            if (!card || sector >= count) return false;
            return card->readSector(startLba + sector, dst);
        }
        bool readSectors(uint32_t sector, uint8_t* dst, size_t ns) override {
            if (!card || sector >= count || ns > count - sector) return false;
            return card->readSectors(startLba + sector, dst, ns);
        }
        uint32_t sectorCount() override { return count; }
        bool syncDevice() override { return card ? card->syncDevice() : false; }
        bool writeSector(uint32_t sector, const uint8_t* src) override {
            if (!card || sector >= count) return false;
            return card->writeSector(startLba + sector, src);
        }
        bool writeSectors(uint32_t sector, const uint8_t* src, size_t ns) override {
            if (!card || sector >= count || ns > count - sector) return false;
            return card->writeSectors(startLba + sector, src, ns);
        }
    };

    struct ScanReader final : public vfs::ISectorReader {
        explicit ScanReader(const LbaBlockDevice* d) : dev(d) {}
        const LbaBlockDevice* dev = nullptr;
        uint32_t sectorCount() const override { return dev ? dev->count : 0u; }
        bool readSector(uint32_t lba, uint8_t* dst) const override {
            if (!dev || !dev->card || lba >= dev->count) return false;
            return dev->card->readSector(dev->startLba + lba, dst);
        }
    };

    struct Backend final : public core::IVfsBackend {
        Impl* owner = nullptr;
        uint8_t number = 0u;

        bool isMounted() const override;
        bool isReadOnly() const override;
        core::VfsStat stat(const char* relPath) const override;
        size_t readAt(const char* relPath, uint32_t offset, uint8_t* dst, size_t len) const override;
        bool writeAll(const char* relPath, const uint8_t* data, size_t len) override;
        bool writeNew(const char* relPath, const uint8_t* data, size_t len) override;
        core::IStreamWriter* openWriteStream(const char* relPath) override;
        bool mkdir(const char* relPath) override;
        bool remove(const char* relPath) override;
        bool rename(const char* oldRelPath, const char* newRelPath) override;
        size_t listDir(const char* relPath, core::VfsDirEntry* out, size_t maxEntries) const override;
        size_t listDirStream(const char* relPath, core::DirEntryVisitor visitor, void* user,
                             size_t maxEntries) const override;
        core::StorageStats storageStats() const override;
    };

    struct VolumeSlot {
        FatVolume* vol = nullptr;
        LbaBlockDevice dev{};
        uint8_t number = 0u;
        uint32_t lastUse = 0u;
    };

    struct CachedReadFile {
        FatFile file{};
        uint8_t number = 0u;
        uint32_t fileSize = 0u;
        uint32_t bgnLba = 0u;
        uint32_t endLba = 0u;
        uint32_t lastUse = 0u;
        char path[vfs::MountTable::kMaxPathLen]{};
        bool open = false;
        bool contiguous = false;
        bool valid = false;
    };
    static constexpr uint8_t kReadCacheSlots = 2u;

    class StreamWriter final : public core::IStreamWriter {
    public:
        bool open(Impl* owner, uint8_t partNumber, const char* relPath, bool upload);
        bool write(const uint8_t* data, size_t len) override;
        bool commit() override { return commit(true); }
        bool commit(bool allowReplace);
        void abort() override;
        bool pendingAbort() const { return state_ == State::kAborting; }
        bool idle() const { return state_ == State::kIdle; }
        uint8_t number() const { return number_; }

    private:
        enum class State : uint8_t { kIdle, kWriting, kAborting };
        bool publishLocked(FatVolume* vol, bool allowReplace);
        void discardLocked(FatVolume* vol);

        Impl* owner_ = nullptr;
        int8_t slot_ = -1;
        uint8_t number_ = 0u;
        FatFile file_{};
        char path_[vfs::MountTable::kMaxPathLen]{};
        char part_[vfs::MountTable::kMaxPathLen + 8u]{};
        uint32_t bytes_ = 0u;
        State state_ = State::kIdle;
        uint8_t removeRetries_ = 0u;
    };

    Impl(BusManager& b, vfs::MountTable& mounts, uint32_t hz, bool ro)
        : bus(b), vfs(mounts), maxFreqHz(hz), readOnly(ro) {}

    BusManager& bus;
    vfs::MountTable& vfs;
    const uint32_t maxFreqHz;
    uint32_t mountHz = 0u;
    bool readOnly = true;
    bool cardReady = false;
    bool cardLost = false;
    bool tableReady = false;
    bool hasCardCid_ = false;
    cid_t cardCid_{};
    uint32_t tableSig = 0u;
    mutable uint32_t maxReadUs = 0u;
    uint32_t useCounter = 0u;

    SdSpiCard card_{};
    VolumeSlot slots[kVolumeCacheSlots]{};
    int8_t activeWriterSlot_ = -1;
    StreamWriter writer_{};

    core::PartitionInfo info[vfs::kMaxPartitionDescriptors]{};
    bool freeStatsValid[vfs::kMaxPartitionDescriptors]{};
    uint16_t fsInfoSector[vfs::kMaxPartitionDescriptors]{};
    bool fsInfoDirty[vfs::kMaxPartitionDescriptors]{};
    uint8_t infoCount = 0u;
    Backend backends[vfs::kMaxPartitionDescriptors]{};
    uint8_t sector[512]{};
    FatFile readFile_{};
    FatFile dirFile_{};
    FatFile entFile_{};
    FatFile walkCur_{};
    FatFile walkNext_{};
    CachedReadFile readCache_[kReadCacheSlots]{};
    uint32_t readCacheCounter_ = 0u;
    uint8_t readSectorBuf_[512]{};
    uint32_t readSectorLba_ = 0u;
    bool readSectorValid_ = false;

    void closeReadCacheSlotLocked(uint8_t idx) {
        if (idx >= kReadCacheSlots) return;
        if (readCache_[idx].open) {
            readCache_[idx].file.close();
            readCache_[idx].open = false;
        }
        readCache_[idx].number = 0u;
        readCache_[idx].fileSize = 0u;
        readCache_[idx].bgnLba = 0u;
        readCache_[idx].endLba = 0u;
        readCache_[idx].lastUse = 0u;
        readCache_[idx].path[0] = '\0';
        readCache_[idx].contiguous = false;
        readCache_[idx].valid = false;
    }

    void closeReadCacheLocked() {
        for (uint8_t i = 0u; i < kReadCacheSlots; ++i) closeReadCacheSlotLocked(i);
        readSectorValid_ = false;
    }

    void closeReadHandlesKeepContiguousLocked() {
        for (uint8_t i = 0u; i < kReadCacheSlots; ++i) {
            if (readCache_[i].open) {
                readCache_[i].file.close();
                readCache_[i].open = false;
            }
            if (!readCache_[i].contiguous) {
                closeReadCacheSlotLocked(i);
            }
        }
    }

    void closeReadCacheForPartitionLocked(uint8_t number) {
        for (uint8_t i = 0u; i < kReadCacheSlots; ++i) {
            if (readCache_[i].valid && readCache_[i].number == number) {
                closeReadCacheSlotLocked(i);
            }
        }
        readSectorValid_ = false;
    }

    bool readContiguousLocked(uint32_t bgnLba, uint32_t endLba, uint32_t offset,
                              uint8_t* dst, size_t len) {
        size_t done = 0u;
        while (done < len) {
            const uint32_t cur = offset + static_cast<uint32_t>(done);
            const uint32_t lba = bgnLba + (cur >> 9u);
            if (lba > endLba) return false;
            if (!readSectorValid_ || readSectorLba_ != lba) {
                if (!card_.readSector(lba, readSectorBuf_)) {
                    readSectorValid_ = false;
                    return false;
                }
                readSectorLba_ = lba;
                readSectorValid_ = true;
            }
            const size_t secOff = static_cast<size_t>(cur & 511u);
            size_t chunk = 512u - secOff;
            if (chunk > len - done) chunk = len - done;
            std::memcpy(dst + done, readSectorBuf_ + secOff, chunk);
            done += chunk;
        }
        return true;
    }

    int findInfoByNumber(uint8_t number) const {
        for (uint8_t i = 0u; i < infoCount; ++i) {
            if (info[i].number == number) return static_cast<int>(i);
        }
        return -1;
    }

    bool probeCardAliveLocked() {
        if (!cardReady) return false;
        if (probeSdCmd13(board::kPinSdCs)) return true;
        closeReadCacheLocked();
        cardLost = true;
        cardReady = false;
        tableReady = false;
        hasCardCid_ = false;
        return false;
    }

    void unmountSlotLocked(uint8_t idx) {
        if (idx >= kVolumeCacheSlots) return;
        if (slots[idx].number != 0u) {
            closeReadCacheForPartitionLocked(slots[idx].number);
        }
        if (slots[idx].vol) {
            delete slots[idx].vol;
            slots[idx].vol = nullptr;
        }
        slots[idx].number = 0u;
        slots[idx].lastUse = 0u;
        slots[idx].dev = {};
    }

    void unmountVolumesLocked() {
        for (uint8_t i = 0u; i < kVolumeCacheSlots; ++i) unmountSlotLocked(i);
        activeWriterSlot_ = -1;
    }

    void unmountVfsMountsLocked() {
        for (uint8_t i = 0u; i < infoCount; ++i) {
            if (info[i].state == core::PartitionState::kMounted) (void)vfs.unmount(info[i].path);
        }
    }

    void clearAllLocked() {
        closeReadCacheLocked();
        unmountVolumesLocked();
        unmountVfsMountsLocked();
        for (uint8_t i = 0u; i < vfs::kMaxPartitionDescriptors; ++i) {
            info[i] = {};
            freeStatsValid[i] = false;
            fsInfoSector[i] = 0u;
            fsInfoDirty[i] = false;
            backends[i].owner = this;
            backends[i].number = 0u;
        }
        infoCount = 0u;
        tableSig = 0u;
        tableReady = false;
        hasCardCid_ = false;
    }

    bool initCardLocked(bool alreadyReset) {
        if constexpr (!board::kHasSdSlot || board::kPinSdCs < 0) return false;
        const uint32_t ladder[3] = {board::kSdFreqHighHz, board::kSdFreqMidHz, board::kSdFreqLowHz};
        for (uint32_t hz : ladder) {
            if (hz > maxFreqHz) continue;
            if (!alreadyReset && probeSdCmd0(board::kPinSdCs) != 0x01u) return false;
            alreadyReset = false;
            SdSpiConfig cfg(board::kPinSdCs, SHARED_SPI, hz);
            if (card_.begin(cfg)) {
                mountHz = hz;
                cardReady = true;
                cardLost = false;
                return true;
            }
            sendCmd16BlockLen512(static_cast<uint8_t>(board::kPinSdCs));
        }
        return false;
    }

    int8_t ensureSlotLocked(uint8_t number, bool allowEvict) {
        if (!tableReady || cardLost) return -1;
        for (uint8_t i = 0u; i < kVolumeCacheSlots; ++i) {
            if (slots[i].vol && slots[i].number == number) {
                slots[i].lastUse = ++useCounter;
                return static_cast<int8_t>(i);
            }
        }
        const int infoIdx = findInfoByNumber(number);
        if (infoIdx < 0 || info[infoIdx].state != core::PartitionState::kMounted) return -1;
        int8_t chosen = -1;
        for (uint8_t i = 0u; i < kVolumeCacheSlots; ++i) {
            if (!slots[i].vol) {
                chosen = static_cast<int8_t>(i);
                break;
            }
        }
        if (chosen < 0 && allowEvict) {
            uint32_t oldest = UINT32_MAX;
            for (uint8_t i = 0u; i < kVolumeCacheSlots; ++i) {
                if (activeWriterSlot_ == static_cast<int8_t>(i)) continue;
                if (slots[i].lastUse < oldest) {
                    oldest = slots[i].lastUse;
                    chosen = static_cast<int8_t>(i);
                }
            }
        }
        if (chosen < 0) return -1;
        unmountSlotLocked(static_cast<uint8_t>(chosen));
        FatVolume* vol = new (std::nothrow) FatVolume();
        if (!vol) return -1;
        slots[chosen].dev.card = &card_;
        slots[chosen].dev.startLba = info[infoIdx].startLba;
        slots[chosen].dev.count = info[infoIdx].sectorCount;
        if (!vol->begin(&slots[chosen].dev, false, 0u)) {
            delete vol;
            slots[chosen] = {};
            return -1;
        }
        slots[chosen].vol = vol;
        slots[chosen].number = number;
        slots[chosen].lastUse = ++useCounter;
        return chosen;
    }

    void updateCapacityLocked(uint8_t infoIdx, FatVolume* vol) {
        if (infoIdx >= infoCount || !vol) return;
        core::PartitionInfo& p = info[infoIdx];
        p.totalBytes = static_cast<uint64_t>(vol->clusterCount()) * vol->bytesPerCluster();
        p.readOnly = readOnly;
    }

    // freeClusterCount() scans the entire FAT table on SdFat without
    // MAINTAIN_FREE_CLUSTER_COUNT. Use FAT32 FSInfo in O(1) when available
    // and clean; fall back to full FAT scan otherwise.
    bool updateFreeStatsLocked(uint8_t infoIdx, FatVolume* vol) {
        if (infoIdx >= infoCount || !vol) return false;
        updateCapacityLocked(infoIdx, vol);
        if (freeStatsValid[infoIdx]) return true;
        if (fsInfoSector[infoIdx] > 0u && !fsInfoDirty[infoIdx]) {
            const uint32_t fsiLba = info[infoIdx].startLba + fsInfoSector[infoIdx];
            uint32_t fsiFree = 0u;
            if (card_.readSector(fsiLba, sector) &&
                vfs::parseFat32FsInfoFreeClusters(sector, vol->clusterCount(), fsiFree)) {
                info[infoIdx].freeBytes =
                    static_cast<uint64_t>(fsiFree) * vol->bytesPerCluster();
                freeStatsValid[infoIdx] = true;
                return true;
            }
        }
        const int32_t freeClusters = vol->freeClusterCount();
        if (freeClusters < 0) {
            info[infoIdx].freeBytes = 0u;
            return false;
        }
        info[infoIdx].freeBytes =
            static_cast<uint64_t>(static_cast<uint32_t>(freeClusters)) * vol->bytesPerCluster();
        freeStatsValid[infoIdx] = true;
        return true;
    }

    void invalidateFreeStatsLocked(uint8_t number) {
        const int idx = findInfoByNumber(number);
        if (idx >= 0) {
            freeStatsValid[idx] = false;
            fsInfoDirty[idx] = true;  // SdFat writes do not update FAT32 FSInfo on disk.
        }
    }

    uint32_t computeTableSignature(const vfs::PartitionScan& scan, const cid_t& cid) const {
        uint32_t hash = 2166136261u;
        const auto* cidBytes = reinterpret_cast<const uint8_t*>(&cid);
        for (size_t i = 0u; i < sizeof(cid_t); ++i) {
            hash ^= cidBytes[i];
            hash *= 16777619u;
        }
        const auto mix = [&](uint8_t v) {
            hash ^= v;
            hash *= 16777619u;
        };
        mix(static_cast<uint8_t>(scan.table));
        mix(scan.count);
        for (uint8_t i = 0u; i < scan.count; ++i) {
            const auto& d = scan.parts[i];
            mix(d.number);
            mix(d.mbrType);
            mix(static_cast<uint8_t>(d.logical));
            for (uint8_t b = 0u; b < 4u; ++b) mix(static_cast<uint8_t>(d.startLba >> (b * 8u)));
            for (uint8_t b = 0u; b < 4u; ++b) mix(static_cast<uint8_t>(d.sectorCount >> (b * 8u)));
            mix(static_cast<uint8_t>(d.fs));
        }
        return hash;
    }

    bool mountInfoValidatedLocked(uint8_t infoIdx, vfs::PartitionFsKind fs) {
        if (infoIdx >= infoCount) return false;
        core::PartitionInfo& p = info[infoIdx];
        if (!isFatKind(fs)) {
            p.state = core::PartitionState::kUnsupportedFs;
            return false;
        }
        p.state = core::PartitionState::kMounted;  // temporary to allow ensureSlot
        const int8_t slot = ensureSlotLocked(p.number, true);
        if (slot < 0) {
            p.state = core::PartitionState::kMountFailed;
            return false;
        }
        updateCapacityLocked(infoIdx, slots[slot].vol);
        p.state = core::PartitionState::kMounted;
        return true;
    }

    void rebuildFromScanLocked(const vfs::PartitionScan& scan) {
        clearAllLocked();
        tableReady = true;
        infoCount = scan.count;
        for (uint8_t i = 0u; i < scan.count; ++i) {
            const auto& d = scan.parts[i];
            core::PartitionInfo& p = info[i];
            p = {};
            p.number = d.number;
            p.startLba = d.startLba;
            p.sectorCount = d.sectorCount;
            p.state = core::PartitionState::kMountFailed;
            p.readOnly = readOnly;
            (void)vfs::formatSdPartitionPath(d.number, p.path, sizeof(p.path));
            std::snprintf(p.label, sizeof(p.label), "%s", d.label);
            fsInfoSector[i] = d.fsInfoSector;
            fsInfoDirty[i] = false;
            backends[i].owner = this;
            backends[i].number = d.number;
        }
        for (uint8_t i = 0u; i < scan.count; ++i) {
            if (i >= vfs::kMaxSupportedPartitions) {
                info[i].state = core::PartitionState::kLimitExceeded;
                continue;
            }
            if (mountInfoValidatedLocked(i, scan.parts[i].fs) &&
                !vfs.mount(info[i].path, &backends[i], false)) {
                info[i].state = core::PartitionState::kMountFailed;
            }
        }
        // Mount-time validation may have evicted older cached volumes via LRU; keep <=2 cached.
    }

    bool scanAndRefreshLocked(bool alreadyReset) {
        if (!writer_.idle()) return tableReady;  // never remount during active upload
        // Fast path: if the same card is still alive in SPI mode, its partition table
        // and volume labels cannot have changed (removal powers off the card and drops SPI mode).
        if (cardReady && tableReady && hasCardCid_) {
            cid_t cid{};
            if (card_.readCID(&cid) && std::memcmp(&cid, &cardCid_, sizeof(cid_t)) == 0) {
                return true;
            }
            closeReadCacheLocked();
            cardReady = false;
            hasCardCid_ = false;
        }
        bool reinitialized = false;
        if (!cardReady) {
            if (!initCardLocked(alreadyReset)) {
                clearAllLocked();
                cardReady = false;
                tableReady = false;
                return false;
            }
            reinitialized = true;
        }
        LbaBlockDevice whole{};
        whole.card = &card_;
        whole.startLba = 0u;
        whole.count = card_.sectorCount();
        if (whole.count == 0u) {
            clearAllLocked();
            cardReady = false;
            return false;
        }
        vfs::PartitionScan scan{};
        ScanReader scanReader(&whole);
        if (!vfs::scanPartitionTable(scanReader, sector, scan)) {
            // Distinguish removed card vs unreadable/unsupported partition table on refresh.
            if (probeSdCmd13(board::kPinSdCs) == false) {
                clearAllLocked();
                cardReady = false;
                cardLost = true;
                return false;
            }
            clearAllLocked();
            return false;
        }
        if (scan.table == vfs::PartitionTableKind::kGptUnsupported ||
            scan.table == vfs::PartitionTableKind::kNone || scan.count == 0u) {
            clearAllLocked();
            tableReady = false;
            return false;
        }
        cardLost = false;
        cid_t cid{};
        const bool haveCid = card_.readCID(&cid);
        const uint32_t sig = haveCid ? computeTableSignature(scan, cid)
                                     : (2166136261u ^ static_cast<uint32_t>(scan.count));
        if (!reinitialized && tableReady && sig == tableSig && infoCount == scan.count) {
            for (uint8_t i = 0u; i < infoCount; ++i) {
                std::snprintf(info[i].label, sizeof(info[i].label), "%s", scan.parts[i].label);
            }
            if (haveCid) {
                cardCid_ = cid;
                hasCardCid_ = true;
            }
            return true;
        }
        rebuildFromScanLocked(scan);
        tableSig = sig;
        if (haveCid) {
            cardCid_ = cid;
            hasCardCid_ = true;
        }
        return tableReady;
    }

    bool hasPartition(uint8_t number) const {
        return findInfoByNumber(number) >= 0;
    }

    bool anyMounted() const {
        if (!tableReady || cardLost) return false;
        for (uint8_t i = 0u; i < infoCount; ++i) {
            if (info[i].state == core::PartitionState::kMounted) return true;
        }
        return false;
    }

    bool isPartitionAvailable(uint8_t number) const {
        if (!tableReady || cardLost) return false;
        const int idx = findInfoByNumber(number);
        return idx >= 0 && info[idx].state == core::PartitionState::kMounted;
    }

    // An OEM short name is not a UTF-8 path. For writes replay the matching
    // directory entry under the same BusGuard, bypassing the path parser.
    bool openChildLocked(FatFile& parent, const char* name, oflag_t flags, FatFile& out) {
        if (out.open(&parent, name, flags)) return true;
        // An 8.3 name cannot exceed 17 UTF-8 bytes after GB2312 conversion.
        if (!parent.isDir() || std::strlen(name) > 17u) return false;
        const char* p = name;
        while (*p && static_cast<uint8_t>(*p) < 0x80u) ++p;
        if (!*p) return false;
        parent.rewind();
        while (true) {
            const uint32_t pos = parent.curPosition();
            entFile_.close();
            if (!entFile_.openNext(&parent, O_RDONLY)) return false;
            if (entFile_.isLFN()) continue;
            char raw[16]{};
            char decoded[32]{};
            const size_t len = entFile_.getName(raw, sizeof(raw));
            if (!len || len >= sizeof(raw) || gfx::isValidUtf8(raw, len) ||
                !vfs::decodeGb2312ToUtf8(raw, len, decoded, sizeof(decoded)) ||
                std::strcmp(decoded, name) != 0) continue;
            if (flags == O_RDONLY) {
                out = entFile_;
                entFile_ = FatFile{};
                return true;
            }
            const uint16_t index = entFile_.dirIndex();
            entFile_.close();
            if (!parent.seekSet(pos) || !out.openNext(&parent, flags)) return false;
            if (out.dirIndex() == index) return true;
            out.close();
            return false;
        }
    }

    // Opens a file/dir on vol with `oflag`, falling back to segment-by-segment GB2312 SFN
    // matching when a path component is a FAT 8.3 short name without an LFN entry.
    bool openPathLocked(FatVolume* vol, const char* relPath, oflag_t oflag, FatFile& outFile) {
        if (!vol || !relPath || !relPath[0]) return false;
        outFile.close();
        if (outFile.open(vol, relPath, oflag)) return true;

        bool hasNonAscii = false;
        for (const char* p = relPath; *p; ++p) {
            if (static_cast<uint8_t>(*p) >= 0x80u) {
                hasNonAscii = true;
                break;
            }
        }
        if (!hasNonAscii) return false;

        walkCur_.close();
        walkNext_.close();
        if (!walkCur_.openRoot(vol)) return false;

        const char* p = relPath;
        bool walkedAny = false;
        char seg[vfs::MountTable::kMaxPathLen]{};
        while (*p) {
            while (*p == '/') ++p;
            if (!*p) break;
            const char* start = p;
            while (*p && *p != '/') ++p;
            const size_t segLen = static_cast<size_t>(p - start);
            if (segLen == 0u || segLen >= sizeof(seg)) {
                walkCur_.close();
                return false;
            }
            const char* tail = p;
            while (*tail == '/') ++tail;
            const bool isLast = (*tail == '\0');
            const oflag_t segFlag = isLast ? oflag : O_RDONLY;

            std::memcpy(seg, start, segLen);
            seg[segLen] = '\0';
            walkedAny = true;

            walkNext_.close();
            if (!openChildLocked(walkCur_, seg, segFlag, walkNext_)) {
                walkCur_.close();
                return false;
            }
            walkCur_.close();
            walkCur_ = walkNext_;
            walkNext_ = FatFile{};
        }
        if (!walkedAny) {
            walkCur_.close();
            return false;
        }
        outFile = walkCur_;
        walkCur_ = FatFile{};
        return true;
    }

    bool openReadOnlyLocked(FatVolume* vol, const char* relPath, FatFile& outFile) {
        return openPathLocked(vol, relPath, O_RDONLY, outFile);
    }

    // Opens the parent directory of `relPath` (resolving GB2312 SFN components) and returns
    // a pointer into `relPath` for the final leaf segment.
    bool openParentLocked(FatVolume* vol, const char* relPath, FatFile& outParent,
                          const char*& outLeaf) {
        outParent.close();
        outLeaf = nullptr;
        if (!vol || !relPath || !relPath[0]) return false;
        const char* lastSlash = std::strrchr(relPath, '/');
        if (!lastSlash || lastSlash == relPath) {
            outLeaf = (relPath[0] == '/') ? (relPath + 1) : relPath;
            return outLeaf[0] != '\0' && outParent.openRoot(vol);
        }
        const size_t parentLen = static_cast<size_t>(lastSlash - relPath);
        if (parentLen == 0u || parentLen >= vfs::MountTable::kMaxPathLen) return false;
        char parent[vfs::MountTable::kMaxPathLen]{};
        std::memcpy(parent, relPath, parentLen);
        parent[parentLen] = '\0';
        outLeaf = lastSlash + 1;
        if (outLeaf[0] == '\0') return false;
        if (!openPathLocked(vol, parent, O_RDONLY, outParent) || !outParent.isDir()) {
            outParent.close();
            return false;
        }
        return true;
    }

    // ---- backend operations ----

    core::VfsStat stat(uint8_t number, const char* relPath) {
        if (!relPath || !isPartitionAvailable(number)) return {};
        BusGuard guard(bus, BusMode::kSpiSd);
        if (!guard.acquired()) return {};
        const int8_t slot = ensureSlotLocked(number, true);
        if (slot < 0) return {};
        FatVolume* vol = slots[slot].vol;
        if (!openReadOnlyLocked(vol, relPath, readFile_)) {
            (void)probeCardAliveLocked();
            return {};
        }
        const bool isDir = readFile_.isDir();
        const uint32_t size = isDir ? 0u : static_cast<uint32_t>(readFile_.fileSize());
        readFile_.close();
        return {size, true, isDir, readOnly};
    }

    size_t readAt(uint8_t number, const char* relPath, uint32_t offset, uint8_t* dst, size_t len) {
        if (!relPath || !dst || len == 0u || !isPartitionAvailable(number)) return 0u;
        const uint32_t start = micros();
        BusGuard guard(bus, BusMode::kSpiSd);
        if (!guard.acquired()) return 0u;
        const int8_t slot = ensureSlotLocked(number, true);
        if (slot < 0) return 0u;
        FatVolume* vol = slots[slot].vol;

        const size_t pathLen = std::strlen(relPath);
        if (pathLen < sizeof(readCache_[0].path)) {
            int8_t cacheIdx = -1;
            for (uint8_t i = 0u; i < kReadCacheSlots; ++i) {
                if (readCache_[i].valid && readCache_[i].number == number &&
                    std::strcmp(readCache_[i].path, relPath) == 0) {
                    cacheIdx = static_cast<int8_t>(i);
                    break;
                }
            }
            if (cacheIdx < 0) {
                uint32_t oldest = UINT32_MAX;
                for (uint8_t i = 0u; i < kReadCacheSlots; ++i) {
                    if (!readCache_[i].valid) {
                        cacheIdx = static_cast<int8_t>(i);
                        break;
                    }
                    if (readCache_[i].lastUse < oldest) {
                        oldest = readCache_[i].lastUse;
                        cacheIdx = static_cast<int8_t>(i);
                    }
                }
                closeReadCacheSlotLocked(static_cast<uint8_t>(cacheIdx));
                CachedReadFile& entry = readCache_[cacheIdx];
                if (!openReadOnlyLocked(vol, relPath, entry.file) || entry.file.isDir()) {
                    entry.file.close();
                    (void)probeCardAliveLocked();
                    return 0u;
                }
                entry.number = number;
                entry.fileSize = static_cast<uint32_t>(entry.file.fileSize());
                std::memcpy(entry.path, relPath, pathLen + 1u);
                entry.open = true;
                entry.valid = true;
                uint32_t bgnSec = 0u;
                uint32_t endSec = 0u;
                if (entry.fileSize > 0u && entry.file.contiguousRange(&bgnSec, &endSec)) {
                    entry.bgnLba = slots[slot].dev.startLba + bgnSec;
                    entry.endLba = slots[slot].dev.startLba + endSec;
                    entry.contiguous = true;
                    entry.file.close();
                    entry.open = false;
                }
            }
            CachedReadFile& entry = readCache_[cacheIdx];
            entry.lastUse = ++readCacheCounter_;
            if (offset >= entry.fileSize) return 0u;
            const uint32_t avail = entry.fileSize - offset;
            const size_t want = (len < avail) ? len : static_cast<size_t>(avail);
            if (entry.contiguous) {
                if (!readContiguousLocked(entry.bgnLba, entry.endLba, offset, dst, want)) {
                    closeReadCacheSlotLocked(static_cast<uint8_t>(cacheIdx));
                    (void)probeCardAliveLocked();
                    return 0u;
                }
                const uint32_t elapsed = micros() - start;
                if (elapsed > maxReadUs) maxReadUs = elapsed;
                return want;
            }
            if (!entry.open && (!openReadOnlyLocked(vol, relPath, entry.file) || entry.file.isDir())) {
                closeReadCacheSlotLocked(static_cast<uint8_t>(cacheIdx));
                (void)probeCardAliveLocked();
                return 0u;
            }
            entry.open = true;
            if (entry.file.curPosition() != offset && !entry.file.seekSet(offset)) {
                closeReadCacheSlotLocked(static_cast<uint8_t>(cacheIdx));
                (void)probeCardAliveLocked();
                return 0u;
            }
            const int result = entry.file.read(dst, want);
            const size_t got = result > 0 && static_cast<size_t>(result) <= want
                                   ? static_cast<size_t>(result) : 0u;
            if (got == 0u && offset < entry.fileSize) {
                closeReadCacheSlotLocked(static_cast<uint8_t>(cacheIdx));
                (void)probeCardAliveLocked();
            }
            platform::yieldCpu();
            const uint32_t elapsed = micros() - start;
            if (elapsed > maxReadUs) maxReadUs = elapsed;
            return got;
        }

        if (!openReadOnlyLocked(vol, relPath, readFile_) || readFile_.isDir()) {
            readFile_.close();
            (void)probeCardAliveLocked();
            return 0u;
        }
        const uint32_t fileSize = static_cast<uint32_t>(readFile_.fileSize());
        if (offset > 0u && !readFile_.seekSet(offset)) {
            readFile_.close();
            (void)probeCardAliveLocked();
            return 0u;
        }
        const int result = readFile_.read(dst, len);
        readFile_.close();
        const size_t got = result > 0 && static_cast<size_t>(result) <= len
                               ? static_cast<size_t>(result) : 0u;
        if (got == 0u && offset < fileSize) (void)probeCardAliveLocked();
        platform::yieldCpu();
        const uint32_t elapsed = micros() - start;
        if (elapsed > maxReadUs) maxReadUs = elapsed;
        return got;
    }

    bool writeAll(uint8_t number, const char* relPath, const uint8_t* data, size_t len, bool allowReplace) {
        auto* w = openWrite(number, relPath, false);
        if (!w) return false;
        // Keep synchronous records on the FAT cache path. A single 1,104-byte
        // write fails on the A7 SPI model; TransferMode keeps its streaming path.
        for (size_t offset = 0; offset < len;) {
            const size_t n = len - offset < 256u ? len - offset : 256u;
            if (!data || !w->write(data + offset, n)) {
                w->abort();
                return false;
            }
            offset += n;
        }
        return writer_.commit(allowReplace);
    }

    core::IStreamWriter* openWrite(uint8_t number, const char* relPath, bool upload) {
        if (!relPath || readOnly || !isPartitionAvailable(number)) return nullptr;
        return writer_.open(this, number, relPath, upload) ? &writer_ : nullptr;
    }

    bool mkdir(uint8_t number, const char* relPath) {
        if (!relPath || readOnly || !isPartitionAvailable(number)) return false;
        BusGuard guard(bus, BusMode::kSpiSd);
        if (!guard.acquired()) return false;
        closeReadCacheForPartitionLocked(number);
        const int8_t slot = ensureSlotLocked(number, true);
        if (slot < 0) return false;
        FatVolume* vol = slots[slot].vol;
        if (openPathLocked(vol, relPath, O_RDONLY, readFile_)) {
            const bool isDir = readFile_.isDir();
            readFile_.close();
            return isDir;
        }
        const char* leaf = nullptr;
        if (!openParentLocked(vol, relPath, dirFile_, leaf)) return false;
        readFile_.close();
        const bool ok = readFile_.mkdir(&dirFile_, leaf, false);
        readFile_.close();
        dirFile_.close();
        if (ok) invalidateFreeStatsLocked(number);
        return ok;
    }

    bool remove(uint8_t number, const char* relPath) {
        if (!relPath || readOnly || !isPartitionAvailable(number)) return false;
        BusGuard guard(bus, BusMode::kSpiSd);
        if (!guard.acquired()) return false;
        closeReadCacheForPartitionLocked(number);
        const int8_t slot = ensureSlotLocked(number, true);
        if (slot < 0) return false;
        FatVolume* vol = slots[slot].vol;
        if (!openPathLocked(vol, relPath, O_RDONLY, readFile_)) return false;
        const bool isDir = readFile_.isDir();
        bool ok = false;
        if (isDir) {
            ok = readFile_.rmdir();
            readFile_.close();
        } else {
            readFile_.close();
            if (openPathLocked(vol, relPath, O_WRONLY, readFile_)) {
                ok = readFile_.remove();
                readFile_.close();
            }
        }
        if (ok) invalidateFreeStatsLocked(number);
        return ok;
    }

    bool rename(uint8_t number, const char* oldRel, const char* newRel) {
        if (!oldRel || !newRel || readOnly || !isPartitionAvailable(number)) return false;
        BusGuard guard(bus, BusMode::kSpiSd);
        if (!guard.acquired()) return false;
        closeReadCacheForPartitionLocked(number);
        const int8_t slot = ensureSlotLocked(number, true);
        if (slot < 0) return false;
        FatVolume* vol = slots[slot].vol;
        if (!openPathLocked(vol, oldRel, O_RDONLY, readFile_)) return false;
        const char* dstLeaf = nullptr;
        if (!openParentLocked(vol, newRel, dirFile_, dstLeaf)) {
            readFile_.close();
            return false;
        }
        const bool ok = readFile_.rename(&dirFile_, dstLeaf);
        readFile_.close();
        dirFile_.close();
        if (ok) invalidateFreeStatsLocked(number);
        return ok;
    }

    size_t listDirStream(uint8_t number, const char* relPath, core::DirEntryVisitor visitor,
                         void* user, size_t maxEntries) {
        if (!relPath || !visitor || maxEntries == 0u || !isPartitionAvailable(number)) return 0u;
        BusGuard guard(bus, BusMode::kSpiSd);
        if (!guard.acquired()) return 0u;
        const int8_t slot = ensureSlotLocked(number, true);
        if (slot < 0) return 0u;
        FatVolume* vol = slots[slot].vol;
        if (!openReadOnlyLocked(vol, relPath, dirFile_) || !dirFile_.isDir()) {
            dirFile_.close();
            (void)probeCardAliveLocked();
            return 0u;
        }
        size_t count = 0u;
        char full[vfs::MountTable::kMaxPathLen]{};
        char decoded[64]{};
        while (count < maxEntries) {
            entFile_.close();
            if (!entFile_.openNext(&dirFile_, O_RDONLY)) break;
            full[0] = '\0';
            // SdFat stops before an incomplete UTF-8 scalar. An overlong
            // component cannot fit with the mandatory /mnt/mmcblk0pN/ prefix.
            const size_t bytes = entFile_.getName(full, sizeof(full));
            if (!bytes || bytes + sizeof(vfs::kSdMountPrefix) + 1u >= vfs::MountTable::kMaxPathLen) {
                entFile_.close();
                ++count;
                continue;
            }
            const char* base = vfs::baseName(full);
            const size_t baseLen = std::strlen(base);
            const char* outName = base;
            if (!entFile_.isLFN() && !gfx::isValidUtf8(base, baseLen) &&
                vfs::decodeGb2312ToUtf8(base, baseLen, decoded, sizeof(decoded))) {
                // Decoded GB2312 8.3 short name to UTF-8 (openReadOnlyLocked resolves it back).
                outName = decoded;
            }
            const bool isDir = entFile_.isDir();
            const bool isHidden = entFile_.isSystem() || entFile_.isHidden();
            const uint32_t size = isDir ? 0u : static_cast<uint32_t>(entFile_.fileSize());
            entFile_.close();
            ++count;
            if (!visitor(user, outName, size, isDir, isHidden)) break;
        }
        dirFile_.close();
        if (count == 0u) (void)probeCardAliveLocked();
        platform::yieldCpu();
        return count;
    }

    size_t listDir(uint8_t number, const char* relPath, core::VfsDirEntry* out, size_t maxEntries) {
        if (!out || maxEntries == 0u) return 0u;
        struct Ctx {
            core::VfsDirEntry* out;
            size_t maxEntries;
            size_t count;
        } ctx{out, maxEntries, 0u};
        auto cb = [](void* user, const char* name, uint32_t size,
                     bool isDir, bool isHidden) -> bool {
            auto* c = static_cast<Ctx*>(user);
            if (c->count >= c->maxEntries) return false;
            c->out[c->count] = {};
            gfx::copyUtf8Truncated(c->out[c->count].name, sizeof(c->out[c->count].name), name);
            c->out[c->count].size = size;
            c->out[c->count].isDir = isDir;
            c->out[c->count].isHidden = isHidden;
            ++c->count;
            return c->count < c->maxEntries;
        };
        (void)listDirStream(number, relPath, cb, &ctx, maxEntries);
        return ctx.count;
    }

    core::StorageStats storageStats(uint8_t number) {
        if (!isPartitionAvailable(number)) return {};
        const int idx = findInfoByNumber(number);
        if (idx < 0) return {};
        if (!freeStatsValid[idx]) {
            BusGuard guard(bus, BusMode::kSpiSd);
            if (!guard.acquired()) return {0u, 0u, true, readOnly};
            const int8_t slot = ensureSlotLocked(number, true);
            if (slot >= 0) (void)updateFreeStatsLocked(static_cast<uint8_t>(idx), slots[slot].vol);
        }
        const core::PartitionInfo& p = info[idx];
        const uint64_t used = p.totalBytes >= p.freeBytes ? p.totalBytes - p.freeBytes : 0u;
        return {p.totalBytes, used, true, readOnly};
    }

    void refreshStorageStats() {
        if (!tableReady || cardLost || !writer_.idle()) return;
        bool anyMissing = false;
        for (uint8_t i = 0u; i < infoCount; ++i) {
            if (info[i].state == core::PartitionState::kMounted && !freeStatsValid[i]) {
                anyMissing = true;
                break;
            }
        }
        if (!anyMissing) return;
        BusGuard guard(bus, BusMode::kSpiSd);
        if (!guard.acquired()) return;
        for (uint8_t i = 0u; i < infoCount; ++i) {
            if (info[i].state != core::PartitionState::kMounted || freeStatsValid[i]) continue;
            const int8_t slot = ensureSlotLocked(info[i].number, true);
            if (slot >= 0) (void)updateFreeStatsLocked(i, slots[slot].vol);
        }
    }

    void setReadOnlyPolicy(bool ro) {
        if (ro && !readOnly) {
            writer_.abort();
            if (writer_.pendingAbort() && bus.waitSharedKeysReleased(1500u)) writer_.abort();
        }
        readOnly = ro;
        for (uint8_t i = 0u; i < infoCount; ++i) info[i].readOnly = ro;
    }
};

// ---- StreamWriter ----

bool VfsSd::Impl::StreamWriter::open(Impl* owner, uint8_t partNumber, const char* relPath,
                                     bool upload) {
    if (pendingAbort()) abort();
    if (state_ != State::kIdle || !owner || owner->readOnly || !relPath || !relPath[0] ||
        std::strlen(relPath) >= sizeof(path_)) return false;
    BusGuard guard(owner->bus, BusMode::kSpiSd);
    if (!guard.acquired()) return false;
    if (!owner->isPartitionAvailable(partNumber)) return false;
    const int8_t slot = owner->ensureSlotLocked(partNumber, true);
    if (slot < 0) return false;
    FatVolume* vol = owner->slots[slot].vol;
    owner->closeReadCacheForPartitionLocked(partNumber);
    std::strcpy(path_, relPath);
    const char* leaf = nullptr;
    if (!owner->openParentLocked(vol, path_, owner->dirFile_, leaf)) return false;
    // A pre-existing .part or .old can hold unrelated user data. Only
    // uploads may switch to a numbered pair. Never truncate a collision.
    const size_t len = std::strlen(leaf);
    std::memcpy(part_, leaf, len);
    bool opened = false;
    for (uint8_t i = 0; i < (upload ? 3u : 1u); ++i) {
        char* ext = part_ + len;
        if (i) {
            *ext++ = '.';
            *ext++ = static_cast<char>('0' + i);
        }
        std::strcpy(ext, ".old");
        if (owner->readFile_.open(&owner->dirFile_, part_, O_RDONLY)) {
            owner->readFile_.close();
            continue;
        }
        std::strcpy(ext, ".part");
        if (file_.open(&owner->dirFile_, part_, O_WRONLY | O_CREAT | O_EXCL)) {
            opened = true;
            break;
        }
    }
    owner->dirFile_.close();
    if (!opened) {
        (void)owner->probeCardAliveLocked();
        return false;
    }
    owner_ = owner;
    slot_ = slot;
    number_ = partNumber;
    owner_->activeWriterSlot_ = slot;
    owner_->invalidateFreeStatsLocked(partNumber);
    bytes_ = 0u;
    removeRetries_ = 2u;
    state_ = State::kWriting;
    return true;
}

bool VfsSd::Impl::StreamWriter::write(const uint8_t* data, size_t len) {
    if (state_ != State::kWriting) return false;
    if (!owner_ || owner_->readOnly || (!data && len) || len > UINT32_MAX - bytes_) {
        abort();
        return false;
    }
    if (!len) return true;
    BusGuard guard(owner_->bus, BusMode::kSpiSd);
    if (!guard.acquired()) {
        state_ = State::kAborting;
        return false;
    }
    if (slot_ < 0 || !owner_->slots[slot_].vol) {
        state_ = State::kAborting;
        return false;
    }
    if (file_.write(data, len) != len) {
        discardLocked(owner_->slots[slot_].vol);
        return false;
    }
    bytes_ += static_cast<uint32_t>(len);
    platform::yieldCpu();
    return true;
}

bool VfsSd::Impl::StreamWriter::publishLocked(FatVolume* vol, bool allowReplace) {
    if (!vol) return false;
    owner_->closeReadCacheForPartitionLocked(number_);
    const char* leaf = nullptr;
    if (!owner_->openParentLocked(vol, path_, owner_->dirFile_, leaf)) return false;
    owner_->readFile_.close();
    if (!owner_->readFile_.open(&owner_->dirFile_, part_, O_RDONLY)) {
        owner_->dirFile_.close();
        return false;
    }
    const bool complete = !owner_->readFile_.isDir() &&
                          static_cast<uint32_t>(owner_->readFile_.fileSize()) == bytes_;
    owner_->readFile_.close();
    if (!complete) {
        owner_->dirFile_.close();
        return false;
    }
    char backup[sizeof(part_)];
    std::strcpy(backup, part_);
    std::strcpy(std::strrchr(backup, '.'), ".old");
    const bool replace = owner_->openChildLocked(owner_->dirFile_, leaf, O_RDONLY, owner_->readFile_);
    if (replace) {
        const bool saved = allowReplace && !owner_->readFile_.isDir() &&
                           owner_->readFile_.rename(&owner_->dirFile_, backup);
        owner_->readFile_.close();
        if (!saved) {
            owner_->dirFile_.close();
            return false;
        }
    }
    bool renamed = false;
    if (owner_->readFile_.open(&owner_->dirFile_, part_, O_RDONLY)) {
        renamed = owner_->readFile_.rename(&owner_->dirFile_, leaf);
        owner_->readFile_.close();
    }
    if (!renamed) {
        if (replace && owner_->readFile_.open(&owner_->dirFile_, backup, O_RDONLY)) {
            (void)owner_->readFile_.rename(&owner_->dirFile_, leaf);
            owner_->readFile_.close();
        }
        owner_->dirFile_.close();
        return false;
    }
    bool ok = true;
    if (replace) {
        if (owner_->readFile_.open(&owner_->dirFile_, backup, O_WRONLY)) {
            ok = owner_->readFile_.remove();
            owner_->readFile_.close();
        } else {
            ok = false;
        }
    }
    owner_->dirFile_.close();
    return ok;
}

bool VfsSd::Impl::StreamWriter::commit(bool allowReplace) {
    if (state_ != State::kWriting || !owner_ || owner_->readOnly) {
        abort();
        return false;
    }
    BusGuard guard(owner_->bus, BusMode::kSpiSd);
    if (!guard.acquired()) {
        state_ = State::kAborting;
        return false;
    }
    FatVolume* vol = (slot_ >= 0) ? owner_->slots[slot_].vol : nullptr;
    const bool synced = file_.sync();
    const bool closed = file_.close();
    if (!vol || !synced || !closed || !publishLocked(vol, allowReplace)) {
        if (vol) discardLocked(vol);
        else {
            state_ = State::kIdle;
            owner_->activeWriterSlot_ = -1;
            slot_ = -1;
        }
        return false;
    }
    if (slot_ >= 0) owner_->invalidateFreeStatsLocked(number_);
    state_ = State::kIdle;
    owner_->activeWriterSlot_ = -1;
    slot_ = -1;
    platform::yieldCpu();
    return true;
}

void VfsSd::Impl::StreamWriter::discardLocked(FatVolume* vol) {
    file_.close();
    if (vol && owner_) {
        const char* leaf = nullptr;
        if (owner_->openParentLocked(vol, path_, owner_->dirFile_, leaf)) {
            bool exists = false;
            bool removed = true;
            if (owner_->readFile_.open(&owner_->dirFile_, part_, O_WRONLY)) {
                exists = true;
                removed = owner_->readFile_.remove();
                owner_->readFile_.close();
            }
            owner_->dirFile_.close();
            if (exists && !removed) {
                if (!owner_->probeCardAliveLocked()) {
                    state_ = State::kIdle;
                    if (owner_->activeWriterSlot_ == slot_) owner_->activeWriterSlot_ = -1;
                    slot_ = -1;
                    return;
                }
                if (removeRetries_) {
                    --removeRetries_;
                    state_ = State::kAborting;
                    return;
                }
            }
        }
    }
    state_ = State::kIdle;
    if (owner_ && owner_->activeWriterSlot_ == slot_) owner_->activeWriterSlot_ = -1;
    slot_ = -1;
}

void VfsSd::Impl::StreamWriter::abort() {
    if (state_ == State::kIdle) return;
    state_ = State::kAborting;
    if (!owner_) return;
    BusGuard guard(owner_->bus, BusMode::kSpiSd);
    if (!guard.acquired()) return;
    FatVolume* vol = (slot_ >= 0) ? owner_->slots[slot_].vol : nullptr;
    discardLocked(vol);
}

// ---- Backend ----

bool VfsSd::Impl::Backend::isMounted() const {
    return owner && owner->isPartitionAvailable(number);
}
bool VfsSd::Impl::Backend::isReadOnly() const {
    return !owner || owner->readOnly;
}
core::VfsStat VfsSd::Impl::Backend::stat(const char* relPath) const {
    return owner ? owner->stat(number, relPath) : core::VfsStat{};
}
size_t VfsSd::Impl::Backend::readAt(const char* relPath, uint32_t offset, uint8_t* dst, size_t len) const {
    return owner ? owner->readAt(number, relPath, offset, dst, len) : 0u;
}
bool VfsSd::Impl::Backend::writeAll(const char* relPath, const uint8_t* data, size_t len) {
    return owner && owner->writeAll(number, relPath, data, len, true);
}
bool VfsSd::Impl::Backend::writeNew(const char* relPath, const uint8_t* data, size_t len) {
    return owner && owner->writeAll(number, relPath, data, len, false);
}
core::IStreamWriter* VfsSd::Impl::Backend::openWriteStream(const char* relPath) {
    return owner ? owner->openWrite(number, relPath, true) : nullptr;
}
bool VfsSd::Impl::Backend::mkdir(const char* relPath) {
    return owner && owner->mkdir(number, relPath);
}
bool VfsSd::Impl::Backend::remove(const char* relPath) {
    return owner && owner->remove(number, relPath);
}
bool VfsSd::Impl::Backend::rename(const char* oldRelPath, const char* newRelPath) {
    return owner && owner->rename(number, oldRelPath, newRelPath);
}
size_t VfsSd::Impl::Backend::listDir(const char* relPath, core::VfsDirEntry* out,
                                     size_t maxEntries) const {
    return owner ? owner->listDir(number, relPath, out, maxEntries) : 0u;
}
size_t VfsSd::Impl::Backend::listDirStream(const char* relPath, core::DirEntryVisitor visitor,
                                           void* user, size_t maxEntries) const {
    return owner ? owner->listDirStream(number, relPath, visitor, user, maxEntries) : 0u;
}
core::StorageStats VfsSd::Impl::Backend::storageStats() const {
    return owner ? owner->storageStats(number) : core::StorageStats{};
}

// ---- VfsSd facade ----

VfsSd::VfsSd(BusManager& bus) : bus_(bus) {}

VfsSd::~VfsSd() {
    if (!end()) {
        // Even if shutdown was blocked, never leave pointers into a dead driver.
        impl_->unmountVfsMountsLocked();
        vfs_->setSdStorage(nullptr);
        for (const auto& slot : impl_->slots) delete slot.vol;
        delete impl_;
    }
}

bool VfsSd::configure(vfs::MountTable& vfs, bool enabled, uint32_t maxFreqHz, bool readOnly) {
    auto* target = enabled ? &vfs : nullptr;
    if (vfs_ != target || maxFreqHz_ != maxFreqHz) {
        if (impl_ && !impl_->writer_.idle() && !impl_->writer_.pendingAbort()) return false;
        if (!end()) return false;  // Busy shared pins: retain the old policy for retry.
        maxFreqHz_ = maxFreqHz;
        vfs_ = target;
        probePending_ = enabled;
        if (vfs_) vfs_->setSdStorage(this);
    }
    setReadOnly(readOnly);
    return true;
}

bool VfsSd::end() {
    if (impl_) {
        impl_->writer_.abort();
        if (impl_->writer_.pendingAbort()) return false;
        BusGuard guard(bus_, BusMode::kSpiSd);
        if (!guard.acquired()) return false;
        impl_->clearAllLocked();
        delete impl_;
        impl_ = nullptr;
    }
    if (vfs_) vfs_->setSdStorage(nullptr);
    vfs_ = nullptr;
    probePending_ = false;
    return true;
}

void VfsSd::finishReads() {
    if (!impl_) return;
    for (const auto& entry : impl_->readCache_) {
        if (!entry.open) continue;
        BusGuard guard(bus_, BusMode::kSpiSd);
        if (guard.acquired()) impl_->closeReadHandlesKeepContiguousLocked();
        break;
    }
}

uint32_t VfsSd::maxReadUs() const { return impl_ ? impl_->maxReadUs : 0u; }
uint32_t VfsSd::mountHz() const { return impl_ && impl_->cardReady ? impl_->mountHz : 0u; }
bool VfsSd::isMounted() const { return anyMounted(); }
bool VfsSd::isReadOnly() const { return readOnly_; }

void VfsSd::retryPendingAbort() {
    if (impl_ && !readOnly_ && impl_->writer_.pendingAbort()) impl_->writer_.abort();
}

void VfsSd::refresh() {
    if (!vfs_) return;
    if (impl_ && !impl_->writer_.idle()) {
        if (impl_->writer_.pendingAbort() && !readOnly_ && bus_.waitSharedKeysReleased(1500u)) {
            impl_->writer_.abort();
        }
        if (!impl_->writer_.idle()) return;
    }
    BusGuard guard(bus_, BusMode::kSpiSd);
    if (!guard.acquired()) return;
    const bool cold = !impl_;
    if (cold) {
        // Avoid allocating the sector buffers and file handles for an empty slot.
        if (probeSdCmd0(board::kPinSdCs) != 0x01u) {
            probePending_ = false;
            return;
        }
        impl_ = new (std::nothrow) Impl(bus_, *vfs_, maxFreqHz_, readOnly_);
        if (!impl_) return;
    }
    (void)impl_->scanAndRefreshLocked(cold);
    probePending_ = false;
    if (!impl_->cardReady) {
        // A failed scan already retired all mounts. Keep only the negative result.
        delete impl_;
        impl_ = nullptr;
    }
}

void VfsSd::refreshStorageStats() {
    if (ensureLoaded()) impl_->refreshStorageStats();
}

core::SdTableState VfsSd::tableState() const {
    if (!vfs_) return core::SdTableState::kDisabled;
    if (probePending_) return core::SdTableState::kUnprobed;
    if (!impl_ || impl_->cardLost) return core::SdTableState::kNoCard;
    return impl_->tableReady ? core::SdTableState::kReady : core::SdTableState::kUnsupported;
}

uint8_t VfsSd::partitionCount() const {
    return tableState() == core::SdTableState::kReady ? impl_->infoCount : 0u;
}

bool VfsSd::partitionAt(uint8_t index, core::PartitionInfo& out) const {
    if (index >= partitionCount()) return false;
    out = impl_->info[index];
    return true;
}

bool VfsSd::anyMounted() const {
    return !probePending_ && impl_ && impl_->anyMounted();
}

void VfsSd::setReadOnly(bool readOnly) {
    if (readOnly_ == readOnly) return;
    // Check identity before the first TransferMode access, even for a cached card.
    if (vfs_ && !readOnly) probePending_ = true;
    if (impl_) impl_->setReadOnlyPolicy(readOnly);
    readOnly_ = readOnly;
}

#else  // ESP32 generic targets (no board SD slot assigned yet)

VfsSd::VfsSd(BusManager&) {}
VfsSd::~VfsSd() = default;
bool VfsSd::configure(vfs::MountTable&, bool, uint32_t, bool readOnly) {
    readOnly_ = readOnly;
    return true;
}
bool VfsSd::end() { return true; }
void VfsSd::finishReads() {}
uint32_t VfsSd::maxReadUs() const { return 0u; }
uint32_t VfsSd::mountHz() const { return 0u; }
bool VfsSd::isMounted() const { return false; }
bool VfsSd::isReadOnly() const { return readOnly_; }
void VfsSd::retryPendingAbort() {}
void VfsSd::refresh() {}
void VfsSd::refreshStorageStats() {}
core::SdTableState VfsSd::tableState() const { return core::SdTableState::kDisabled; }
uint8_t VfsSd::partitionCount() const { return 0u; }
bool VfsSd::partitionAt(uint8_t, core::PartitionInfo&) const { return false; }
bool VfsSd::anyMounted() const { return false; }
void VfsSd::setReadOnly(bool readOnly) { readOnly_ = readOnly; }

#endif  // FIRMWARE_TARGET_ESP8266

}  // namespace drivers

#endif  // INKSLIP_TARGET_EMBEDDED
