#pragma once

#include "boards/board_select.h"
#include "interfaces.h"
#include "mount_table.h"

#if INKSLIP_TARGET_EMBEDDED
#include <FS.h>
#endif

namespace drivers {

// Internal LittleFS IVfsBackend mounted at "/" (ADR-0009).
class VfsLittleFs final : public core::IVfsBackend {
public:
    bool begin();
    // The platform owns the read-only handle cache for at most one loop iteration.
    void finishReads();

    bool isMounted() const override { return mounted_; }
    bool isReadOnly() const override { return false; }
    core::VfsStat stat(const char* relPath) const override;
    size_t readAt(const char* relPath, uint32_t offset, uint8_t* dst, size_t len) const override;
    bool writeAll(const char* relPath, const uint8_t* data, size_t len) override;
    core::IStreamWriter* openWriteStream(const char* relPath) override;
    bool mkdir(const char* relPath) override;
    bool remove(const char* relPath) override;
    bool rename(const char* oldRelPath, const char* newRelPath) override;
    size_t listDir(const char* relPath, core::VfsDirEntry* out, size_t maxEntries) const override;
    size_t listDirStream(const char* relPath, core::DirEntryVisitor visitor, void* user,
                         size_t maxEntries) const override;
    core::StorageStats storageStats() const override;

private:
#if INKSLIP_TARGET_EMBEDDED
    void invalidateReadCache(const char* relPath = nullptr) const;
    struct ReadCacheSlot {
        File file{};
        char path[48]{};
        uint32_t tick = 0u;
    };
    mutable ReadCacheSlot readCache_[2]{};
    mutable uint32_t readTick_ = 0u;
    class StreamWriter final : public core::IStreamWriter {
    public:
        bool open(const char* path);
        bool write(const uint8_t* data, size_t len) override;
        bool commit() override;
        void abort() override;

    private:
        File file_{};
        char path_[vfs::MountTable::kMaxPathLen]{};
        bool open_ = false;
    };
    StreamWriter writer_{};
#endif
    bool mounted_ = false;
};

}  // namespace drivers
