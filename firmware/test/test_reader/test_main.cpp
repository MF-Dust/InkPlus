#include <unity.h>

#include <cstdio>
#include <cstring>

#include "book_repository.h"
#include "book_state.h"
#include "chapter_scanner.h"
#include "document.h"
#include "emergency_font.h"
#include "font_renderer.h"
#include "mount_table.h"
#include "page_index.h"
#include "text_paginator.h"

namespace {

class MemBackend final : public core::IVfsBackend {
public:
    static constexpr size_t kMaxNodes = 16;
    static constexpr size_t kMaxBytes = 4096;

    bool isMounted() const override { return true; }
    bool isReadOnly() const override { return false; }
    core::VfsStat stat(const char* p) const override {
        const int i = find(p);
        return i < 0 ? core::VfsStat{} : core::VfsStat{nodes_[i].size, true, false, false};
    }
    size_t readAt(const char* p, uint32_t off, uint8_t* dst, size_t len) const override {
        const int i = find(p);
        if (i < 0 || off >= nodes_[i].size) return 0u;
        const size_t avail = nodes_[i].size - off;
        const size_t n = len < avail ? len : avail;
        std::memcpy(dst, nodes_[i].data + off, n);
        return n;
    }
    bool writeAll(const char* p, const uint8_t* data, size_t len) override {
        if (len > kMaxBytes) return false;
        int i = find(p);
        if (i < 0) {
            i = alloc();
            if (i < 0) return false;
            std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", p);
        }
        nodes_[i].used = true;
        nodes_[i].size = static_cast<uint32_t>(len);
        if (len > 0u) std::memcpy(nodes_[i].data, data, len);
        return true;
    }
    core::IStreamWriter* openWriteStream(const char* p) override {
        w_.begin(this, p);
        return &w_;
    }
    bool mkdir(const char*) override { return true; }
    bool remove(const char* p) override {
        const int i = find(p);
        if (i < 0) return false;
        nodes_[i] = {};
        return true;
    }
    bool rename(const char* a, const char* b) override {
        const int i = find(a);
        if (i < 0) return false;
        const int d = find(b);
        if (d >= 0 && d != i) nodes_[d] = {};
        std::snprintf(nodes_[i].path, sizeof(nodes_[i].path), "%s", b);
        return true;
    }
    size_t listDir(const char*, core::VfsDirEntry*, size_t) const override { return 0u; }
    core::StorageStats storageStats() const override { return {kMaxNodes * kMaxBytes, 0u, true, false}; }

private:
    struct Node {
        bool used = false;
        uint32_t size = 0;
        char path[128]{};
        uint8_t data[kMaxBytes]{};
    };
    class Writer final : public core::IStreamWriter {
    public:
        void begin(MemBackend* o, const char* p) {
            owner_ = o;
            len_ = 0;
            active_ = true;
            std::snprintf(path_, sizeof(path_), "%s", p);
        }
        bool write(const uint8_t* d, size_t n) override {
            if (!active_ || len_ + n > kMaxBytes) return false;
            std::memcpy(buf_ + len_, d, n);
            len_ += n;
            return true;
        }
        bool commit() override {
            if (!active_ || !owner_) return false;
            active_ = false;
            return owner_->writeAll(path_, buf_, len_);
        }
        void abort() override { active_ = false; }
    private:
        MemBackend* owner_ = nullptr;
        char path_[128]{};
        uint8_t buf_[kMaxBytes]{};
        size_t len_ = 0;
        bool active_ = false;
    };
    int find(const char* p) const {
        for (size_t i = 0; i < kMaxNodes; ++i) {
            if (nodes_[i].used && std::strcmp(nodes_[i].path, p) == 0) return static_cast<int>(i);
        }
        return -1;
    }
    int alloc() const {
        for (size_t i = 0; i < kMaxNodes; ++i) {
            if (!nodes_[i].used) return static_cast<int>(i);
        }
        return -1;
    }
    Node nodes_[kMaxNodes]{};
    Writer w_{};
};

}  // namespace

void setUp() {}
void tearDown() {}

