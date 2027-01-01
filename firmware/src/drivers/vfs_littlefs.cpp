#include "vfs_littlefs.h"

#include "boards/board_select.h"
#include "fhs_paths.h"
#include "progmem.h"
#include "utf8.h"

#if INKSLIP_TARGET_EMBEDDED
#include <LittleFS.h>
#include <cstdio>
#include <cstring>

namespace drivers {

namespace {
// ESP8266 LittleFS removes empty ancestors after unlink. Keep the user's
// directory (including /books and /fonts) available for the next listing.
void restoreUserParents(const char* path) {
#if defined(FIRMWARE_TARGET_ESP8266)
    if (!vfs::pathHasPrefix(path, vfs::kBooksDir) && !vfs::pathHasPrefix(path, vfs::kFontsDir)) return;
    char dir[vfs::MountTable::kMaxPathLen];
    if (!vfs::parentDir(path, dir, sizeof(dir)) || LittleFS.exists(dir)) return;
    for (char* p = dir + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        if (!LittleFS.exists(dir)) LittleFS.mkdir(dir);
        *p = '/';
    }
    LittleFS.mkdir(dir);
#else
    (void)path;
#endif
}
}  // namespace

bool VfsLittleFs::begin() {
#if INKSLIP_TARGET_ESP32_FAMILY
    mounted_ = LittleFS.begin(false);
#else
    // The Core also defaults to auto-format. Only explicit provisioning may erase.
    mounted_ = LittleFS.setConfig(LittleFSConfig(false)) && LittleFS.begin();
#endif
    if (mounted_) {
        // Ensure canonical Linux FHS directories exist (ADR-0009).
        static const char kFhsDirs[10][17] INKSLIP_PROGMEM = {
            "/etc", "/usr", "/usr/fonts", "/var", "/var/state",
            "/var/state/books", "/var/cache", "/var/cache/idx", "/books", "/fonts"
        };
        char dirBuf[17]{};
        for (size_t i = 0; i < sizeof(kFhsDirs) / sizeof(kFhsDirs[0]); ++i) {
            INKSLIP_PGM_STRNCPY(dirBuf, kFhsDirs[i], sizeof(dirBuf) - 1u);
            dirBuf[sizeof(dirBuf) - 1u] = '\0';
            if (!LittleFS.exists(dirBuf) && !LittleFS.mkdir(dirBuf)) {
                LittleFS.end();
                mounted_ = false;
                break;
            }
        }
    }
    return mounted_;
}

core::VfsStat VfsLittleFs::stat(const char* relPath) const {
    if (!mounted_ || !relPath || !LittleFS.exists(relPath)) return {};
    File f = LittleFS.open(relPath, "r");
    if (!f) return {};
    const bool isDir = f.isDirectory();
    const uint32_t sz = isDir ? 0u : static_cast<uint32_t>(f.size());
    f.close();
    return {sz, true, isDir, false};
}

void VfsLittleFs::finishReads() {
    invalidateReadCache(nullptr);
}

void VfsLittleFs::invalidateReadCache(const char* relPath) const {
    for (auto& slot : readCache_) {
        if (!slot.file) continue;
        if (!relPath || std::strcmp(slot.path, relPath) == 0) {
            slot.file.close();
            slot.path[0] = '\0';
            slot.tick = 0u;
        }
    }
}

size_t VfsLittleFs::readAt(const char* relPath, uint32_t offset, uint8_t* dst, size_t len) const {
    if (!mounted_ || !relPath || !dst || len == 0u) return 0u;
    const size_t pathLen = std::strlen(relPath);
    if (pathLen > 0u && pathLen < sizeof(ReadCacheSlot::path)) {
        // 2-slot LRU read handle cache accelerates both fonts and active book reads
        // within a single loop iteration (closed in finishReads() and on mutations).
        int hit = -1;
        int victim = 0;
        for (int i = 0; i < 2; ++i) {
            if (readCache_[i].file && std::strcmp(readCache_[i].path, relPath) == 0) {
                hit = i;
                break;
            }
            if (!readCache_[i].file ||
                (readCache_[victim].file && readCache_[i].tick < readCache_[victim].tick)) {
                victim = i;
            }
        }
        ReadCacheSlot& slot = readCache_[hit >= 0 ? hit : victim];
        if (hit < 0) {
            if (slot.file) slot.file.close();
            slot.file = LittleFS.open(relPath, "r");
            if (!slot.file || slot.file.isDirectory()) {
                if (slot.file) slot.file.close();
                slot.path[0] = '\0';
                slot.tick = 0u;
                return 0u;
            }
            std::memcpy(slot.path, relPath, pathLen + 1u);
        }
        slot.tick = ++readTick_;
        if (!slot.file.seek(offset, SeekSet)) return 0u;
        return slot.file.read(dst, len);
    }
    File f = LittleFS.open(relPath, "r");
    if (!f || f.isDirectory()) return 0u;
    if (offset > 0u && !f.seek(offset, SeekSet)) {
        f.close();
        return 0u;
    }
    const size_t got = f.read(dst, len);
    f.close();
    return got;
}

bool VfsLittleFs::writeAll(const char* relPath, const uint8_t* data, size_t len) {
    if (!mounted_ || !relPath) return false;
    invalidateReadCache(relPath);
    File f = LittleFS.open(relPath, "w");
    if (!f) return false;
    const size_t wrote = len > 0u ? f.write(data, len) : 0u;
    f.close();
    return wrote == len;
}

bool VfsLittleFs::StreamWriter::open(const char* path) {
    abort();
    if (!path || !path[0] || std::strlen(path) >= sizeof(path_)) return false;
    std::snprintf(path_, sizeof(path_), "%s", path);
    file_ = LittleFS.open(path_, "w");
    open_ = static_cast<bool>(file_);
    return open_;
}

bool VfsLittleFs::StreamWriter::write(const uint8_t* data, size_t len) {
    if (!open_) return false;
    return len == 0u || file_.write(data, len) == len;
}

bool VfsLittleFs::StreamWriter::commit() {
    if (!open_) return false;
    file_.flush();
    file_.close();
    open_ = false;
    return true;
}

void VfsLittleFs::StreamWriter::abort() {
    if (open_) {
        file_.close();
        open_ = false;
        if (path_[0] && LittleFS.remove(path_)) restoreUserParents(path_);
    }
}

core::IStreamWriter* VfsLittleFs::openWriteStream(const char* relPath) {
    if (!mounted_ || !relPath) return nullptr;
    invalidateReadCache(relPath);
    return writer_.open(relPath) ? &writer_ : nullptr;
}

bool VfsLittleFs::mkdir(const char* relPath) {
    return mounted_ && relPath && (LittleFS.exists(relPath) || LittleFS.mkdir(relPath));
}

bool VfsLittleFs::remove(const char* relPath) {
    if (!mounted_ || !relPath || !LittleFS.exists(relPath)) return false;
    invalidateReadCache(nullptr);
    File f = LittleFS.open(relPath, "r");
    const bool isDir = f && f.isDirectory();
    if (f) f.close();
    const bool removed = isDir ? LittleFS.rmdir(relPath) : LittleFS.remove(relPath);
    if (removed) restoreUserParents(relPath);
    return removed;
}

bool VfsLittleFs::rename(const char* oldRelPath, const char* newRelPath) {
    if (!mounted_ || !oldRelPath || !newRelPath) return false;
    invalidateReadCache(nullptr);
    return LittleFS.rename(oldRelPath, newRelPath);
}

size_t VfsLittleFs::listDirStream(const char* relPath, core::DirEntryVisitor visitor, void* user,
                                  size_t maxEntries) const {
    if (!mounted_ || !relPath || !visitor || maxEntries == 0u) return 0u;
    size_t count = 0u;
#if defined(FIRMWARE_TARGET_ESP8266)
    Dir d = LittleFS.openDir(relPath);
    while (count < maxEntries && d.next()) {
        const String nm = d.fileName();
        const char* base = vfs::baseName(nm.c_str());
        const bool isDir = d.isDirectory();
        const uint32_t size = isDir ? 0u : static_cast<uint32_t>(d.fileSize());
        ++count;
        if (!visitor(user, base, size, isDir, false)) break;
    }
#else
    File dir = LittleFS.open(relPath);
    if (!dir || !dir.isDirectory()) return 0u;
    File ent = dir.openNextFile();
    while (ent && count < maxEntries) {
        const char* base = vfs::baseName(ent.name());
        const bool isDir = ent.isDirectory();
        const uint32_t size = isDir ? 0u : static_cast<uint32_t>(ent.size());
        ++count;
        const bool cont = visitor(user, base, size, isDir, false);
        ent.close();
        if (!cont) break;
        ent = dir.openNextFile();
    }
    dir.close();
#endif
    return count;
}

size_t VfsLittleFs::listDir(const char* relPath, core::VfsDirEntry* out, size_t maxEntries) const {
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
    (void)listDirStream(relPath, cb, &ctx, maxEntries);
    return ctx.count;
}

core::StorageStats VfsLittleFs::storageStats() const {
    if (!mounted_) return {};
#if defined(FIRMWARE_TARGET_ESP8266)
    FSInfo64 info{};
    if (!LittleFS.info64(info)) return {0u, 0u, true, false};
    return {info.totalBytes, info.usedBytes, true, false};
#else
    return {static_cast<uint64_t>(LittleFS.totalBytes()),
            static_cast<uint64_t>(LittleFS.usedBytes()), true, false};
#endif
}

}  // namespace drivers
#endif
