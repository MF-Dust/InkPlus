#include "record_store.h"
#include "fhs_paths.h"

#include <cstring>

namespace vfs {

VfsRecordStore::VfsRecordStore(MountTable& vfs, const char* primaryPath) {
    bind(vfs, primaryPath);
}

bool VfsRecordStore::bind(MountTable& vfs, const char* primaryPath) {
    vfs_ = nullptr;
    if (!normalizePath(primaryPath, primary_, sizeof(primary_))) {
        primary_[0] = '\0';
        return false;
    }
    vfs_ = &vfs;
    return true;
}

void VfsRecordStore::makePath(RecordPath& out, const char (&suffix)[5]) const {
    const size_t len = std::strlen(primary_);
    std::memcpy(out, primary_, len);
    std::memcpy(out + len, suffix, sizeof(suffix));
}

bool VfsRecordStore::readPath(const char* path, uint8_t* dst, size_t cap, size_t& outLen) const {
    outLen = 0;
    if (!vfs_ || !path[0] || !dst || cap == 0u) return false;
    const core::VfsStat st = vfs_->statNormalized(path);
    if (!st.exists || st.isDir || st.size == 0u || st.size > cap) return false;
    const size_t got = vfs_->readAtNormalized(path, 0u, dst, st.size);
    if (got != st.size) return false;
    outLen = got;
    return true;
}

bool VfsRecordStore::readPrimary(uint8_t* dst, size_t cap, size_t& outLen) const {
    if (readPath(primary_, dst, cap, outLen)) return true;
    // Interrupted between moving the primary aside and publishing its replacement.
    RecordPath path;
    makePath(path, ".old");
    return readPath(path, dst, cap, outLen);
}

bool VfsRecordStore::readBackup(uint8_t* dst, size_t cap, size_t& outLen) const {
    RecordPath path;
    makePath(path, ".bak");
    return readPath(path, dst, cap, outLen);
}

bool VfsRecordStore::writeSlot(bool backup, const uint8_t* data, size_t len) {
    if (!vfs_ || !data || !len || len > UINT32_MAX) return false;
    RecordPath path;
    if (backup) makePath(path, ".bak");
    const char* target = backup ? path : primary_;
    if (!vfs_->writeAllNormalized(target, data, len)) return false;
    // Arduino File::close has no result. Reopen and verify the complete file
    // before the caller lets the next update reuse the other slot.
    uint8_t check[65];
    size_t off = 0;
    while (off < len) {
        const size_t n = len - off < sizeof(check) ? len - off : sizeof(check) - 1;
        const size_t request = off + n == len ? n + 1 : n;
        if (vfs_->readAtNormalized(target, off, check, request) != n ||
            std::memcmp(data + off, check, n) != 0) return false;
        off += n;
    }
    return true;
}

bool VfsRecordStore::replace(const uint8_t* data, size_t len) {
    if (!vfs_ || !primary_[0] || !data || len == 0u) return false;
    RecordPath path;
    makePath(path, ".tmp");
    if (!vfs_->writeAllNormalized(path, data, len)) return false;
    // The primary may be corrupt. Keep .bak intact until publication succeeds.
    RecordPath old;
    makePath(old, ".old");
    if ((vfs_->statNormalized(primary_).exists && !vfs_->renameNormalized(primary_, old)) ||
        !vfs_->renameNormalized(path, primary_)) {
        vfs_->remove(path);
        return false;
    }
    if (vfs_->statNormalized(old).exists) {
        makePath(path, ".bak");
        if (!vfs_->renameNormalized(old, path)) return false;
    }
    return true;
}

bool VfsRecordStore::remove() {
    if (!vfs_ || !primary_[0]) return false;
    const bool a = vfs_->remove(primary_);
    RecordPath path;
    makePath(path, ".bak");
    const bool b = vfs_->remove(path);
    makePath(path, ".tmp");
    vfs_->remove(path);
    makePath(path, ".old");
    const bool c = vfs_->remove(path);
    return a || b || c;
}

}  // namespace vfs