void test_txt_document_utf16le_detection_and_pagination() {
    MemBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));

    // UTF-16LE with BOM: "Chapter 1\nHello InkSlip v2 reader.\n"
    const char* ascii = "Chapter 1\nHello InkSlip v2 reader.\n";
    uint8_t utf16[128] = {0xFFu, 0xFEu};
    size_t pos = 2;
    for (const char* p = ascii; *p; ++p) {
        utf16[pos++] = static_cast<uint8_t>(*p);
        utf16[pos++] = 0x00u;
    }
    TEST_ASSERT_TRUE(vfs.writeAll("/books/utf16_demo.txt", utf16, pos));

    reader::TxtDocument doc;
    TEST_ASSERT_TRUE(doc.open(vfs, "/books/utf16_demo.txt"));
    TEST_ASSERT_EQUAL_UINT8(static_cast<uint8_t>(reader::TextEncoding::kUtf16LE),
                            static_cast<uint8_t>(doc.encoding()));
    TEST_ASSERT_EQUAL_UINT8(2u, doc.bomBytes());
    TEST_ASSERT_EQUAL_STRING("utf16_demo", doc.title());

    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    reader::LayoutConfig cfg{};
    cfg.maxWidthPx = 120;
    cfg.maxLines = 4;
    reader::TextPaginator paginator(font, cfg);
    paginator.setEncoding(doc.encoding());

    const auto page = paginator.layoutPage(*doc.stream(), doc.bomBytes());
    TEST_ASSERT_FALSE(page.readError);
    TEST_ASSERT_GREATER_OR_EQUAL_UINT8(2u, page.lineCount);
    TEST_ASSERT_TRUE(page.reachedEof);
}

void test_book_repository_state_index_and_chapters() {
    MemBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));

    const char* book =
        "Chapter 1 Intro\n"
        "The quick brown fox jumps over the lazy dog repeatedly for pagination testing.\n"
        "InkSlip v2 separates document sources from layout and persistent state.\n"
        "Chapter 2 Architecture\n"
        "Zero heap allocation and clean seams keep ESP8266 and ESP32 fast and reliable.\n"
        "Page indexing caches page start byte offsets under /var/cache/idx.\n";
    TEST_ASSERT_TRUE(vfs.writeAll("/books/guide.txt", reinterpret_cast<const uint8_t*>(book),
                                  std::strlen(book)));

    reader::BookRepository repo(vfs);
    reader::TxtDocument doc;
    reader::BookState state;
    TEST_ASSERT_TRUE(repo.openBook("/books/guide.txt", doc, state));
    TEST_ASSERT_TRUE(doc.isOpen());

    // Chapter scanning
    reader::ChapterScanner scanner;
    scanner.scanAll(*doc.stream(), doc.encoding());
    TEST_ASSERT_EQUAL_UINT16(2u, scanner.count());

    // PageIndex creation, pagination, and persistence under /var/cache/idx/
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    reader::LayoutConfig cfg{};
    cfg.maxWidthPx = 140;
    cfg.maxLines = 3;
    reader::TextPaginator paginator(font, cfg);
    paginator.setEncoding(doc.encoding());

    reader::PageIndex index;
    TEST_ASSERT_TRUE(repo.openPageIndex("/books/guide.txt", index, doc.identity(), paginator.indexHash(),
                                        doc.bomBytes()));
    while (!index.isComplete()) {
        index.stepIndex(*doc.stream(), paginator, 4u);
    }
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(3u, index.indexedPages());
    TEST_ASSERT_TRUE(index.persist());

    // Re-opening PageIndex reloads cached offsets cleanly from /var/cache/idx/
    reader::PageIndex reloadedIdx;
    TEST_ASSERT_TRUE(repo.openPageIndex("/books/guide.txt", reloadedIdx, doc.identity(),
                                        paginator.indexHash(), doc.bomBytes()));
    TEST_ASSERT_TRUE(reloadedIdx.isComplete());
    TEST_ASSERT_TRUE(reloadedIdx.loadedFromCache());
    TEST_ASSERT_EQUAL_UINT32(index.indexedPages(), reloadedIdx.indexedPages());

    // Damage only the offsets, leaving the header and file size valid.
    char cache[128];
    TEST_ASSERT_TRUE(vfs::pageIndexPathByIdentity(doc.identity().contentKey(), doc.size(),
                                                 cache, sizeof(cache)));
    uint8_t bytes[1024];
    const size_t n = vfs.readAt(cache, 0, bytes, sizeof(bytes));
    TEST_ASSERT_TRUE(n > sizeof(reader::PageIndex::Header) && n < sizeof(bytes));
    bytes[n - 1] ^= 1;
    TEST_ASSERT_TRUE(vfs.writeAll(cache, bytes, n));
    reader::PageIndex damaged;
    TEST_ASSERT_TRUE(repo.openPageIndex("/books/guide.txt", damaged, doc.identity(),
                                        paginator.indexHash(), doc.bomBytes()));
    TEST_ASSERT_FALSE(damaged.loadedFromCache());

    // Persist BookState (resume offset + bookmark) under /var/state/books/
    uint32_t page1Off = 0;
    TEST_ASSERT_TRUE(reloadedIdx.getPageOffset(1u, page1Off));
    state.setResume(page1Off);
    TEST_ASSERT_TRUE(state.toggleBookmark(page1Off));
    TEST_ASSERT_TRUE(repo.saveBookState("/books/guide.txt", state, doc.identity()));

    // Re-open book -> restores resume offset & bookmark automatically
    reader::TxtDocument doc2;
    reader::BookState state2;
    TEST_ASSERT_TRUE(repo.openBook("/books/guide.txt", doc2, state2));
    TEST_ASSERT_EQUAL_UINT32(page1Off, state2.resumeOffset());
    TEST_ASSERT_TRUE(state2.containsBookmark(page1Off));
    TEST_ASSERT_EQUAL_UINT8(1u, state2.bookmarkCount());

    // Delete book state clears both /var/state/books/ and /var/cache/idx/
    TEST_ASSERT_TRUE(repo.deleteBookState("/books/guide.txt"));
    reader::BookState state3;
    TEST_ASSERT_TRUE(repo.openBook("/books/guide.txt", doc2, state3));
    TEST_ASSERT_EQUAL_UINT32(0u, state3.resumeOffset());
    TEST_ASSERT_EQUAL_UINT8(0u, state3.bookmarkCount());
}

