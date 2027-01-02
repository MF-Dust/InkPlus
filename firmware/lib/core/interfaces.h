#pragma once

#include <cstddef>
#include <cstdint>
#include "types.h"
#include "status.h"

namespace core {

// Minimal MIT e-paper controller abstraction (ADR-0003).
// Concrete drivers encapsulate rotation, 8px window alignment, border waveforms, and dual-RAM sync.
class IPanel {
public:
    virtual ~IPanel() = default;
    virtual bool init() = 0;
    virtual bool flush(const uint8_t* framebuffer, uint16_t width, uint16_t height,
                       bool portrait, RefreshMode mode, Rect dirty) = 0;
    // Optional non-blocking completion seam separating refresh submission from hardware completion.
    // Synchronous drivers keep the defaults (isBusy() == false, pollComplete() == true).
    virtual bool isBusy() const { return false; }
    virtual bool pollComplete() { return true; }
    // Returns true once if the last asynchronous refresh failed (e.g., BUSY timeout) and clears it.
    virtual bool consumeCompleteError() { return false; }
    // A low-power idle plan can end the fast-update window early. An asynchronous
    // shutdown uses the same isBusy/pollComplete contract as a refresh.
    virtual void tickIdle(uint32_t /*nowMs*/, bool /*lowPower*/ = false) {}
    virtual void setInverted(bool inverted) = 0;
    virtual void setFlipped(bool /*flipped*/) {}
    virtual void powerOff() = 0;
    virtual Status hibernate() = 0;
};

// Random-access read stream for External Font streaming and Document sources.
class IReadStream {
public:
    virtual ~IReadStream() = default;
    virtual uint32_t size() const = 0;
    virtual size_t readAt(uint32_t offset, uint8_t* dst, size_t len) const = 0;

    bool readExact(uint32_t offset, uint8_t* dst, size_t len) const {
        return readAt(offset, dst, len) == len;
    }
};

// Streaming sequential writer for stack-safe config and upload persistence.
class IStreamWriter {
public:
    virtual ~IStreamWriter() = default;
    virtual bool write(const uint8_t* data, size_t len) = 0;
    virtual bool commit() = 0;
    virtual void abort() = 0;
};

struct VfsStat {
    uint32_t size = 0;
    bool exists = false;
    bool isDir = false;
    bool readOnly = false;
};

struct VfsDirEntry {
    char name[64];
    uint32_t size;
    bool isDir;
    bool isHidden = false;  // FAT hidden/system attribute (fits in existing padding)
};

// Streaming directory-entry callback used by listDirStream() to preserve full UTF-8 names
// without fixed-width truncation. Return false to stop iteration early.
using DirEntryVisitor = bool (*)(void* user, const char* name, uint32_t size,
                                 bool isDir, bool isHidden);

struct DirListItem {
    uint32_t size = 0u;
    uint16_t nameOff = 0u;
    bool isDir = false;
    bool isHidden = false;
};

// Non-owning view over a bounded DirListItem table + packed NUL-terminated UTF-8 name pool.
struct DirEntryListView {
    DirListItem* items = nullptr;
    size_t maxItems = 0u;
    char* pool = nullptr;
    size_t poolCap = 0u;
    size_t count = 0u;
    size_t poolUsed = 0u;

    void clear() {
        count = 0u;
        poolUsed = 0u;
    }

    const char* nameAt(size_t idx) const {
        return (idx < count && items && pool) ? (pool + items[idx].nameOff) : "";
    }

    bool append(const char* name, uint32_t size, bool isDir, bool isHidden) {
        if (!items || !pool || !name || count >= maxItems) return false;
        size_t len = 0u;
        while (name[len] != '\0') ++len;
        if (len + 1u > poolCap - poolUsed || poolUsed > 0xFFFFu) return false;
        const uint16_t off = static_cast<uint16_t>(poolUsed);
        for (size_t i = 0u; i <= len; ++i) pool[poolUsed + i] = name[i];
        poolUsed += len + 1u;
        items[count++] = {size, off, isDir, isHidden};
        return true;
    }
};

template <size_t MaxItems, size_t PoolBytes>
struct DirEntryList {
    static constexpr size_t kMaxItems = MaxItems;
    static constexpr size_t kPoolBytes = PoolBytes;
    static_assert(PoolBytes <= 65535u, "DirEntryList pool offsets must fit uint16_t");

    DirListItem items[MaxItems]{};
    char pool[PoolBytes]{};
    size_t count = 0u;
    size_t poolUsed = 0u;

    void clear() {
        count = 0u;
        poolUsed = 0u;
    }

    const char* nameAt(size_t idx) const {
        return (idx < count) ? (pool + items[idx].nameOff) : "";
    }

    DirEntryListView view() {
        return {items, MaxItems, pool, PoolBytes, count, poolUsed};
    }

