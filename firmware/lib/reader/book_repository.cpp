#include "book_repository.h"
#include "fhs_paths.h"
#include "file_browser.h"
#include "record_store.h"

namespace reader {

namespace {
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool isValidBookPath(const char* vfsPath) {
    char norm[vfs::MountTable::kMaxPathLen];
    return vfs::normalizePath(vfsPath, norm, sizeof(norm));
}

// bind() owns a normalized copy. Keep the temporary path off the stack during
// nested BookState and filesystem calls, including with LTO on ESP8266.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool bindBookStateStore(vfs::VfsRecordStore& store, vfs::MountTable& fs, const BookIdentity& id) {
    char path[64];
    return vfs::bookStatePathByIdentity(id.contentKey(), id.fileSize, path, sizeof(path)) &&
           store.bind(fs, path);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
bool computeIdentityForPath(const vfs::MountTable& vfs, const char* normPath, BookIdentity& outId) {
    vfs::VfsReadStream rs;
    if (!rs.open(vfs, normPath)) return false;
    return computeBookIdentity(rs, normPath, outId);
}
}  // namespace

bool BookRepository::loadBookState(const char* path, const BookIdentity& id, BookState& state) {
    vfs::VfsRecordStore store;
    if (bindBookStateStore(store, vfs_, id) && state.load(store, id)) return true;
    // Legacy path-hash records still have to match all the content samples.
    char legacyPath[64];
    return vfs::bookStatePath(path, legacyPath, sizeof(legacyPath)) &&
           store.bind(vfs_, legacyPath) && state.load(store, id);
}

uint32_t BookRepository::resumeOffset(const char* vfsPath) {
    BookIdentity id{};
    BookState state;
    return computeIdentityForPath(vfs_, vfsPath, id) && loadBookState(vfsPath, id, state)
               ? state.resumeOffset() : 0u;
}

bool BookRepository::openBook(const char* vfsPath, TxtDocument& outDoc, BookState& outState) {
    if (!outDoc.open(vfs_, vfsPath, EncodingPreference::kAuto)) return false;
    if (loadBookState(outDoc.vfsPath(), outDoc.identity(), outState)) {
        outDoc.setEncodingPreference(outState.preference());
        if (outDoc.stream()) {
            outState.alignAllOffsets(*outDoc.stream(), outDoc.encoding(), outDoc.bomBytes());
        }
    } else {
        outState.clear();
        outState.setResume(outDoc.bomBytes());
    }
    return true;
}

bool BookRepository::saveBookState(const char* vfsPath, BookState& state,
                                   const BookIdentity& identity) {
    if (!isValidBookPath(vfsPath)) return false;
    vfs::VfsRecordStore store;
    return bindBookStateStore(store, vfs_, identity) && state.save(store, identity);
}

bool BookRepository::removeFile(const char* vfsPath) {
    char norm[vfs::MountTable::kMaxPathLen];
    if (!vfs::normalizePath(vfsPath, norm, sizeof(norm)) || !vfs::isUserVisiblePath(norm)) return false;
    // The content key is only available before unlink. Never drop records if
    // the card disappears or the backend refuses to remove the file.
    BookIdentity id{};
    const bool identified = computeIdentityForPath(vfs_, norm, id);
    if (!vfs::FileBrowser(vfs_).remove(norm)) return false;
    (void)removeRecords(norm, identified ? &id : nullptr);
    return true;
}

bool BookRepository::deleteBookState(const char* vfsPath) {
    char norm[vfs::MountTable::kMaxPathLen];
    if (!vfs::normalizePath(vfsPath, norm, sizeof(norm))) return false;
    BookIdentity id{};
    return removeRecords(norm, computeIdentityForPath(vfs_, norm, id) ? &id : nullptr);
}

bool BookRepository::removeRecords(const char* norm, const BookIdentity* identity) {
    char statePath[64];
    bool removed = false;
    if (identity) {
        const BookIdentity& id = *identity;
        vfs::VfsRecordStore store;
        if (bindBookStateStore(store, vfs_, id)) removed = store.remove() || removed;
        if (vfs::pageIndexPathByIdentity(id.contentKey(), id.fileSize, statePath, sizeof(statePath))) {
            removed = vfs_.remove(statePath) || removed;
        }
    }

    // Also remove any legacy path-hash state and index files.
    if (vfs::bookStatePath(norm, statePath, sizeof(statePath))) {
        vfs::VfsRecordStore store(vfs_, statePath);
        removed = store.remove() || removed;
    }
    if (vfs::pageIndexPath(norm, statePath, sizeof(statePath))) {
        removed = vfs_.remove(statePath) || removed;
    }
    return removed;
}

bool BookRepository::openPageIndex(const char* vfsPath, PageIndex& outIndex,
                                   const BookIdentity& identity, uint32_t layoutHash,
                                   uint32_t startOffset) {
    if (!isValidBookPath(vfsPath)) return false;
    char idxPath[64];
    if (!vfs::pageIndexPathByIdentity(identity.contentKey(), identity.fileSize,
                                      idxPath, sizeof(idxPath))) {
        return false;
    }
    return outIndex.open(&vfs_, idxPath, identity, layoutHash, startOffset);
}

}  // namespace reader