void test_book_repository_rebinds_to_legacy_state_after_invalid_primary() {
    MemBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash));
    reader::BookRepository repo(vfs);
    reader::TxtDocument doc;
    reader::BookState state;
    const char* path = "/books/legacy.txt";
    TEST_ASSERT_TRUE(vfs.writeAll(path, reinterpret_cast<const uint8_t*>("abcdef"), 6));
    TEST_ASSERT_TRUE(repo.openBook(path, doc, state));
    state.setResume(2);
    TEST_ASSERT_TRUE(state.toggleBookmark(1));
    TEST_ASSERT_TRUE(repo.saveBookState(path, state, doc.identity()));

    char primary[64], legacy[64];
    TEST_ASSERT_TRUE(vfs::bookStatePathByIdentity(doc.identity().contentKey(), doc.size(),
                                                 primary, sizeof(primary)));
    TEST_ASSERT_TRUE(vfs::bookStatePath(path, legacy, sizeof(legacy)));
    TEST_ASSERT_TRUE(vfs.rename(primary, legacy));
    const uint8_t corrupt[] = {0xff};
    TEST_ASSERT_TRUE(vfs.writeAll(primary, corrupt, sizeof(corrupt)));
    state.clear();
    TEST_ASSERT_TRUE(repo.openBook(path, doc, state));
    TEST_ASSERT_EQUAL_UINT32(2, state.resumeOffset());
    TEST_ASSERT_TRUE(state.containsBookmark(1));

    state.setResume(4);
    TEST_ASSERT_TRUE(repo.saveBookState(path, state, doc.identity()));
    state.clear();
    TEST_ASSERT_TRUE(repo.openBook(path, doc, state));
    TEST_ASSERT_EQUAL_UINT32(4, state.resumeOffset());
    TEST_ASSERT_TRUE(repo.deleteBookState(path));
    TEST_ASSERT_FALSE(vfs.exists(primary));
    TEST_ASSERT_FALSE(vfs.exists(legacy));
}

void test_empty_legacy_and_split_multibyte_prefix() {
    MemBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    reader::TxtDocument doc;
    const char* path = "/books/encoding.txt";
    uint8_t data[256]{};
    TEST_ASSERT_TRUE(vfs.writeAll(path, data, 0));
    TEST_ASSERT_TRUE(doc.open(vfs, path));
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    reader::TextPaginator paginator(font);
    TEST_ASSERT_TRUE(paginator.layoutPage(*doc.stream(), 0).reachedEof);
    data[0] = 0xd6; data[1] = 0xd0;
    TEST_ASSERT_TRUE(vfs.writeAll(path, data, 2));
    TEST_ASSERT_TRUE(doc.open(vfs, path));
    TEST_ASSERT_TRUE(doc.detection().invalidUtf8);
    std::memset(data, 'a', sizeof(data));
    data[252] = 0xf0; data[253] = 0x9f; data[254] = 0x98; data[255] = 0x80;
    TEST_ASSERT_TRUE(vfs.writeAll(path, data, sizeof(data)));
    TEST_ASSERT_TRUE(doc.open(vfs, path));
    TEST_ASSERT_FALSE(doc.detection().invalidUtf8);
    TEST_ASSERT_TRUE(vfs.writeAll(path, data, 255));
    TEST_ASSERT_TRUE(doc.open(vfs, path));
    TEST_ASSERT_TRUE(doc.detection().invalidUtf8);
}

