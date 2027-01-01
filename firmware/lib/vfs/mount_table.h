#pragma once

#include <cstddef>
#include <cstdint>
#include "interfaces.h"

namespace vfs {

// Unified virtual filesystem routing normalized VFS paths across mounted backends
// (e.g., internal LittleFS at "/" and MicroSD partitions at "/mnt/mmcblk0pN") via longest-prefix match.
class MountTable {
public:
    static constexpr size_t kMaxMounts = 5;  // internal root + up to 4 SD partitions
    static constexpr size_t kMaxPathLen = 240;

    // Borrowed until the driver unbinds at shutdown or reconfiguration.
    void setSdStorage(core::ISdStorage* sd) { sd_ = sd; }
    core::ISdStorage* sdStorage() const { return sd_; }

    bool mount(const char* prefix, core::IVfsBackend* backend, bool forceReadOnly = false);
    bool unmount(const char* prefix);
    bool setReadOnly(const char* prefix, bool readOnly);
    bool isReadOnly(const char* prefix) const;
    bool isMounted(const char* prefix) const;
    // A prefix and even its backend object may be reused after a card swap.
    uint32_t generation() const { return generation_; }
    // Lowest supported partition number, not the first writable or successfully mounted one.
    uint8_t firstSdPartition() const;
    size_t mountCount() const;
    const char* mountPrefixAt(size_t index) const;

    core::VfsStat stat(const char* vfsPath) const;
    bool exists(const char* vfsPath) const;
    size_t readAt(const char* vfsPath, uint32_t offset, uint8_t* dst, size_t len) const;
    bool writeAll(const char* vfsPath, const uint8_t* data, size_t len);
    bool writeNew(const char* vfsPath, const uint8_t* data, size_t len);
    core::IStreamWriter* openWriteStream(const char* vfsPath);
    bool mkdir(const char* vfsPath);
    bool remove(const char* vfsPath);
    bool rename(const char* oldVfsPath, const char* newVfsPath);
    size_t listDir(const char* vfsPath, core::VfsDirEntry* out, size_t maxEntries) const;
    size_t listDirStream(const char* vfsPath, core::DirEntryVisitor visitor, void* user,
                         size_t maxEntries) const;
    core::StorageStats storageStats(const char* prefix) const;

    // Remove all files inside a directory (non-recursive or 1-level cache clear).
    size_t clearDirectoryFiles(const char* dirVfsPath);

private:
    struct MountEntry {
        char prefix[18];
        uint8_t prefixLen;
        bool forceReadOnly;
        core::IVfsBackend* backend;
    };

    // Only these adapters own normalized paths. RecordStore appends fixed suffixes.
    // Borrow the strings for one operation and resolve the mount again on each call.
    friend class FileBrowser;
    friend class VfsRecordStore;
    template <size_t> friend class PathReadStream;
    // Both return a backend-relative path in the caller's pointer. resolve() first
    // normalizes into the supplied buffer. The pointer is valid for this call only.
    const MountEntry* resolve(const char*& path, char (&buffer)[kMaxPathLen]) const;
    const MountEntry* resolveNormalized(const char*& path) const;
    core::VfsStat statNormalized(const char* path) const;
    size_t readAtNormalized(const char* path, uint32_t offset, uint8_t* dst, size_t len) const;
    bool writeAllNormalized(const char* path, const uint8_t* data, size_t len);
    bool mkdirNormalized(const char* path);
    bool removeNormalized(const char* path);
    size_t listDirStreamNormalized(const char* path, core::DirEntryVisitor visitor, void* user,
                                   size_t maxEntries) const;
    bool renameNormalized(const char* from, const char* to);

    uint32_t generation_ = 0;
    MountEntry mounts_[kMaxMounts]{};
    core::ISdStorage* sd_ = nullptr;
};

// Files may temporarily lift the runtime SD policy for one approved mutation.
// Physical backend write protection and explicit mount overrides still apply.
class ScopedSdWrite {
public:
    ScopedSdWrite(MountTable& fs, core::ISdStorage* sd, const char* path);
    ~ScopedSdWrite();
    ScopedSdWrite(const ScopedSdWrite&) = delete;
    ScopedSdWrite& operator=(const ScopedSdWrite&) = delete;

private:
    MountTable& fs_;
    core::ISdStorage* sd_ = nullptr;
    char prefix_[18]{};
};

// Lightweight IReadStream adapter bound to a file path on a MountTable.
template <size_t PathBytes>
class PathReadStream final : public core::IReadStream {
public:
    static constexpr size_t kPathBytes = PathBytes;
    static_assert(PathBytes <= MountTable::kMaxPathLen);
    bool open(const MountTable& vfs, const char* vfsPath);
    void close();
    bool isOpen() const { return vfs_ != nullptr; }
    const char* path() const { return path_; }
    // Close and lend the normalized path as scratch until the next open/close.
    char (&releasePath())[PathBytes] {
        vfs_ = nullptr;
        size_ = 0;
        return path_;
    }

    uint32_t size() const override { return size_; }
    size_t readAt(uint32_t offset, uint8_t* dst, size_t len) const override;

private:
    const MountTable* vfs_ = nullptr;
    char path_[PathBytes]{};
    uint32_t size_ = 0;
};

using VfsReadStream = PathReadStream<MountTable::kMaxPathLen>;
// Font paths have their own shorter Config limits. Avoid three full book buffers.
using FontReadStream = PathReadStream<96u>;

}  // namespace vfs
