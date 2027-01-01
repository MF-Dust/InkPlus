#pragma once

#include "book_state.h"
#include "document.h"
#include "mount_table.h"
#include "page_index.h"

namespace reader {

// Domain repository pairing a VFS book path with its TxtDocument, content-fingerprinted
// BookState (/var/state/books/), and rebuildable PageIndex (/var/cache/idx/) (ADR-0009, ADR-0017).
class BookRepository {
public:
    explicit BookRepository(vfs::MountTable& vfs) : vfs_(vfs) {}

    bool openBook(const char* vfsPath, TxtDocument& outDoc, BookState& outState);
    // For the Launcher after it has checked that the book is accessible.
    uint32_t resumeOffset(const char* vfsPath);
    bool saveBookState(const char* vfsPath, BookState& state, const BookIdentity& identity);
    // Remove a user file before retiring any of its durable progress or caches.
    bool removeFile(const char* vfsPath);
    bool deleteBookState(const char* vfsPath);
    bool openPageIndex(const char* vfsPath, PageIndex& outIndex,
                       const BookIdentity& identity, uint32_t layoutHash, uint32_t startOffset = 0u);

private:
    bool removeRecords(const char* norm, const BookIdentity* id);
    bool loadBookState(const char* path, const BookIdentity& id, BookState& state);
    vfs::MountTable& vfs_;
};

}  // namespace reader