void test_line_span_keeps_full_length_and_break_across_window() {
    MemBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash));
    constexpr auto bytes = reader::TextPaginator::kMaxLineBytes;
    static uint8_t data[bytes + 4];
    for (size_t i = 0; i < bytes; i += 4)
        std::memcpy(data + i, "\xf0\x9f\x98\x80", 4);
    std::memcpy(data + bytes, "a\r\nb", 4);
    TEST_ASSERT_TRUE(vfs.writeAll("/books/spans.txt", data, sizeof(data)));
    reader::TxtDocument doc;
    TEST_ASSERT_TRUE(doc.open(vfs, "/books/spans.txt"));
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    reader::LayoutConfig cfg;
    cfg.maxWidthPx = 4096;
    reader::TextPaginator paginator(font, cfg);
    const auto page = paginator.layoutPage(*doc.stream(), 0);
    TEST_ASSERT_TRUE(page.reachedEof);
    TEST_ASSERT_FALSE(page.decodeError);
    TEST_ASSERT_EQUAL_UINT8(3, page.lineCount);
    TEST_ASSERT_EQUAL_UINT16(bytes, page.lines[0].byteLen);
    TEST_ASSERT_FALSE(page.lines[0].hardBreak);
    TEST_ASSERT_TRUE(page.lines[0].justify);
    TEST_ASSERT_EQUAL_UINT32(bytes, page.lineStart(1));
    TEST_ASSERT_EQUAL_UINT16(1, page.lines[1].byteLen);
    TEST_ASSERT_TRUE(page.lines[1].hardBreak);
    TEST_ASSERT_FALSE(page.lines[1].justify);
    TEST_ASSERT_EQUAL_UINT32(bytes + 3, page.lineStart(2));
    TEST_ASSERT_TRUE(page.lines[2].hardBreak);
}

void test_page_relative_lines_keep_large_utf16_offsets_and_alignment() {
    // Each line contains 79 surrogate pairs and CRLF, spanning multiple read windows.
    struct Utf16Stream final : core::IReadStream {
        uint32_t size() const override { return 0x10000u + 24u * 320u; }
        size_t readAt(uint32_t offset, uint8_t* dst, size_t len) const override {
            if (offset >= size()) return 0;
            if (len > size() - offset) len = size() - offset;
            const uint8_t scalar[] = {0x3d, 0xd8, 0x00, 0xde};
            const uint8_t crlf[] = {13, 0, 10, 0};
            for (size_t i = 0; i < len; ++i) {
                const auto pos = (offset + i - 0x10000u) % 320u;
                dst[i] = (pos < 316u ? scalar : crlf)[pos % 4u];
            }
            return len;
        }
    } stream;
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    reader::LayoutConfig cfg;
    cfg.maxLines = 24;
    cfg.maxWidthPx = 4096;
    reader::TextPaginator paginator(font, cfg);
    paginator.setEncoding(reader::TextEncoding::kUtf16LE);
    const auto page = paginator.layoutPage(stream, 0x10000u);
    TEST_ASSERT_TRUE(page.reachedEof);
    TEST_ASSERT_FALSE(page.decodeError);
    TEST_ASSERT_EQUAL_UINT32(stream.size(), page.nextOffset);
    TEST_ASSERT_EQUAL_UINT8(24, page.lineCount);
    for (uint8_t i = 0; i < page.lineCount; ++i) {
        TEST_ASSERT_EQUAL_UINT32(0x10000u + i * 320u, page.lineStart(i));
        TEST_ASSERT_EQUAL_UINT16(316, page.lines[i].byteLen);
        TEST_ASSERT_TRUE(page.lines[i].hardBreak);
        TEST_ASSERT_FALSE(page.lines[i].justify);
    }

    // A soft wrap at exactly the target width must not stretch the line.
    cfg.maxWidthPx = 2u * font.measureCodepoint(0x1f600u);
    cfg.maxLines = 1;
    paginator.setConfig(cfg);
    const auto exact = paginator.layoutPage(stream, 0x10000u);
    TEST_ASSERT_EQUAL_UINT16(8, exact.lines[0].byteLen);
    TEST_ASSERT_FALSE(exact.lines[0].hardBreak);
    TEST_ASSERT_FALSE(exact.lines[0].justify);
}