    void syncFrom(const DirEntryListView& v) {
        count = v.count <= MaxItems ? v.count : MaxItems;
        poolUsed = v.poolUsed <= PoolBytes ? v.poolUsed : PoolBytes;
    }

    bool append(const char* name, uint32_t size, bool isDir, bool isHidden) {
        DirEntryListView v = view();
        const bool ok = v.append(name, size, isDir, isHidden);
        syncFrom(v);
        return ok;
    }
};

struct StorageStats {
    uint64_t totalBytes = 0;
    uint64_t usedBytes = 0;
    bool mounted = false;
    bool readOnly = false;
};

enum class PartitionState : uint8_t {
    kMounted = 0,
    kUnsupportedFs,
    kMountFailed,
    kLimitExceeded,
};

struct PartitionInfo {
    uint8_t number = 0;
    PartitionState state = PartitionState::kMountFailed;
    uint32_t startLba = 0;
    uint32_t sectorCount = 0;
    char path[32]{};
    char label[20]{};
    uint64_t totalBytes = 0;
    uint64_t freeBytes = 0;
    bool readOnly = true;
};

enum class SdTableState : uint8_t {
    kDisabled = 0,
    kNoCard,
    kUnsupported,
    kReady,
    kUnprobed,
};

// MicroSD partition-table owner exposed to Screens and the Transfer API.
// Implemented by the platform SD driver; native simulations may provide a lightweight stub.
class ISdStorage {
public:
    virtual ~ISdStorage() = default;
    virtual SdTableState tableState() const = 0;
    virtual uint8_t partitionCount() const = 0;
    virtual bool partitionAt(uint8_t index, PartitionInfo& out) const = 0;
    virtual bool anyMounted() const = 0;
    // Accessors above only read the snapshot. Cache even a missing card until
    // an explicit refresh (e.g. reopening Files) or a new access policy.
    bool ensureLoaded() {
        const auto state = tableState();
        if (state != SdTableState::kUnprobed) return state == SdTableState::kReady;
        refresh();
        return tableState() == SdTableState::kReady;
    }
    virtual void refresh() = 0;
    // Computes cached free-space statistics for mounted partitions on demand.
    // Call from explicit UI/API queries, never from render paths.
    virtual void refreshStorageStats() = 0;
    virtual void setReadOnly(bool readOnly) = 0;
};

// Backend adapter mounted under a VFS prefix (e.g., LittleFS at "/", MicroSD at "/mnt/mmcblk0pN").
class IVfsBackend {
public:
    virtual ~IVfsBackend() = default;
    virtual bool isMounted() const = 0;
    virtual bool isReadOnly() const = 0;
    virtual VfsStat stat(const char* relPath) const = 0;
    virtual size_t readAt(const char* relPath, uint32_t offset, uint8_t* dst, size_t len) const = 0;
    virtual bool writeAll(const char* relPath, const uint8_t* data, size_t len) = 0;
    // Check for collisions at publication, not via a prior stat (which can also fail on I/O).
    virtual bool writeNew(const char*, const uint8_t*, size_t) { return false; }
    virtual IStreamWriter* openWriteStream(const char* relPath) = 0;
    virtual bool mkdir(const char* relPath) = 0;
    virtual bool remove(const char* relPath) = 0;
    virtual bool rename(const char* oldRelPath, const char* newRelPath) = 0;
    virtual size_t listDir(const char* relPath, VfsDirEntry* out, size_t maxEntries) const = 0;
    // Streams untruncated UTF-8 entry names to `visitor`. Real filesystems override this so
    // long filenames (> 63 B UTF-8) are preserved without inflating VfsDirEntry.
    virtual size_t listDirStream(const char* relPath, DirEntryVisitor visitor, void* user,
                                 size_t maxEntries) const {
        (void)relPath;
        (void)visitor;
        (void)user;
        (void)maxEntries;
        return 0u;
    }
    virtual StorageStats storageStats() const = 0;
};

// Dual-copy atomic record store seam (primary + .bak fallback).
class IRecordStore {
public:
    virtual ~IRecordStore() = default;
    virtual bool readPrimary(uint8_t* dst, size_t cap, size_t& outLen) const = 0;
    virtual bool readBackup(uint8_t* dst, size_t cap, size_t& outLen) const = 0;
    virtual bool replace(const uint8_t* data, size_t len) = 0;
    virtual bool remove() = 0;
};

// UTC-only clock interface (apply utcOffsetMinutes only when formatting display strings).
class IClock {
public:
    virtual ~IClock() = default;
    virtual uint64_t nowUtcSeconds() const = 0;
    virtual uint32_t uptimeMs() const = 0;
    virtual bool isTimeValid() const = 0;
    virtual bool isRtcBacked() const = 0;
};

// Hardware telemetry sensor seam.
class ISensor {
public:
    virtual ~ISensor() = default;
    virtual bool readIndoor(float& tempC, float& humiPct) const = 0;
    virtual bool readBatteryVolts(float& volts) const = 0;
};

}  // namespace core
