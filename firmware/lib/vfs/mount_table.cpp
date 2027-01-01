#include "mount_table.h"
#include "fhs_paths.h"

#include <cstring>

namespace vfs {

bool MountTable::mount(const char* prefix, core::IVfsBackend* backend, bool forceReadOnly) {
    if (!prefix || !backend) return false;
    char norm[32];
    if (!normalizePath(prefix, norm, sizeof(norm))) return false;
    const size_t len = std::strlen(norm);
    if (len >= sizeof(mounts_[0].prefix)) return false;

    // Replace existing mount with the same prefix if present.
    for (size_t i = 0; i < kMaxMounts; ++i) {
        if (mounts_[i].backend && std::strcmp(mounts_[i].prefix, norm) == 0) {
            mounts_[i].backend = backend;
            mounts_[i].forceReadOnly = forceReadOnly;
            ++generation_;
            return true;
        }
    }
    for (size_t i = 0; i < kMaxMounts; ++i) {
        if (!mounts_[i].backend) {
            std::memcpy(mounts_[i].prefix, norm, len + 1u);
            mounts_[i].prefixLen = static_cast<uint8_t>(len);
            mounts_[i].forceReadOnly = forceReadOnly;
            mounts_[i].backend = backend;
            ++generation_;
            return true;
        }
    }
    return false;
}

bool MountTable::unmount(const char* prefix) {
    if (!prefix) return false;
    char norm[32];
    if (!normalizePath(prefix, norm, sizeof(norm))) return false;
    for (size_t i = 0; i < kMaxMounts; ++i) {
        if (mounts_[i].backend && std::strcmp(mounts_[i].prefix, norm) == 0) {
            mounts_[i] = {};
            ++generation_;
            return true;
        }
    }
    return false;
}

bool MountTable::setReadOnly(const char* prefix, bool readOnly) {
    if (!prefix) return false;
    char norm[32];
    if (!normalizePath(prefix, norm, sizeof(norm))) return false;
    for (size_t i = 0; i < kMaxMounts; ++i) {
        if (mounts_[i].backend && std::strcmp(mounts_[i].prefix, norm) == 0) {
            mounts_[i].forceReadOnly = readOnly;
            return true;
        }
    }
    return false;
}

bool MountTable::isReadOnly(const char* prefix) const {
    if (!prefix) return true;
    char norm[32];
    if (!normalizePath(prefix, norm, sizeof(norm))) return true;
    for (size_t i = 0; i < kMaxMounts; ++i) {
        if (mounts_[i].backend && std::strcmp(mounts_[i].prefix, norm) == 0) {
            return !mounts_[i].backend->isMounted() || mounts_[i].forceReadOnly ||
                   mounts_[i].backend->isReadOnly();
        }
    }
    return true;
}

bool MountTable::isMounted(const char* prefix) const {
    if (!prefix) return false;
    char norm[32];
    if (!normalizePath(prefix, norm, sizeof(norm))) return false;
    for (size_t i = 0; i < kMaxMounts; ++i) {
        if (mounts_[i].backend && std::strcmp(mounts_[i].prefix, norm) == 0) {
            return mounts_[i].backend->isMounted();
        }
    }
    return false;
}

ScopedSdWrite::ScopedSdWrite(MountTable& fs, core::ISdStorage* sd, const char* path) : fs_(fs) {
    uint8_t number;
    if (!parseSdPartitionPath(path, &number)) return;
    if (sd) {
        sd_ = sd;
        sd_->setReadOnly(false);
    } else if (formatSdPartitionPath(number, prefix_, sizeof(prefix_))) {
        if (fs_.isReadOnly(prefix_)) fs_.setReadOnly(prefix_, false);
        else prefix_[0] = 0;
    }
}

ScopedSdWrite::~ScopedSdWrite() {
    if (sd_) sd_->setReadOnly(true);
    else if (*prefix_) fs_.setReadOnly(prefix_, true);
}

uint8_t MountTable::firstSdPartition() const {
    uint8_t first = 0;
    if (sd_) {
        core::PartitionInfo info;
        for (uint8_t i = 0; i < sd_->partitionCount(); ++i) {
            if (!sd_->partitionAt(i, info)) return 0;
            if (info.state == core::PartitionState::kUnsupportedFs ||
                info.state == core::PartitionState::kLimitExceeded) continue;
            if (!first || info.number < first) first = info.number;
        }
    } else {
        for (const auto& m : mounts_) {
            uint8_t n;
            if (m.backend && parseSdPartitionPath(m.prefix, &n) && isSdPartitionRoot(m.prefix) &&
                (!first || n < first)) first = n;
        }
    }
    return first;
}

size_t MountTable::mountCount() const {
    size_t n = 0u;
    for (size_t i = 0; i < kMaxMounts; ++i) {
        if (mounts_[i].backend) ++n;
    }
    return n;
}

const char* MountTable::mountPrefixAt(size_t index) const {
    size_t n = 0u;
    for (size_t i = 0; i < kMaxMounts; ++i) {
        if (!mounts_[i].backend) continue;
        if (n == index) return mounts_[i].prefix;
        ++n;
    }
    return nullptr;
}

const MountTable::MountEntry* MountTable::resolve(const char*& path, char (&buffer)[kMaxPathLen]) const {
    if (!normalizePath(path, buffer, sizeof(buffer))) return nullptr;
    path = buffer;
    return resolveNormalized(path);
}

const MountTable::MountEntry* MountTable::resolveNormalized(const char*& path) const {
    // The first access can populate mounts_. Take no entry pointers before it.
    if (sd_ && path[1] == 'm' && parseSdPartitionPath(path) && !sd_->ensureLoaded()) {
        return nullptr;
    }

    const MountEntry* best = nullptr;
    for (size_t i = 0; i < kMaxMounts; ++i) {
        const auto& m = mounts_[i];
        if (!m.backend) continue;
        if (!pathHasPrefix(path, m.prefix)) continue;
        if (!best || m.prefixLen > best->prefixLen) {
            best = &m;
        }
    }
    // An absent/removed partition must not redirect SD paths to the internal root filesystem.
    if (!best || !best->backend->isMounted()) return nullptr;
    if (best->prefixLen == 1u && pathHasPrefix(path, "/mnt")) return nullptr;

    if (best->prefixLen > 1u) {
        path += best->prefixLen;
        if (!*path) path = "/";
    }
    return best;
}

core::VfsStat MountTable::stat(const char* vfsPath) const {
    char path[kMaxPathLen];
    if (!normalizePath(vfsPath, path, sizeof(path))) return {};
    return statNormalized(path);
}

core::VfsStat MountTable::statNormalized(const char* rel) const {
    const MountEntry* m = resolveNormalized(rel);
    if (!m) return {};
    core::VfsStat st = m->backend->stat(rel);
    if (m->forceReadOnly) st.readOnly = true;
    return st;
}

bool MountTable::exists(const char* vfsPath) const {
    return stat(vfsPath).exists;
}

size_t MountTable::readAt(const char* vfsPath, uint32_t offset, uint8_t* dst, size_t len) const {
    char path[kMaxPathLen];
    if (!normalizePath(vfsPath, path, sizeof(path))) return 0u;
    return readAtNormalized(path, offset, dst, len);
}

size_t MountTable::readAtNormalized(const char* rel, uint32_t offset, uint8_t* dst, size_t len) const {
    const MountEntry* m = resolveNormalized(rel);
    return m ? m->backend->readAt(rel, offset, dst, len) : 0u;
}

bool MountTable::writeAll(const char* vfsPath, const uint8_t* data, size_t len) {
    char path[kMaxPathLen];
    return normalizePath(vfsPath, path, sizeof(path)) && writeAllNormalized(path, data, len);
}

bool MountTable::writeAllNormalized(const char* path, const uint8_t* data, size_t len) {
    const MountEntry* m = resolveNormalized(path);
    if (!m || m->forceReadOnly || m->backend->isReadOnly()) return false;
    return m->backend->writeAll(path, data, len);
}

bool MountTable::writeNew(const char* vfsPath, const uint8_t* data, size_t len) {
    char path[kMaxPathLen];
    const MountEntry* m = resolve(vfsPath, path);
    return m && !m->forceReadOnly && !m->backend->isReadOnly() && m->backend->writeNew(vfsPath, data, len);
}

core::IStreamWriter* MountTable::openWriteStream(const char* vfsPath) {
    char path[kMaxPathLen];
    const MountEntry* m = resolve(vfsPath, path);
    if (!m || m->forceReadOnly || m->backend->isReadOnly()) return nullptr;
    return m->backend->openWriteStream(vfsPath);
}

bool MountTable::mkdir(const char* vfsPath) {
    char path[kMaxPathLen];
    return normalizePath(vfsPath, path, sizeof(path)) && mkdirNormalized(path);
}

bool MountTable::mkdirNormalized(const char* vfsPath) {
    const MountEntry* m = resolveNormalized(vfsPath);
    if (!m || m->forceReadOnly || m->backend->isReadOnly()) return false;
    return m->backend->mkdir(vfsPath);
}

bool MountTable::remove(const char* vfsPath) {
    char path[kMaxPathLen];
    return normalizePath(vfsPath, path, sizeof(path)) && removeNormalized(path);
}

bool MountTable::removeNormalized(const char* vfsPath) {
    const MountEntry* m = resolveNormalized(vfsPath);
    if (!m || m->forceReadOnly || m->backend->isReadOnly()) return false;
    return m->backend->remove(vfsPath);
}

bool MountTable::rename(const char* oldVfsPath, const char* newVfsPath) {
    char oldRel[kMaxPathLen];
    char newRel[kMaxPathLen];
    return normalizePath(oldVfsPath, oldRel, sizeof(oldRel)) &&
           normalizePath(newVfsPath, newRel, sizeof(newRel)) && renameNormalized(oldRel, newRel);
}

bool MountTable::renameNormalized(const char* from, const char* to) {
    const MountEntry* mOld = resolveNormalized(from);
    const MountEntry* mNew = resolveNormalized(to);
    if (!mOld || mOld != mNew) return false;  // Cross-mount rename disallowed
    if (mOld->forceReadOnly || mOld->backend->isReadOnly()) return false;
    return mOld->backend->rename(from, to);
}

size_t MountTable::listDir(const char* vfsPath, core::VfsDirEntry* out, size_t maxEntries) const {
    char path[kMaxPathLen];
    const MountEntry* m = resolve(vfsPath, path);
    if (!m) return 0u;
    return m->backend->listDir(vfsPath, out, maxEntries);
}

size_t MountTable::listDirStream(const char* vfsPath, core::DirEntryVisitor visitor, void* user,
                                 size_t maxEntries) const {
    if (!visitor || maxEntries == 0u) return 0u;
    char rel[kMaxPathLen];
    if (!normalizePath(vfsPath, rel, sizeof(rel))) return 0u;
    return listDirStreamNormalized(rel, visitor, user, maxEntries);
}

size_t MountTable::listDirStreamNormalized(const char* path, core::DirEntryVisitor visitor, void* user,
                                           size_t maxEntries) const {
    const MountEntry* m = resolveNormalized(path);
    return m ? m->backend->listDirStream(path, visitor, user, maxEntries) : 0u;
}

core::StorageStats MountTable::storageStats(const char* prefix) const {
    char path[kMaxPathLen];
    const MountEntry* m = resolve(prefix, path);
    if (!m) return {};
    core::StorageStats st = m->backend->storageStats();
    if (m->forceReadOnly) st.readOnly = true;
    return st;
}

namespace {
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool removeChildInDir(MountTable& vfs, const char* dir, const char* name) {
    char child[MountTable::kMaxPathLen];
    return joinPath(dir, name, child, sizeof(child)) && vfs.remove(child);
}
}  // namespace

// Keep the path and three-entry batch off the stack of unrelated commands under LTO.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
size_t MountTable::clearDirectoryFiles(const char* dirVfsPath) {
    char norm[kMaxPathLen];
    if (!normalizePath(dirVfsPath, norm, sizeof(norm))) return 0u;

    core::VfsDirEntry batch[3];
    static_assert(sizeof(batch) <= 256u);
    size_t removed = 0;
    for (int pass = 0; pass < 128; ++pass) {
        const size_t n = listDir(norm, batch, 3);
        size_t passRemoved = 0;
        for (size_t i = 0; i < n; ++i) {
            if (batch[i].isDir) continue;
            if (removeChildInDir(*this, norm, batch[i].name)) {
                ++removed;
                ++passRemoved;
            }
        }
        if (passRemoved == 0u) break;
    }
    return removed;
}

template <size_t PathBytes>
bool PathReadStream<PathBytes>::open(const MountTable& vfs, const char* vfsPath) {
    close();
    if (!normalizePath(vfsPath, path_, sizeof(path_))) {
        path_[0] = '\0';
        return false;
    }
    const core::VfsStat st = vfs.statNormalized(path_);
    if (!st.exists || st.isDir) {
        path_[0] = '\0';
        return false;
    }
    vfs_ = &vfs;
    size_ = st.size;
    return true;
}

template <size_t PathBytes>
void PathReadStream<PathBytes>::close() {
    vfs_ = nullptr;
    path_[0] = '\0';
    size_ = 0;
}

template <size_t PathBytes>
size_t PathReadStream<PathBytes>::readAt(uint32_t offset, uint8_t* dst, size_t len) const {
    if (!vfs_ || !dst || len == 0u || offset >= size_) return 0u;
    return vfs_->readAtNormalized(path_, offset, dst, len);
}

template class PathReadStream<MountTable::kMaxPathLen>;
template class PathReadStream<96u>;

}  // namespace vfs