void test_large_stream_short_read_and_long_line_progress() {
    struct LargeStream final : core::IReadStream {
        bool failMiddle = false;
        uint32_t size() const override { return 2u * 1024u * 1024u; }
        size_t readAt(uint32_t off, uint8_t* dst, size_t len) const override {
            if (off >= size()) return 0;
            if (len > size() - off) len = size() - off;
            if (failMiddle && off == size() / 2 - 128u) --len;
            std::memset(dst, 'x', len);
            return len;
        }
    } stream;
    reader::BookIdentity id{};
    stream.failMiddle = true;
    TEST_ASSERT_FALSE(reader::computeBookIdentity(stream, "/books/long", id));
    stream.failMiddle = false;
    TEST_ASSERT_TRUE(reader::computeBookIdentity(stream, "/books/long", id));
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    reader::TextPaginator paginator(font);
    uint32_t pos = 0;
    for (unsigned i = 0; i < 20000 && pos < stream.size(); ++i) {
        auto page = paginator.layoutPage(stream, pos);
        TEST_ASSERT_FALSE(page.readError);
        TEST_ASSERT_TRUE(page.nextOffset > pos);
        pos = page.nextOffset;
    }
    TEST_ASSERT_EQUAL_UINT32(stream.size(), pos);
}

void test_page_index_keeps_all_recent_offsets_across_wraps() {
    MemBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    constexpr uint32_t cap = reader::PageIndex::kCacheCap;
    constexpr uint32_t pages = 3u * cap + 5u;
    uint8_t data[2 * pages];
    for (uint32_t i = 0; i < pages; ++i) {
        data[2 * i] = 'x';
        data[2 * i + 1] = '\n';
    }
    TEST_ASSERT_TRUE(vfs.writeAll("/books/lines.txt", data, sizeof(data)));
    reader::TxtDocument doc;
    TEST_ASSERT_TRUE(doc.open(vfs, "/books/lines.txt"));
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    reader::LayoutConfig cfg{};
    cfg.maxLines = 1;
    reader::TextPaginator paginator(font, cfg);
    reader::PageIndex index;
    auto open = [&]() {
        TEST_ASSERT_TRUE(index.open(&vfs, "/var/cache/lines.ridx", doc.identity(), paginator.indexHash()));
    };
    open();
    TEST_ASSERT_EQUAL_UINT16(cap, index.stepIndex(*doc.stream(), paginator, cap));
    TEST_ASSERT_TRUE(index.persist());
    open();
    TEST_ASSERT_TRUE(index.loadedFromCache());
    for (uint32_t p = cap; p < pages; ++p) {
        TEST_ASSERT_EQUAL_UINT16(1, index.stepIndex(*doc.stream(), paginator, 1));
        const uint32_t first = p + 1 - cap;
        uint32_t offset = 0;
        TEST_ASSERT_FALSE(index.getPageOffset(first - 1, offset));
        TEST_ASSERT_TRUE(index.beforeWindow(2 * first - 1));
        TEST_ASSERT_FALSE(index.beforeWindow(2 * first));
        for (uint32_t i = first; i <= p; ++i) {
            TEST_ASSERT_TRUE(index.getPageOffset(i, offset));
            TEST_ASSERT_EQUAL_UINT32(2 * i, offset);
            TEST_ASSERT_EQUAL_UINT32(i, index.locatePageByOffset(*doc.stream(), paginator, offset + 1));
        }
    }
    TEST_ASSERT_TRUE(index.isComplete());
    TEST_ASSERT_FALSE(index.persist());
    open();
    TEST_ASSERT_TRUE(index.loadedFromCache());
    TEST_ASSERT_EQUAL_UINT32(cap, index.indexedPages());
    index.rewind(0);
    TEST_ASSERT_EQUAL_UINT16(1, index.stepIndex(*doc.stream(), paginator, 1));
    TEST_ASSERT_TRUE(index.persist());
    open();
    TEST_ASSERT_EQUAL_UINT32(1, index.indexedPages());
}

void test_middle_replacement_and_sampling_limit() {
    MemBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));
    reader::BookRepository repo(vfs);
    reader::TxtDocument doc;
    reader::BookState state;
    uint8_t line[2048];
    std::memset(line, 'a', sizeof(line));
    const char* path = "/books/long.txt";
    TEST_ASSERT_TRUE(vfs.writeAll(path, line, sizeof(line)));
    TEST_ASSERT_TRUE(repo.openBook(path, doc, state));
    const auto old = doc.identity();
    state.setResume(900);
    TEST_ASSERT_TRUE(repo.saveBookState(path, state, old));
    line[1024] = 'b';
    TEST_ASSERT_TRUE(vfs.writeAll(path, line, sizeof(line)));
    TEST_ASSERT_TRUE(repo.openBook(path, doc, state));
    TEST_ASSERT_EQUAL_UINT32(old.headHash, doc.identity().headHash);
    TEST_ASSERT_EQUAL_UINT32(old.tailHash, doc.identity().tailHash);
    TEST_ASSERT_FALSE(old.matchesContent(doc.identity()));
    TEST_ASSERT_NOT_EQUAL_UINT32(old.contentKey(), doc.identity().contentKey());
    TEST_ASSERT_EQUAL_UINT32(0, state.resumeOffset());
    const auto changed = doc.identity();
    line[512] = 'c';  // deliberately outside all three samples
    TEST_ASSERT_TRUE(vfs.writeAll(path, line, sizeof(line)));
    TEST_ASSERT_TRUE(repo.openBook(path, doc, state));
    TEST_ASSERT_TRUE(changed.matchesContent(doc.identity()));
}

void test_book_identity_move_replace_utf_boundaries_and_9_factor_index_invalidation() {
    MemBackend flash;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &flash, false));

    const char* bookA =
        "Chapter 1 Original Novel\n"
        "AAAA content block with distinct head and tail bytes for fingerprinting test 1111.\n";
    const char* bookB =
        "Chapter 1 Replaced Novel\n"
        "BBBB content block with identical byte size and changed fingerprint content! 2222.\n";
    TEST_ASSERT_EQUAL_UINT(std::strlen(bookA), std::strlen(bookB));

    TEST_ASSERT_TRUE(vfs.writeAll("/books/orig.txt", reinterpret_cast<const uint8_t*>(bookA),
                                  std::strlen(bookA)));

    reader::BookRepository repo(vfs);
    reader::TxtDocument doc;
    reader::BookState st;
    TEST_ASSERT_TRUE(repo.openBook("/books/orig.txt", doc, st));
    st.setResume(40u);
    TEST_ASSERT_TRUE(st.toggleBookmark(25u));
    TEST_ASSERT_TRUE(repo.saveBookState("/books/orig.txt", st, doc.identity()));

    // 1. Move / rename book -> content identity preserves resume offset & bookmark!
    TEST_ASSERT_TRUE(vfs.rename("/books/orig.txt", "/books/moved_novel.txt"));
    reader::TxtDocument movedDoc;
    reader::BookState movedSt;
    TEST_ASSERT_TRUE(repo.openBook("/books/moved_novel.txt", movedDoc, movedSt));
    TEST_ASSERT_EQUAL_UINT32(40u, movedSt.resumeOffset());
    TEST_ASSERT_TRUE(movedSt.containsBookmark(25u));

    // 2. Replace at same path with IDENTICAL byte length -> different fingerprint rejects old state!
    TEST_ASSERT_TRUE(vfs.writeAll("/books/moved_novel.txt", reinterpret_cast<const uint8_t*>(bookB),
                                  std::strlen(bookB)));
    reader::TxtDocument repDoc;
    reader::BookState repSt;
    TEST_ASSERT_TRUE(repo.openBook("/books/moved_novel.txt", repDoc, repSt));
    TEST_ASSERT_EQUAL_UINT32(0u, repSt.resumeOffset());
    TEST_ASSERT_EQUAL_UINT8(0u, repSt.bookmarkCount());

    // 3. UTF-8 continuation-byte and UTF-16 low-surrogate alignment
    // UTF-8: "中" (E4 B8 AD) + "文" (E6 96 87)
    const uint8_t utf8Bytes[] = {0xE4u, 0xB8u, 0xADu, 0xE6u, 0x96u, 0x87u};
    TEST_ASSERT_TRUE(vfs.writeAll("/books/utf8.txt", utf8Bytes, sizeof(utf8Bytes)));
    vfs::VfsReadStream sUtf8;
    TEST_ASSERT_TRUE(sUtf8.open(vfs, "/books/utf8.txt"));
    TEST_ASSERT_EQUAL_UINT32(0u, reader::alignOffsetToCharBoundary(sUtf8, reader::TextEncoding::kUtf8, 1u, 0u));
    TEST_ASSERT_EQUAL_UINT32(0u, reader::alignOffsetToCharBoundary(sUtf8, reader::TextEncoding::kUtf8, 2u, 0u));
    TEST_ASSERT_EQUAL_UINT32(3u, reader::alignOffsetToCharBoundary(sUtf8, reader::TextEncoding::kUtf8, 3u, 0u));
    TEST_ASSERT_EQUAL_UINT32(3u, reader::alignOffsetToCharBoundary(sUtf8, reader::TextEncoding::kUtf8, 5u, 0u));

    // UTF-16LE with BOM + surrogate pair U+1F600 (D83D DE00)
    const uint8_t utf16Bytes[] = {0xFFu, 0xFEu, 0x3Du, 0xD8u, 0x00u, 0xDEu, 0x41u, 0x00u};
    TEST_ASSERT_TRUE(vfs.writeAll("/books/utf16.txt", utf16Bytes, sizeof(utf16Bytes)));
    vfs::VfsReadStream sUtf16;
    TEST_ASSERT_TRUE(sUtf16.open(vfs, "/books/utf16.txt"));
    // Odd byte inside high surrogate -> snaps to 2; low surrogate at 4 -> snaps back to high surrogate at 2!
    TEST_ASSERT_EQUAL_UINT32(2u, reader::alignOffsetToCharBoundary(sUtf16, reader::TextEncoding::kUtf16LE, 3u, 2u));
    TEST_ASSERT_EQUAL_UINT32(2u, reader::alignOffsetToCharBoundary(sUtf16, reader::TextEncoding::kUtf16LE, 4u, 2u));
    TEST_ASSERT_EQUAL_UINT32(2u, reader::alignOffsetToCharBoundary(sUtf16, reader::TextEncoding::kUtf16LE, 5u, 2u));
    TEST_ASSERT_EQUAL_UINT32(6u, reader::alignOffsetToCharBoundary(sUtf16, reader::TextEncoding::kUtf16LE, 6u, 2u));

    // 4. All layout invalidation factors produce distinct index hashes
    reader::LayoutConfig base{};
    const uint32_t hBase = base.hash();
    { auto c = base; c.fontIdentity = 123u; TEST_ASSERT_NOT_EQUAL_UINT32(hBase, c.hash()); }
    { auto c = base; c.fontPixelSize = 16u; TEST_ASSERT_NOT_EQUAL_UINT32(hBase, c.hash()); }
    { auto c = base; c.lineStepPx = 18u; TEST_ASSERT_NOT_EQUAL_UINT32(hBase, c.hash()); }
    { auto c = base; c.marginX = 12u; TEST_ASSERT_NOT_EQUAL_UINT32(hBase, c.hash()); }
    { auto c = base; c.viewportW = 400u; c.viewportH = 300u; TEST_ASSERT_NOT_EQUAL_UINT32(hBase, c.hash()); }
    { auto c = base; c.portrait = true; TEST_ASSERT_NOT_EQUAL_UINT32(hBase, c.hash()); }
    { auto c = base; c.algoVersion = 99u; TEST_ASSERT_NOT_EQUAL_UINT32(hBase, c.hash()); }

    // 5. Corrupt PageIndex is discarded & rebuilt cleanly without harming BookState
    repSt.setResume(10u);
    TEST_ASSERT_TRUE(repo.saveBookState("/books/moved_novel.txt", repSt, repDoc.identity()));
    char idxPath[128];
    TEST_ASSERT_TRUE(vfs::pageIndexPathByIdentity(repDoc.identity().contentKey(),
                                                  repDoc.identity().fileSize, idxPath, sizeof(idxPath)));
    const uint8_t junk[] = "BAD_RIDX_DATA";
    TEST_ASSERT_TRUE(vfs.writeAll(idxPath, junk, sizeof(junk)));

    reader::PageIndex idx;
    TEST_ASSERT_TRUE(repo.openPageIndex("/books/moved_novel.txt", idx, repDoc.identity(), hBase, 0u));
    TEST_ASSERT_FALSE(idx.loadedFromCache());
    // Durable BookState remains completely unaffected!
    reader::TxtDocument checkDoc;
    reader::BookState checkSt;
    TEST_ASSERT_TRUE(repo.openBook("/books/moved_novel.txt", checkDoc, checkSt));
    TEST_ASSERT_EQUAL_UINT32(10u, checkSt.resumeOffset());
}

void test_chapter_scanner_paged_windows_and_jump() {
    MemBackend mem;
    vfs::MountTable vfs;
    TEST_ASSERT_TRUE(vfs.mount("/", &mem, false));

    char book[3072]{};
    size_t len = 0u;
    uint32_t offsets[141]{};
    for (int i = 1; i <= 140; ++i) {
        offsets[i] = static_cast<uint32_t>(len);
        len += static_cast<size_t>(std::snprintf(book + len, sizeof(book) - len, "Chapter %d\nbody line\n", i));
    }
    TEST_ASSERT_TRUE(vfs.writeAll("/books/long.txt", reinterpret_cast<const uint8_t*>(book), len));
    vfs::VfsReadStream s;
    TEST_ASSERT_TRUE(s.open(vfs, "/books/long.txt"));

    auto finishScan = [&](reader::ChapterScanner& sc) {
        for (int i = 0; i < 64 && !sc.isComplete(); ++i) {
            sc.scanStep(s, 512u);
        }
        TEST_ASSERT_TRUE(sc.isComplete());
    };

    reader::ChapterScanner sc;
    sc.reset(reader::TextEncoding::kUtf8);
    finishScan(sc);
    TEST_ASSERT_EQUAL_UINT16(64u, sc.count());
    TEST_ASSERT_FALSE(sc.hasPrevWindow());
    TEST_ASSERT_TRUE(sc.hasMoreAfter(s.size()));
    TEST_ASSERT_EQUAL_STRING("Chapter 1", sc.entry(0).title);
    TEST_ASSERT_EQUAL_STRING("Chapter 64", sc.entry(63).title);

    // Window 2: 65..128 (zero skip, zero duplicate)
    TEST_ASSERT_TRUE(sc.loadNextWindow(reader::TextEncoding::kUtf8, s.size()));
    finishScan(sc);
    TEST_ASSERT_EQUAL_UINT16(64u, sc.count());
    TEST_ASSERT_TRUE(sc.hasPrevWindow());
    TEST_ASSERT_TRUE(sc.hasMoreAfter(s.size()));
    TEST_ASSERT_EQUAL_STRING("Chapter 65", sc.entry(0).title);
    TEST_ASSERT_EQUAL_STRING("Chapter 128", sc.entry(63).title);

    // Window 3: 129..140
    TEST_ASSERT_TRUE(sc.loadNextWindow(reader::TextEncoding::kUtf8, s.size()));
    finishScan(sc);
    TEST_ASSERT_EQUAL_UINT16(12u, sc.count());
    TEST_ASSERT_TRUE(sc.hasPrevWindow());
    TEST_ASSERT_FALSE(sc.hasMoreAfter(s.size()));
    TEST_ASSERT_EQUAL_STRING("Chapter 129", sc.entry(0).title);
    TEST_ASSERT_EQUAL_STRING("Chapter 140", sc.entry(11).title);

    // Retreat back to window 2 and window 1
    TEST_ASSERT_TRUE(sc.loadPrevWindow(reader::TextEncoding::kUtf8));
    finishScan(sc);
    TEST_ASSERT_EQUAL_STRING("Chapter 65", sc.entry(0).title);
    TEST_ASSERT_TRUE(sc.loadPrevWindow(reader::TextEncoding::kUtf8));
    finishScan(sc);
    TEST_ASSERT_EQUAL_STRING("Chapter 1", sc.entry(0).title);
    TEST_ASSERT_FALSE(sc.hasPrevWindow());

    // Jump straight to Chapter 100 exact start -> includes Chapter 100
    TEST_ASSERT_TRUE(sc.jumpWindowTo(reader::TextEncoding::kUtf8, offsets[100]));
    finishScan(sc);
    TEST_ASSERT_EQUAL_STRING("Chapter 100", sc.entry(0).title);
    TEST_ASSERT_EQUAL_UINT32(offsets[100], sc.entry(0).byteOffset);

    // Jump mid-line inside Chapter 100 -> skips partial heading, starts at Chapter 101
    TEST_ASSERT_TRUE(sc.jumpWindowTo(reader::TextEncoding::kUtf8, offsets[100] + 5u));
    finishScan(sc);
    TEST_ASSERT_EQUAL_STRING("Chapter 101", sc.entry(0).title);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_txt_document_utf16le_detection_and_pagination);
    RUN_TEST(test_book_repository_state_index_and_chapters);
    RUN_TEST(test_book_repository_rebinds_to_legacy_state_after_invalid_primary);
    RUN_TEST(test_empty_legacy_and_split_multibyte_prefix);
    RUN_TEST(test_line_span_keeps_full_length_and_break_across_window);
    RUN_TEST(test_page_relative_lines_keep_large_utf16_offsets_and_alignment);
    RUN_TEST(test_large_stream_short_read_and_long_line_progress);
    RUN_TEST(test_page_index_keeps_all_recent_offsets_across_wraps);
    RUN_TEST(test_middle_replacement_and_sampling_limit);
    RUN_TEST(test_book_identity_move_replace_utf_boundaries_and_9_factor_index_invalidation);
    RUN_TEST(test_chapter_scanner_paged_windows_and_jump);
    return UNITY_END();
}
