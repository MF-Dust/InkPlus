#include <unity.h>

#include <cstring>
#include <initializer_list>

#include "bmp_preview.h"
#include "bmp_wallpaper.h"
#include "canvas.h"
#include "display_numerals.h"
#include "emergency_font.h"
#include "font_renderer.h"
#include "icons.h"
#include "jpeg_preview.h"
#include "qr_code.h"
#include "stream_rfnt_font.h"
#include "thumbnail.h"
#include "utf8.h"
#include "../fixtures/jpeg_sample.h"

namespace {

class MemoryReadStream final : public core::IReadStream {
public:
    MemoryReadStream(const uint8_t* data, size_t len) : data_(data), len_(len) {}
    uint32_t size() const override { return static_cast<uint32_t>(len_); }
    size_t readAt(uint32_t offset, uint8_t* dst, size_t len) const override {
        if (!data_ || !dst || offset >= len_) return 0u;
        const size_t avail = len_ - offset;
        const size_t n = len < avail ? len : avail;
        std::memcpy(dst, data_ + offset, n);
        return n;
    }

private:
    const uint8_t* data_;
    size_t len_;
};

class ShortReadMemoryStream final : public core::IReadStream {
public:
    ShortReadMemoryStream(const uint8_t* data, size_t len) : data_(data), len_(len) {}
    uint32_t size() const override { return static_cast<uint32_t>(len_); }
    size_t readAt(uint32_t offset, uint8_t* dst, size_t len) const override {
        if (!data_ || !dst || offset >= len_) return 0u;
        const size_t avail = len_ - offset;
        if (shortOffset_ == offset && shortOnce_) {
            shortOnce_ = false;
            const size_t partial = len > 1u ? len - 1u : 0u;
            const size_t copied = partial < avail ? partial : avail;
            if (copied > 0u) std::memcpy(dst, data_ + offset, copied);
            return copied;
        }
        const size_t copied = len < avail ? len : avail;
        std::memcpy(dst, data_ + offset, copied);
        return copied;
    }
    void shortReadOnceAt(uint32_t offset) const {
        shortOffset_ = offset;
        shortOnce_ = true;
    }

private:
    const uint8_t* data_;
    size_t len_;
    mutable uint32_t shortOffset_ = UINT32_MAX;
    mutable bool shortOnce_ = false;
};

// Build a valid minimal .rfnt v1 binary buffer with two glyphs ('A' and U+9FA0 rare Han).
size_t buildTestRfnt(uint8_t* out, size_t cap) {
    gfx::RfntHeader hdr{};
    std::memcpy(hdr.magic, "RFNT", 4);
    hdr.version = 1;
    hdr.pixelSize = 16;
    hdr.lineHeight = 18;
    hdr.ascent = 14;
    hdr.glyphCount = 2;

    const uint32_t baseOff = sizeof(gfx::RfntHeader) + 2u * sizeof(gfx::RfntGlyphEntry);
    const uint8_t bmpA[16] = {0x18, 0x24, 0x42, 0x7E, 0x42, 0x42, 0x42, 0x00,
                              0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const uint8_t bmpHan[32] = {
        0xFF, 0xFF, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01,
        0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01,
        0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0x80, 0x01,
        0x80, 0x01, 0x80, 0x01, 0x80, 0x01, 0xFF, 0xFF,
    };

    gfx::RfntGlyphEntry entries[2]{};
    entries[0] = {0x41u, baseOff, 8, 8, 8, 2};
    entries[1] = {0x9FA0u, baseOff + 8u, 16, 16, 16, 0};

    const size_t total = baseOff + 8u + sizeof(bmpHan);
    if (total > cap) return 0u;
    std::memcpy(out, &hdr, sizeof(hdr));
    std::memcpy(out + sizeof(hdr), entries, sizeof(entries));
    std::memcpy(out + baseOff, bmpA, 8u);
    std::memcpy(out + baseOff + 8u, bmpHan, sizeof(bmpHan));
    return total;
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_bmp_padded_rows_palette_bitfields_and_orientation() {
    // 3x2 with black only at the upper left and lower right. Palette
    // index zero is white. All rows include padding, even the last one.
    for (unsigned depth : {1u, 4u, 8u, 16u, 24u}) {
        for (bool topDown : {false, true}) {
            const bool masks = depth == 16 && topDown;
            const unsigned start = depth <= 8 ? 62 : masks ? 66 : 54;
            const unsigned stride = (3 * depth + 31) / 32 * 4;
            uint8_t data[96]{};
            data[0] = 'B'; data[1] = 'M'; data[2] = start + 2 * stride;
            data[10] = start; data[14] = 40; data[18] = 3; data[22] = 2;
            data[26] = 1; data[28] = depth;
            if (topDown) {
                data[22] = 0xfe;
                data[23] = data[24] = data[25] = 0xff;
            }
            if (depth <= 8) {
                data[46] = 2;
                data[54] = data[55] = data[56] = 255;
            } else if (masks) {
                data[30] = 3;
                data[55] = 0xf8; data[58] = 0xe0; data[59] = 7; data[62] = 31;
            }
            for (unsigned y = 0; y < 2; ++y) {
                auto* row = data + start + (topDown ? y : 1 - y) * stride;
                const unsigned blackX = y * 2;
                if (depth == 1) row[0] = 0x80 >> blackX;
                if (depth == 4) row[blackX / 2] = 0x10;
                if (depth == 8) row[blackX] = 1;
                if (depth > 8) {
                    std::memset(row, 255, stride);
                    std::memset(row + blackX * (depth / 8), 0, depth / 8);
                }
                row[stride - 1] = 0xab;
            }

            MemoryReadStream source(data, data[2]);
            gfx::BmpPreview preview;
            gfx::StaticFramebuffer<16, 12> fb;
            auto canvas = fb.makeCanvas();
            canvas.clear(true);
            const core::Rect area{3, 1, 9, 8};
            TEST_ASSERT_TRUE(preview.begin(source, area).ok());
            core::TaskProgress progress{};
            for (unsigned i = 0; i < stride * 2; ++i) {
                TEST_ASSERT_FALSE(preview.isDone());
                TEST_ASSERT_TRUE(preview.step({1u, 0u}, progress).ok());
                TEST_ASSERT_EQUAL_UINT32((i + 1) / stride, progress.done);
            }
            TEST_ASSERT_TRUE(preview.ready());
            TEST_ASSERT_TRUE(preview.isDone());
            preview.draw(canvas, area);
            for (int y = 0; y < 12; ++y)
                for (int x = 0; x < 16; ++x)
                    TEST_ASSERT_EQUAL((x == 6 && y == 4) || (x == 8 && y == 5), canvas.getPixel(x, y));

            gfx::StaticFramebuffer<16, 12> wallFb;
            auto wallCanvas = wallFb.makeCanvas();
            wallCanvas.clear(true);
            TEST_ASSERT_TRUE(gfx::renderBmpWallpaper(wallCanvas, source, wallCanvas.bounds()).ok());
            TEST_ASSERT_TRUE(wallCanvas.getPixel(6, 5));
            TEST_ASSERT_TRUE(wallCanvas.getPixel(8, 6));
            TEST_ASSERT_FALSE(wallCanvas.getPixel(7, 5));
        }
    }
}

void test_bmp_invalid_headers_short_row_and_retry() {
    uint8_t data[66]{};
    data[0] = 'B'; data[1] = 'M'; data[2] = sizeof(data);
    data[10] = 62; data[14] = 40; data[18] = 1; data[22] = 1;
    data[26] = 1; data[28] = 8; data[46] = 2;
    ShortReadMemoryStream source(data, sizeof(data));
    gfx::BmpPreview preview;
    const core::Rect area{0, 0, 16, 16};
    auto reject = [&](size_t pos, uint8_t bad) {
        const uint8_t original = data[pos];
        data[pos] = bad;
        TEST_ASSERT_FALSE(preview.begin(source, area).ok());
        TEST_ASSERT_TRUE(preview.isDone());
        TEST_ASSERT_FALSE(preview.ready());
        data[pos] = original;
    };
    reject(0, 0); reject(2, 65); reject(10, 61); reject(13, 255);
    reject(14, 12); reject(18, 0); reject(19, 2); reject(25, 128);
    reject(26, 2); reject(28, 32); reject(30, 1); reject(46, 3);
    core::TaskProgress progress{};
    source.shortReadOnceAt(62u);
    TEST_ASSERT_TRUE(preview.begin(source, area).ok());
    TEST_ASSERT_TRUE(preview.step({4096, 0}, progress).code == core::ErrorCode::kIoError);
    TEST_ASSERT_FALSE(preview.ready());
    data[62] = 2;  // missing palette entry
    TEST_ASSERT_TRUE(preview.begin(source, area).ok());
    TEST_ASSERT_TRUE(preview.step({4096, 0}, progress).code == core::ErrorCode::kCorrupted);
    TEST_ASSERT_FALSE(preview.ready());
    data[62] = 0;
    TEST_ASSERT_TRUE(preview.begin(source, area).ok());
    TEST_ASSERT_TRUE(preview.step({4096, 0}, progress).ok());
    TEST_ASSERT_TRUE(preview.ready());
    preview.cancel();
    TEST_ASSERT_FALSE(preview.ready());
}

void test_bmp_large_image_is_bounded_and_clipped() {
    // Max-size monochrome image. White top half and black bottom half.
    static uint8_t data[62 + 64 * 500]{};
    data[0] = 'B'; data[1] = 'M'; data[2] = sizeof(data) & 255; data[3] = sizeof(data) >> 8;
    data[10] = 62; data[14] = 40; data[18] = data[22] = 244;
    data[19] = data[23] = 1; data[26] = data[28] = 1;
    data[58] = data[59] = data[60] = 255;
    std::memset(data + 62 + 64 * 250, 255, 64 * 250);
    MemoryReadStream source(data, sizeof(data));
    gfx::BmpPreview preview;
    gfx::StaticFramebuffer<400, 300> fb;
    auto canvas = fb.makeCanvas();
    TEST_ASSERT_TRUE(preview.begin(source, canvas.bounds()).ok());
    core::TaskProgress progress{};
    for (int i = 0; !preview.isDone() && i < 300; ++i)
        TEST_ASSERT_TRUE(preview.step({4096, 8}, progress).ok());
    TEST_ASSERT_TRUE(preview.ready());
    TEST_ASSERT_EQUAL_UINT32(progress.total, progress.done);
    canvas.clear(true);
    canvas.setClip({0, 0, 197, 300});
    preview.draw(canvas, canvas.bounds());
    TEST_ASSERT_FALSE(canvas.getPixel(49, 200));
    TEST_ASSERT_FALSE(canvas.getPixel(50, 100));
    TEST_ASSERT_TRUE(canvas.getPixel(50, 200));
    TEST_ASSERT_TRUE(canvas.getPixel(196, 299));
    TEST_ASSERT_FALSE(canvas.getPixel(197, 299));
}

void test_bmp_wallpaper_streams_centered_rows_and_rejects_short_reads() {
    // 3x2 bottom-up 24-bit BMP. The logical top-left and bottom-right pixels
    // are black, with white pixels between them. Rows include BMP padding.
    uint8_t data[78]{};
    data[0] = 'B'; data[1] = 'M'; data[2] = sizeof(data);
    data[10] = 54; data[14] = 40; data[18] = 3; data[22] = 2;
    data[26] = 1; data[28] = 24; data[30] = 0;
    const unsigned stride = 12;
    // File row 0 is logical bottom: white, white, black.
    for (unsigned i = 0; i < 6; ++i) data[54 + i] = 255;
    data[54 + 8] = 0; data[54 + 9] = 0; data[54 + 10] = 0;
    data[54 + stride + 0] = 0; data[54 + stride + 1] = 0; data[54 + stride + 2] = 0;
    data[54 + stride + 3] = 255; data[54 + stride + 4] = 255; data[54 + stride + 5] = 255;
    data[54 + stride + 6] = 255; data[54 + stride + 7] = 255; data[54 + stride + 8] = 255;

    MemoryReadStream source(data, sizeof(data));
    gfx::StaticFramebuffer<16, 12> fb;
    auto canvas = fb.makeCanvas();
    canvas.clear(false);  // A smaller wallpaper must cover the previous screen.
    TEST_ASSERT_TRUE(gfx::renderBmpWallpaper(canvas, source, canvas.bounds()).ok());
    TEST_ASSERT_TRUE(canvas.getPixel(6, 5));
    TEST_ASSERT_TRUE(canvas.getPixel(8, 6));
    TEST_ASSERT_FALSE(canvas.getPixel(7, 5));
    TEST_ASSERT_FALSE(canvas.getPixel(7, 6));
    TEST_ASSERT_FALSE(canvas.getPixel(0, 0));

    ShortReadMemoryStream shortSource(data, sizeof(data));
    shortSource.shortReadOnceAt(54u);
    canvas.clear(false);
    TEST_ASSERT_FALSE(gfx::renderBmpWallpaper(canvas, shortSource, canvas.bounds()).ok());
    TEST_ASSERT_TRUE(canvas.getPixel(6, 5));
    TEST_ASSERT_TRUE(canvas.getPixel(0, 0));
}

void test_jpeg_preview_incremental_blocks_and_bounds() {
    MemoryReadStream source(kJpegSample, kJpegSampleSize);
    gfx::JpegPreview preview;
    gfx::StaticFramebuffer<296, 128> fb;
    auto canvas = fb.makeCanvas();
    canvas.clear(true);
    const core::Rect area{0, 16, 296, 112};
    TEST_ASSERT_TRUE(preview.begin(source, area).ok());

    core::TaskProgress progress{};
    TEST_ASSERT_TRUE(preview.step({0u, 0u}, progress).ok());
    TEST_ASSERT_EQUAL_UINT32(0, progress.done);
    TEST_ASSERT_EQUAL_UINT32(13 * 7, progress.total);
    for (uint32_t i = 1; i <= 91; ++i) {
        TEST_ASSERT_FALSE(preview.ready());
        TEST_ASSERT_FALSE(preview.isDone());
        TEST_ASSERT_TRUE(preview.step({4096u, 0u}, progress).ok());
        TEST_ASSERT_EQUAL_UINT32(i, progress.done);
        if (i == 90) {
            preview.draw(canvas, area);
            for (size_t j = 0; j < canvas.bufferBytes(); ++j)
                TEST_ASSERT_EQUAL_HEX8(0xff, canvas.data()[j]);
        }
    }
    TEST_ASSERT_TRUE(preview.ready());
    TEST_ASSERT_TRUE(preview.isDone());
    TEST_ASSERT_EQUAL_UINT32(progress.total, progress.done);
    preview.draw(canvas, area);
    const core::Rect target{48, 22, 200, 100};
    unsigned ink = 0u;
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 296; ++x) {
            if (!canvas.getPixel(x, y)) continue;
            TEST_ASSERT_TRUE(x >= target.x && x < target.right() && y >= target.y && y < target.bottom());
            ++ink;
        }
    }
    TEST_ASSERT_GREATER_THAN_UINT(6000u, ink);
    TEST_ASSERT_LESS_THAN_UINT(14000u, ink);
    TEST_ASSERT_TRUE(canvas.getPixel(48, 22));
    TEST_ASSERT_FALSE(canvas.getPixel(247, 121));
    preview.cancel();
    TEST_ASSERT_FALSE(preview.ready());
}

void test_jpeg_preview_rejects_truncated_and_progressive_inputs() {
    const core::Rect area{0, 0, 296, 112};
    MemoryReadStream truncated(kJpegSample, 16u);
    gfx::JpegPreview preview;
    TEST_ASSERT_FALSE(preview.begin(truncated, area).ok());
    TEST_ASSERT_TRUE(preview.failed());

    // A progressive SOF2 frame marker must be rejected as unsupported.
    uint8_t header[256];
    std::memcpy(header, kJpegSample, sizeof(header));
    size_t sof = 1;
    while (sof < sizeof(header) && (header[sof - 1] != 0xff || header[sof] != 0xc0)) ++sof;
    TEST_ASSERT_TRUE(sof + 7 < sizeof(header));
    header[sof] = 0xc2;
    MemoryReadStream unsupported(header, sizeof(header));
    TEST_ASSERT_TRUE(preview.begin(unsupported, area).code == core::ErrorCode::kUnsupported);
    TEST_ASSERT_TRUE(preview.failed());
    header[sof] = 0xc0;
    header[sof + 2] = 3;  // truncated component table
    TEST_ASSERT_TRUE(preview.begin(unsupported, area).code == core::ErrorCode::kCorrupted);

    MemoryReadStream oversized(nullptr, gfx::JpegPreview::kMaxBytes + 1);
    TEST_ASSERT_TRUE(preview.begin(oversized, area).code == core::ErrorCode::kUnsupported);
    core::TaskProgress progress{};
    for (size_t len : {kJpegSampleSize / 2, kJpegSampleSize - 1}) {
        MemoryReadStream partial(kJpegSample, len);
        TEST_ASSERT_TRUE(preview.begin(partial, area).ok());
        core::Status result = core::Status::Ok();
        for (unsigned i = 0; i < 91 && !preview.isDone(); ++i)
            result = preview.step({1, 0}, progress);
        TEST_ASSERT_FALSE(result.ok());
        TEST_ASSERT_TRUE(preview.failed());
        TEST_ASSERT_FALSE(preview.ready());
        TEST_ASSERT_TRUE(preview.isDone());
    }
    ShortReadMemoryStream retry(kJpegSample, kJpegSampleSize);
    retry.shortReadOnceAt(1024);
    TEST_ASSERT_TRUE(preview.begin(retry, area).ok());
    for (unsigned i = 0; i < 91 && !preview.isDone(); ++i) preview.step({1, 0}, progress);
    TEST_ASSERT_TRUE(preview.failed());
    TEST_ASSERT_TRUE(preview.begin(retry, area).ok());
    for (unsigned i = 0; i < 91; ++i) TEST_ASSERT_TRUE(preview.step({1, 0}, progress).ok());
    TEST_ASSERT_TRUE(preview.ready());
    TEST_ASSERT_FALSE(preview.failed());
}

void test_jpeg_preview_bounds_metadata_and_mcu_count() {
    static uint8_t input[kJpegSampleSize + 64 * 5];
    const core::Rect area{0, 0, 296, 112};
    gfx::JpegPreview preview;
    // Each APP15 segment contains one byte, skipped via the cursor.
    std::memcpy(input, kJpegSample, 2);
    const uint8_t app15[] = {0xff, 0xef, 0, 3, 0};
    for (unsigned i = 0; i < 64; ++i)
        std::memcpy(input + 2 + i * sizeof(app15), app15, sizeof(app15));
    std::memcpy(input + 2 + 64 * sizeof(app15), kJpegSample + 2, kJpegSampleSize - 2);
    MemoryReadStream metadata(input, sizeof(input));
    TEST_ASSERT_TRUE(preview.begin(metadata, area).code == core::ErrorCode::kUnsupported);
    TEST_ASSERT_TRUE(preview.isDone());

    std::memcpy(input, kJpegSample, kJpegSampleSize);
    size_t sof = 1;
    while (sof < kJpegSampleSize && (input[sof - 1] != 0xff || input[sof] != 0xc0)) ++sof;
    TEST_ASSERT_TRUE(sof + 7 < kJpegSampleSize);
    // A 4096x4096 4:2:0 header declares exactly 256x256 MCUs.
    input[sof + 4] = input[sof + 6] = 0x10;
    input[sof + 5] = input[sof + 7] = 0;
    MemoryReadStream large(input, kJpegSampleSize);
    TEST_ASSERT_TRUE(preview.begin(large, area).ok());
    core::TaskProgress progress{};
    TEST_ASSERT_TRUE(preview.step({0, 0}, progress).ok());
    TEST_ASSERT_EQUAL_UINT32(gfx::JpegPreview::kMaxMcus, progress.total);
    preview.cancel();
    input[sof + 7] = 1;
    TEST_ASSERT_TRUE(preview.begin(large, area).code == core::ErrorCode::kUnsupported);
    TEST_ASSERT_TRUE(preview.isDone());
    TEST_ASSERT_FALSE(preview.ready());
}

void test_canvas_dual_viewports_and_clipping() {
    // 2.9" viewport (296x128)
    static gfx::StaticFramebuffer<296, 128> fb29;
    gfx::Canvas c29 = fb29.makeCanvas();
    c29.clear(true);
    TEST_ASSERT_EQUAL_UINT16(296u, c29.width());
    TEST_ASSERT_EQUAL_UINT16(128u, c29.height());

    // Clip rect strictly confines drawing
    c29.setClip({10, 10, 20, 20});
    c29.fillRect(0, 0, 50, 50, true);
    TEST_ASSERT_FALSE(c29.getPixel(9, 10));
    TEST_ASSERT_FALSE(c29.getPixel(30, 10));
    TEST_ASSERT_TRUE(c29.getPixel(10, 10));
    TEST_ASSERT_TRUE(c29.getPixel(29, 29));

    // Portrait mode swaps logical width and height cleanly
    c29.setPortrait(true);
    TEST_ASSERT_EQUAL_UINT16(128u, c29.width());
    TEST_ASSERT_EQUAL_UINT16(296u, c29.height());
    c29.clear(true);
    c29.setPixel(5, 290, true);
    TEST_ASSERT_TRUE(c29.getPixel(5, 290));
    TEST_ASSERT_FALSE(c29.getPixel(6, 290));

    // 4.2" viewport (400x300)
    static gfx::StaticFramebuffer<400, 300> fb42;
    gfx::Canvas c42 = fb42.makeCanvas();
    c42.clear(true);
    TEST_ASSERT_EQUAL_UINT16(400u, c42.width());
    TEST_ASSERT_EQUAL_UINT16(300u, c42.height());
    c42.fillHalftone({0, 0, 16, 16}, 8);  // 50% Bayer halftone
    int dark = 0;
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            if (c42.getPixel(x, y)) ++dark;
        }
    }
    TEST_ASSERT_EQUAL_INT(128, dark);
}

void test_stream_rfnt_and_font_renderer_fallback() {
    uint8_t rfntBuf[256] = {};
    const size_t rfntLen = buildTestRfnt(rfntBuf, sizeof(rfntBuf));
    TEST_ASSERT_GREATER_THAN_UINT(0u, rfntLen);

    MemoryReadStream stream(rfntBuf, rfntLen);
    gfx::StreamRfntFont extFont;
    TEST_ASSERT_TRUE(extFont.open(&stream));
    TEST_ASSERT_EQUAL_UINT8(16u, extFont.pixelSize());
    TEST_ASSERT_EQUAL_UINT32(2u, extFont.glyphCount());

    gfx::EmergencyFont emergency;
    gfx::FontRenderer renderer(&extFont, &emergency);

    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    canvas.clear(true);

    // Draws 'A' (from extFont), '配' (fallback to emergency, scaled 12->16), and U+9FA0 (from extFont)
    const char* sample = "A\xE9\x85\x8D\xE9\xBE\xA0";
    const uint16_t drawnW = renderer.drawText(canvas, 4, 4, sample, true);
    TEST_ASSERT_EQUAL_UINT16(8u + 16u + 16u, drawnW);

    // Second render of U+9FA0 hits LRU cache
    const uint32_t hitsBefore = extFont.cacheHits();
    uint8_t scratch[72] = {};
    gfx::GlyphMetrics gm{};
    TEST_ASSERT_TRUE(extFont.loadGlyph(0x9FA0u, gm, scratch, sizeof(scratch)));
    TEST_ASSERT_GREATER_THAN_UINT32(hitsBefore, extFont.cacheHits());
}

void test_rfnt_bitmap_failure_draws_emergency_glyph_and_recovers() {
    uint8_t bytes[128]{};
    const size_t len = buildTestRfnt(bytes, sizeof(bytes));
    TEST_ASSERT_GREATER_THAN_UINT(0, len);
    gfx::RfntGlyphEntry entry{};
    std::memcpy(&entry, bytes + sizeof(gfx::RfntHeader), sizeof(entry));
    gfx::EmergencyFont emergency;
    gfx::StaticFramebuffer<16, 24> reference, actual;
    auto expected = reference.makeCanvas();
    auto canvas = actual.makeCanvas();
    expected.clear(true);
    gfx::FontRenderer builtIn(&emergency);
    builtIn.setTargetPixelSize(16);
    builtIn.drawText(expected, 0, 0, "A", true);

    for (bool shortRead : {true, false}) {
        ShortReadMemoryStream stream(bytes, len);
        auto glyph = entry;
        if (shortRead) stream.shortReadOnceAt(glyph.bitmapOffset);
        else glyph.bitmapOffset = UINT32_MAX;
        std::memcpy(bytes + sizeof(gfx::RfntHeader), &glyph, sizeof(glyph));
        gfx::StreamRfntFont font;
        TEST_ASSERT_TRUE(font.open(&stream)); // The header and table still fit.
        gfx::FontRenderer renderer(&font, &emergency);
        canvas.clear(true);
        renderer.drawText(canvas, 0, 0, "A", true);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), canvas.data(), canvas.bufferBytes());
        if (shortRead) {
            uint8_t scratch[72]{};
            gfx::GlyphMetrics recovered{};
            TEST_ASSERT_TRUE(font.loadGlyph('A', recovered, scratch, sizeof(scratch)));
            TEST_ASSERT_EQUAL_UINT8(0x18, recovered.bitmap[0]);
        }
    }
}

void test_stream_rfnt_punct_probe_near_table_tail() {
    // Sorted table whose punctuation entries sit just past the last gallop probe.
    // Regression guard for the monotonic lower-bound probe used during open().
    constexpr uint32_t kGlyphCount = 24u;
    constexpr uint32_t kBaseOff = sizeof(gfx::RfntHeader) + kGlyphCount * sizeof(gfx::RfntGlyphEntry);
    static uint8_t buf[kBaseOff]{};
    std::memset(buf, 0, sizeof(buf));

    gfx::RfntHeader hdr{};
    std::memcpy(hdr.magic, "RFNT", 4);
    hdr.version = 1;
    hdr.pixelSize = 16;
    hdr.lineHeight = 18;
    hdr.ascent = 14;
    hdr.glyphCount = kGlyphCount;
    std::memcpy(buf, &hdr, sizeof(hdr));

    gfx::RfntGlyphEntry entries[kGlyphCount]{};
    for (uint32_t i = 0; i < 16; ++i) {
        entries[i] = {0x20u + i, kBaseOff, 0, 0, 5, 0};
    }
    entries[16] = {0x30u, kBaseOff, 0, 0, 6, 0};
    entries[17] = {0x31u, kBaseOff, 0, 0, 7, 0};
    entries[18] = {0x7Fu, kBaseOff, 0, 0, 8, 0};
    entries[19] = {0x80u, kBaseOff, 0, 0, 8, 0};
    entries[20] = {0x81u, kBaseOff, 0, 0, 8, 0};
    entries[21] = {0x82u, kBaseOff, 0, 0, 8, 0};
    entries[22] = {0x2014u, kBaseOff, 0, 0, 9, 0};
    entries[23] = {0x2018u, kBaseOff, 0, 0, 10, 0};
    std::memcpy(buf + sizeof(hdr), entries, sizeof(entries));

    MemoryReadStream stream(buf, sizeof(buf));
    gfx::StreamRfntFont font;
    TEST_ASSERT_TRUE(font.open(&stream));

    uint8_t adv = 0;
    TEST_ASSERT_TRUE(font.measureAdvance(0x30u, adv));
    TEST_ASSERT_EQUAL_UINT8(6u, adv);
    TEST_ASSERT_TRUE(font.measureAdvance(0x2014u, adv));
    TEST_ASSERT_EQUAL_UINT8(9u, adv);
    TEST_ASSERT_TRUE(font.measureAdvance(0x2018u, adv));
    TEST_ASSERT_EQUAL_UINT8(10u, adv);
    TEST_ASSERT_FALSE(font.measureAdvance(0xFF1Fu, adv));
}

template <typename Font>
void check_short_glyph_read() {
    constexpr uint32_t kGlyphCount = Font::kCacheSlots + 1u;
    constexpr uint32_t kBitmapOffset = sizeof(gfx::RfntHeader) +
                                       kGlyphCount * sizeof(gfx::RfntGlyphEntry);
    static uint8_t buf[kBitmapOffset + kGlyphCount * 2u]{};
    std::memset(buf, 0, sizeof(buf));

    gfx::RfntHeader header{};
    std::memcpy(header.magic, "RFNT", 4);
    header.version = 1u;
    header.pixelSize = 16u;
    header.lineHeight = 18u;
    header.ascent = 14u;
    header.glyphCount = kGlyphCount;
    std::memcpy(buf, &header, sizeof(header));

    gfx::RfntGlyphEntry entries[kGlyphCount]{};
    for (uint32_t i = 0u; i < kGlyphCount; ++i) {
        entries[i] = {0x100u + i, kBitmapOffset + i * 2u, 8u, 2u, 8u, 0};
        buf[kBitmapOffset + i * 2u] = static_cast<uint8_t>(0x20u + i);
        buf[kBitmapOffset + i * 2u + 1u] = static_cast<uint8_t>(0x80u + i);
    }
    std::memcpy(buf + sizeof(header), entries, sizeof(entries));

    ShortReadMemoryStream stream(buf, sizeof(buf));
    Font font;
    TEST_ASSERT_TRUE(font.open(&stream));
    uint8_t scratch[72]{};
    gfx::GlyphMetrics glyph{};
    for (uint32_t i = 0u; i < Font::kCacheSlots; ++i) {
        TEST_ASSERT_TRUE(font.loadGlyph(0x100u + i, glyph, scratch, sizeof(scratch)));
    }

    stream.shortReadOnceAt(entries[kGlyphCount - 1u].bitmapOffset);
    TEST_ASSERT_FALSE(font.loadGlyph(0x100u + kGlyphCount - 1u, glyph,
                                     scratch, sizeof(scratch)));
    TEST_ASSERT_TRUE(font.loadGlyph(0x100u, glyph, scratch, sizeof(scratch)));
    TEST_ASSERT_EQUAL_UINT8(0x20u, glyph.bitmap[0]);
    TEST_ASSERT_EQUAL_UINT8(0x80u, glyph.bitmap[1]);
}

void test_stream_rfnt_short_glyph_read_does_not_corrupt_cached_glyph() {
    check_short_glyph_read<gfx::StreamRfntFont>();
    check_short_glyph_read<gfx::UiStreamRfntFont>();
}

void test_scaled_clock_glyphs_use_the_same_grid_under_clipping() {
    using Size = gfx::DisplayNumeralSize;
    gfx::StaticFramebuffer<160, 48> source;
    gfx::StaticFramebuffer<320, 96> scaled;
    auto base = source.makeCanvas();
    auto canvas = scaled.makeCanvas();
    base.clear();
    const int width = gfx::drawDisplayNumerals(base, 0, 0, "08:25", Size::kLarge);
    TEST_ASSERT_EQUAL_INT(158, width);
    canvas.clear();
    for (int x = 0; x < 320; x += 13) {
        canvas.setClip({static_cast<int16_t>(x), 0, 13, 96});
        TEST_ASSERT_EQUAL_INT(width * 2, gfx::drawDisplayNumerals(canvas, 2, 3, "08:25", Size::kLarge200));
    }
    canvas.resetClip();
    for (int y = 0; y < 88; ++y) {
        for (int x = 0; x < 2 * width; ++x) {
            TEST_ASSERT_EQUAL(base.getPixel(x / 2, y / 2), canvas.getPixel(x + 2, y + 3));
        }
    }
    canvas.clear();
    canvas.setClip({11, 7, 33, 39});
    const auto drawn = gfx::drawDisplayNumerals(canvas, 0, 0, "08:25", Size::kLarge150);
    TEST_ASSERT_EQUAL_UINT16(gfx::measureDisplayNumerals("08:25", Size::kLarge150), drawn);
    for (int y = 0; y < 66; ++y) {
        for (int x = 0; x < 52; ++x) {
            const bool ink = x >= 11 && x < 44 && y >= 7 && y < 46 && base.getPixel(x * 35 / 52, y * 44 / 66);
            TEST_ASSERT_EQUAL(ink, canvas.getPixel(x, y));
        }
    }
}

void test_clock_punctuation_centers_visible_ink_on_the_digit_height() {
    using Size = gfx::DisplayNumeralSize;
    gfx::StaticFramebuffer<64, 112> fb;
    auto canvas = fb.makeCanvas();
    for (auto size : {Size::kLarge160, Size::kLarge175, Size::kLarge225, Size::kLarge238}) {
        const int height = gfx::displayNumeralsHeight(size);
        for (const char* mark : {":", "-"}) {
            canvas.clear();
            const int width = gfx::drawDisplayNumerals(canvas, 0, 0, mark, size);
            TEST_ASSERT_EQUAL_INT(gfx::measureDisplayNumerals(mark, size), width);
            int first = height, last = -1, bands = 0;
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    if (!canvas.getPixel(x, y)) continue;
                    if (last < 0) first = y;
                    if (last < 0 || y > last + 1) ++bands;
                    last = y;
                    break;
                }
            }
            TEST_ASSERT_EQUAL_INT(*mark == ':' ? 2 : 1, bands);
            TEST_ASSERT_INT_WITHIN(1, first, height - 1 - last);
        }
    }
}

void test_scaled_temperatures_keep_sign_and_decimal_under_clipping() {
    using Size = gfx::DisplayNumeralSize;
    gfx::StaticFramebuffer<80, 24> source;
    gfx::StaticFramebuffer<160, 48> scaled;
    auto base = source.makeCanvas();
    auto canvas = scaled.makeCanvas();
    base.clear();
    TEST_ASSERT_EQUAL_INT(71, gfx::drawDisplayNumerals(base, 0, 0, "-60.5", Size::kMedium));
    for (auto size : {Size::kMedium150, Size::kMedium200}) {
        const bool twice = size == Size::kMedium200;
        const int height = twice ? 40 : 30;
        const int width = twice ? 142 : 106;
        TEST_ASSERT_EQUAL_INT(height, gfx::displayNumeralsHeight(size));
        TEST_ASSERT_EQUAL_INT(width, gfx::measureDisplayNumerals("-60.5", size));
        canvas.resetClip();
        canvas.clear();
        for (int16_t x = 0; x < width; x += 7) {
            canvas.setClip({x, 0, 7, 48});
            TEST_ASSERT_EQUAL_INT(width, gfx::drawDisplayNumerals(canvas, 0, 0, "-60.5", size));
        }
        canvas.resetClip();
        if (twice) {
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    TEST_ASSERT_EQUAL(base.getPixel(x / 2, y / 2), canvas.getPixel(x, y));
                }
            }
        } else {
            // The 13 px minus advances 19 px. The decimal starts after two 24 px digits.
            for (int y = 0; y < 7; ++y) {
                for (int x = 0; x < 12; ++x) {
                    TEST_ASSERT_EQUAL(base.getPixel(45 + x * 8 / 12, 15 + y * 5 / 7),
                                      canvas.getPixel(67 + x, 22 + y));
                }
            }
        }
    }
}

void test_lucide_icons_and_qr_and_utf8() {
    static gfx::StaticFramebuffer<296, 128> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    canvas.clear(true);
    canvas.drawBitmap1BppProgmem(8, 8, gfx::icons::kBookOpen24, 24, 24, true);
    int ink = 0;
    for (int y = 8; y < 32; ++y) {
        for (int x = 8; x < 32; ++x) {
            if (canvas.getPixel(x, y)) ++ink;
        }
    }
    TEST_ASSERT_GREATER_THAN_INT(20, ink);

    // QR Code Wi-Fi formatting & encoding
    char payload[96] = {};
    TEST_ASSERT_TRUE(gfx::QrCode::formatWifiPayload("InkSlip", "12345678", payload, sizeof(payload)));
    TEST_ASSERT_EQUAL_STRING("WIFI:T:WPA;S:InkSlip;P:12345678;;", payload);
    gfx::QrCode qr;
    TEST_ASSERT_TRUE(qr.encode(payload));
    TEST_ASSERT_TRUE(qr.valid());
    TEST_ASSERT_TRUE(qr.module(0, 0));  // Top-left finder corner is always dark

    // UTF-8 valid & truncated detection
    const char utf8Str[] = "\xE5\xA2\xA8";  // '墨' U+58A8
    const auto full = gfx::decodeUtf8(utf8Str, 3);
    TEST_ASSERT_TRUE(full.valid);
    TEST_ASSERT_EQUAL_UINT32(0x58A8u, full.codepoint);
    const auto trunc = gfx::decodeUtf8(utf8Str, 2);
    TEST_ASSERT_FALSE(trunc.valid);
    TEST_ASSERT_TRUE(trunc.truncated);
}

void test_qr_byte_mode_version_boundaries_and_reuse() {
    // Row-major module fingerprints from the previous encoder, one byte per module.
    struct Sample { uint8_t length, version; uint32_t fingerprint; };
    const Sample cases[] = {
        {1, 1, 0x572c5521u}, {17, 1, 0x62fe537du}, {18, 2, 0x12aa638bu},
        {32, 2, 0xb85ed6c9u}, {33, 3, 0xe4de3875u}, {53, 3, 0x83579e21u},
        {54, 4, 0x6a61a8cbu}, {78, 4, 0xc2214f43u}, {79, 5, 0x962af7d9u},
        {106, 5, 0x65e3d67bu}, {1, 1, 0x572c5521u},
    };
    uint8_t data[gfx::QrCode::kMaxBytes + 1];
    for (unsigned i = 0; i < sizeof(data); ++i) data[i] = static_cast<uint8_t>(i * 113u + 71u);
    gfx::QrCode qr;
    TEST_ASSERT_FALSE(qr.module(0, 0));
    for (const auto& sample : cases) {
        TEST_ASSERT_TRUE(qr.encode(data, sample.length));
        TEST_ASSERT_EQUAL_UINT8(sample.version, qr.version());
        TEST_ASSERT_EQUAL_UINT8(17 + 4 * sample.version, qr.size());
        uint32_t hash = 2166136261u;
        for (uint8_t y = 0; y < qr.size(); ++y) {
            for (uint8_t x = 0; x < qr.size(); ++x)
                hash = (hash ^ static_cast<uint32_t>(qr.module(x, y))) * 16777619u;
        }
        TEST_ASSERT_EQUAL_HEX32(sample.fingerprint, hash);
    }
    TEST_ASSERT_FALSE(qr.encode(nullptr));
    TEST_ASSERT_FALSE(qr.valid());
    TEST_ASSERT_FALSE(qr.module(0, 0));
    TEST_ASSERT_FALSE(qr.encode(data, sizeof(data)));
    TEST_ASSERT_FALSE(qr.encode(data, 0));
    TEST_ASSERT_TRUE(qr.encode(data, 1));
}

void test_draw_text_ellipsis_keep_ext() {
    static gfx::StaticFramebuffer<296, 32> fbActual;
    static gfx::StaticFramebuffer<296, 32> fbExpected;
    gfx::EmergencyFont emergency;
    gfx::FontRenderer font(&emergency);
    font.setTargetPixelSize(12);

    auto assertMatches = [&](const char* input, uint16_t maxW, const char* expected) {
        gfx::Canvas cAct = fbActual.makeCanvas();
        gfx::Canvas cExp = fbExpected.makeCanvas();
        cAct.clear(true);
        cExp.clear(true);
        const uint16_t wAct = font.drawTextEllipsisKeepExt(cAct, 0, 4, maxW, input, true);
        const uint16_t wExp = font.drawText(cExp, 0, 4, expected, true);
        TEST_ASSERT_EQUAL_UINT16(wExp, wAct);
        TEST_ASSERT_LESS_OR_EQUAL_UINT16(maxW, wAct);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(cExp.data(), cAct.data(), cAct.bufferBytes());
    };

    // 1. Short filename fits completely without ellipsis.
    assertMatches("book.txt", 120, "book.txt");

    // 2. Long filename preserves extension without producing "....".
    const uint16_t targetW = font.measureText("very_long...txt");
    assertMatches("very_long_book_name_2026.txt", targetW, "very_long...txt");

    // 3. Long .rfnt font filename preserves 4-char extension.
    const uint16_t rfntW = font.measureText("fusion_pix...rfnt");
    assertMatches("fusion_pixel_12px_proportional.rfnt", rfntW, "fusion_pix...rfnt");

    // 4. Trailing dots or spaces before ellipsis are trimmed to avoid "....ext" or " ...ext".
    const uint16_t dotTrimW = font.measureText("book.. ...txt");
    assertMatches("book..   extra.txt", dotTrimW, "book...txt");

    // 5. Fallback to standard drawTextEllipsis for dotfile, no extension, overly long ext, or tiny width.
    auto assertFallsBack = [&](const char* input, uint16_t maxW) {
        gfx::Canvas cAct = fbActual.makeCanvas();
        gfx::Canvas cExp = fbExpected.makeCanvas();
        cAct.clear(true);
        cExp.clear(true);
        const uint16_t wAct = font.drawTextEllipsisKeepExt(cAct, 0, 4, maxW, input, true);
        const uint16_t wExp = font.drawTextEllipsis(cExp, 0, 4, maxW, input, true);
        TEST_ASSERT_EQUAL_UINT16(wExp, wAct);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(cExp.data(), cAct.data(), cAct.bufferBytes());
    };

    assertFallsBack(".hidden_configuration_file_name", 80);
    assertFallsBack("filename_without_any_extension", 80);
    assertFallsBack("file.superlongextensionname", 80);
    assertFallsBack("long_file.txt", static_cast<uint16_t>(font.measureText("...txt") + 1u));
}

void test_stream_rfnt_lookup_reads_and_no_double_search_on_missing() {
    class CountingStream final : public core::IReadStream {
    public:
        CountingStream(const uint8_t* data, uint32_t size) : data_(data), size_(size) {}
        uint32_t size() const override { return size_; }
        size_t readAt(uint32_t offset, uint8_t* dst, size_t len) const override {
            ++reads;
            if (!dst || offset >= size_) return 0u;
            const size_t avail = static_cast<size_t>(size_ - offset);
            const size_t take = (len < avail) ? len : avail;
            std::memcpy(dst, data_ + offset, take);
            return take;
        }
        mutable uint32_t reads = 0u;
    private:
        const uint8_t* data_;
        uint32_t size_;
    };

    // 95 ASCII + 4096 CJK (every 5th codepoint in U+4E00..U+9FFF) + 4 full-width = 4195 glyphs
    constexpr uint32_t kAsciiCount = 95u;
    constexpr uint32_t kCjkCount = 4096u;
    constexpr uint32_t kTailCount = 4u;
    constexpr uint32_t kGlyphCount = kAsciiCount + kCjkCount + kTailCount;
    constexpr uint32_t kBaseOff = sizeof(gfx::RfntHeader) + kGlyphCount * sizeof(gfx::RfntGlyphEntry);
    static uint8_t buf[kBaseOff + 2u]{};
    std::memset(buf, 0, sizeof(buf));
    buf[kBaseOff] = 0xAAu;
    buf[kBaseOff + 1u] = 0x55u;

    gfx::RfntHeader hdr{};
    std::memcpy(hdr.magic, "RFNT", 4);
    hdr.version = 1u;
    hdr.pixelSize = 16u;
    hdr.lineHeight = 18u;
    hdr.ascent = 14u;
    hdr.glyphCount = kGlyphCount;
    std::memcpy(buf, &hdr, sizeof(hdr));

    auto writeEntry = [&](uint32_t i, uint32_t cp, uint8_t adv) {
        gfx::RfntGlyphEntry e{cp, kBaseOff, 8u, 2u, adv, 0};
        std::memcpy(buf + sizeof(hdr) + i * sizeof(e), &e, sizeof(e));
    };
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < kAsciiCount; ++i) writeEntry(n++, 0x20u + i, 8u);
    for (uint32_t i = 0u; i < kCjkCount; ++i) writeEntry(n++, 0x4E00u + i * 5u, 16u);
    writeEntry(n++, 0xFF01u, 16u);
    writeEntry(n++, 0xFF0Cu, 16u);
    writeEntry(n++, 0xFF1Au, 16u);
    writeEntry(n++, 0xFF1Fu, 16u);

    CountingStream stream(buf, sizeof(buf));
    gfx::StreamRfntFont font;
    TEST_ASSERT_TRUE(font.open(&stream));

    // CJK lookup: interpolated probe + local gallop + batch tail + 1 bitmap read (vs 14+ binary probes)
    uint8_t scratch[72]{};
    gfx::GlyphMetrics gm{};
    stream.reads = 0u;
    const uint32_t targetCjk = 0x4E00u + 2000u * 5u;
    TEST_ASSERT_TRUE(font.loadGlyph(targetCjk, gm, scratch, sizeof(scratch)));
    TEST_ASSERT_EQUAL_UINT8(16u, gm.advanceX);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(8u, stream.reads);

    // Upper-range full-width punctuation (past U+9FFF) uses cjkHiIdx_ bracket
    stream.reads = 0u;
    TEST_ASSERT_TRUE(font.loadGlyph(0xFF0Cu, gm, scratch, sizeof(scratch)));
    TEST_ASSERT_EQUAL_UINT8(16u, gm.advanceX);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(3u, stream.reads);

    // Absent non-CJK glyph in measureCodepoint must not run a duplicate loadGlyph() search
    gfx::EmergencyFont emergency;
    gfx::FontRenderer renderer(&font, &emergency);
    stream.reads = 0u;
    uint8_t adv = 0u;
    TEST_ASSERT_FALSE(font.measureAdvance(0x2605u, adv));
    const uint32_t singleSearchReads = stream.reads;
    stream.reads = 0u;
    (void)renderer.measureCodepoint(0x2605u);
    TEST_ASSERT_EQUAL_UINT32(singleSearchReads, stream.reads);
}

void test_font_renderer_fffd_draws_hollow_box_not_font_glyph() {
    // Build a font whose U+FFFD glyph is a solid 12x11 black square (like Fusion Pixel black-box ?).
    constexpr uint32_t kBaseOff = sizeof(gfx::RfntHeader) + sizeof(gfx::RfntGlyphEntry);
    uint8_t buf[kBaseOff + 22u]{};
    gfx::RfntHeader hdr{};
    std::memcpy(hdr.magic, "RFNT", 4);
    hdr.version = 1u;
    hdr.pixelSize = 12u;
    hdr.lineHeight = 14u;
    hdr.ascent = 10u;
    hdr.glyphCount = 1u;
    std::memcpy(buf, &hdr, sizeof(hdr));

    gfx::RfntGlyphEntry e{0xFFFDu, kBaseOff, 12u, 11u, 12u, 1};
    std::memcpy(buf + sizeof(hdr), &e, sizeof(e));
    std::memset(buf + kBaseOff, 0xFF, 22u);

    MemoryReadStream stream(buf, sizeof(buf));
    gfx::StreamRfntFont font;
    TEST_ASSERT_TRUE(font.open(&stream));

    gfx::FontRenderer renderer(&font, nullptr);
    static gfx::StaticFramebuffer<64, 32> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    canvas.clear(true);

    const uint16_t w = renderer.drawText(canvas, 4, 4, "\xEF\xBF\xBD", true);
    TEST_ASSERT_EQUAL_UINT16(12u, w);
    // Border of hollow missing box at (5, 5) is black ink (true)
    TEST_ASSERT_TRUE(canvas.getPixel(5, 5));
    // Interior center at (9, 9) must remain white paper (false), not filled black
    TEST_ASSERT_FALSE(canvas.getPixel(9, 9));
}

void test_copy_utf8_truncated_preserves_multibyte_boundaries() {
    const char* src = "\xE9\x9C\x9E\xE9\xB9\x9C\xE6\x96\x87\xE6\xA5\xB7\xE7\xAD\x89\xE5\xAE\xBD" "16.rfnt";
    char dst[32]{};
    for (size_t cap = 1u; cap <= 28u; ++cap) {
        const size_t n = gfx::copyUtf8Truncated(dst, cap, src);
        TEST_ASSERT_LESS_THAN_UINT(cap, n);
        TEST_ASSERT_EQUAL_CHAR('\0', dst[n]);
        TEST_ASSERT_TRUE(gfx::isValidUtf8(dst, n));
    }
    const char* emoji = "A\xF0\x9F\x98\x80Z";
    TEST_ASSERT_EQUAL_UINT(1u, gfx::copyUtf8Truncated(dst, 5u, emoji));
    TEST_ASSERT_EQUAL_STRING("A", dst);
    TEST_ASSERT_EQUAL_UINT(5u, gfx::copyUtf8Truncated(dst, 6u, emoji));
    TEST_ASSERT_TRUE(gfx::isValidUtf8(dst, 5u));
}

void test_font_renderer_clip_culling_and_blue_noise_dither() {
    struct CountingFont final : gfx::IFontSource {
        uint8_t pixelSize() const override { return 12u; }
        uint8_t lineHeight() const override { return 14u; }
        bool hasFastMeasure() const override { return true; }
        bool measureAdvance(uint32_t, uint8_t& out) const override {
            out = 6u;
            return true;
        }
        bool loadGlyph(uint32_t, gfx::GlyphMetrics& out, uint8_t*, size_t) const override {
            ++loads;
            out = {6u, 10u, 6u, 0, nullptr};
            return true;
        }
        mutable uint32_t loads = 0u;
    };
    CountingFont src;
    gfx::FontRenderer font(&src);
    static gfx::StaticFramebuffer<128, 64> fb;
    gfx::Canvas canvas = fb.makeCanvas();
    canvas.clear(true);

    // Entire line below clip: 0 loadGlyph() calls, exact width returned.
    canvas.setClip({0, 0, 128, 16});
    TEST_ASSERT_EQUAL_UINT16(60u, font.drawText(canvas, 0, 32, "0123456789", 10u, true));
    TEST_ASSERT_EQUAL_UINT32(0u, src.loads);

    // Horizontal clip in middle of line: only overlapping characters trigger loadGlyph().
    canvas.setClip({30, 0, 18, 16});
    TEST_ASSERT_EQUAL_UINT16(60u, font.drawText(canvas, 0, 0, "0123456789", 10u, true));
    TEST_ASSERT_LESS_THAN_UINT32(10u, src.loads);
    TEST_ASSERT_GREATER_THAN_UINT32(0u, src.loads);

    // 8x8 blue-noise dithering boundaries and exact 50% balance.
    uint32_t midInk = 0u;
    for (uint16_t y = 0; y < 8; ++y) {
        for (uint16_t x = 0; x < 8; ++x) {
            TEST_ASSERT_TRUE(gfx::ditherBlack(0u, x, y));
            TEST_ASSERT_FALSE(gfx::ditherBlack(255u, x, y));
            if (gfx::ditherBlack(128u, x, y)) ++midInk;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(32u, midInk);
}

void test_canvas_downscale_preserves_thin_strokes() {
    // 16x15 '上'-like glyph: 1-px vertical stem at col 7 (y=0..13),
    // 1-px mid bar at y=5 (x=7..13), and 1-px bottom bar at y=13 (x=1..14).
    constexpr uint16_t kSrcW = 16u;
    constexpr uint16_t kSrcH = 15u;
    constexpr int16_t kDstW = 12;
    constexpr int16_t kDstH = 11;
    uint8_t bmp[2u * kSrcH]{};
    auto setBit = [&](uint16_t sx, uint16_t sy) {
        bmp[sy * 2u + (sx >> 3)] |= static_cast<uint8_t>(0x80u >> (sx & 7u));
    };
    for (uint16_t sy = 0u; sy <= 13u; ++sy) setBit(7u, sy);
    for (uint16_t sx = 7u; sx <= 13u; ++sx) setBit(sx, 5u);
    for (uint16_t sx = 1u; sx <= 14u; ++sx) setBit(sx, 13u);

    gfx::StaticFramebuffer<32, 32> fullFb;
    gfx::StaticFramebuffer<32, 32> tiledFb;
    auto full = fullFb.makeCanvas();
    auto tiled = tiledFb.makeCanvas();
    full.clear(true);
    tiled.clear(true);
    full.drawBitmap1BppScaled(4, 3, bmp, kSrcW, kSrcH, kDstW, kDstH, true);
    for (int16_t cy = 0; cy < 32; cy += 3) {
        for (int16_t cx = 0; cx < 32; cx += 5) {
            tiled.setClip({cx, cy, 5, 3});
            tiled.drawBitmap1BppScaled(4, 3, bmp, kSrcW, kSrcH, kDstW, kDstH, true);
        }
    }
    tiled.resetClip();
    TEST_ASSERT_EQUAL_UINT8_ARRAY(full.data(), tiled.data(), full.bufferBytes());

    // Every row 0..10 must retain stem ink, and both horizontal bars must remain visible.
    for (int16_t dy = 0; dy < kDstH; ++dy) {
        bool rowHasStem = false;
        for (int16_t dx = 4; dx <= 6; ++dx) {
            if (full.getPixel(static_cast<int16_t>(4 + dx), static_cast<int16_t>(3 + dy))) {
                rowHasStem = true;
            }
        }
        TEST_ASSERT_TRUE(rowHasStem);
    }
    unsigned midBarInk = 0u;
    for (int16_t dx = 5; dx < kDstW; ++dx) {
        if (full.getPixel(static_cast<int16_t>(4 + dx), static_cast<int16_t>(3 + 4))) ++midBarInk;
    }
    TEST_ASSERT_GREATER_OR_EQUAL_UINT(5u, midBarInk);
    unsigned botBarInk = 0u;
    for (int16_t dx = 0; dx < kDstW; ++dx) {
        if (full.getPixel(static_cast<int16_t>(4 + dx), static_cast<int16_t>(3 + 10))) ++botBarInk;
    }
    TEST_ASSERT_GREATER_OR_EQUAL_UINT(8u, botBarInk);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_canvas_dual_viewports_and_clipping);
    RUN_TEST(test_canvas_downscale_preserves_thin_strokes);
    RUN_TEST(test_bmp_padded_rows_palette_bitfields_and_orientation);
    RUN_TEST(test_bmp_invalid_headers_short_row_and_retry);
    RUN_TEST(test_bmp_large_image_is_bounded_and_clipped);
    RUN_TEST(test_bmp_wallpaper_streams_centered_rows_and_rejects_short_reads);
    RUN_TEST(test_jpeg_preview_incremental_blocks_and_bounds);
    RUN_TEST(test_jpeg_preview_rejects_truncated_and_progressive_inputs);
    RUN_TEST(test_jpeg_preview_bounds_metadata_and_mcu_count);
    RUN_TEST(test_stream_rfnt_and_font_renderer_fallback);
    RUN_TEST(test_rfnt_bitmap_failure_draws_emergency_glyph_and_recovers);
    RUN_TEST(test_stream_rfnt_punct_probe_near_table_tail);
    RUN_TEST(test_stream_rfnt_short_glyph_read_does_not_corrupt_cached_glyph);
    RUN_TEST(test_scaled_clock_glyphs_use_the_same_grid_under_clipping);
    RUN_TEST(test_clock_punctuation_centers_visible_ink_on_the_digit_height);
    RUN_TEST(test_scaled_temperatures_keep_sign_and_decimal_under_clipping);
    RUN_TEST(test_stream_rfnt_lookup_reads_and_no_double_search_on_missing);
    RUN_TEST(test_font_renderer_fffd_draws_hollow_box_not_font_glyph);
    RUN_TEST(test_copy_utf8_truncated_preserves_multibyte_boundaries);
    RUN_TEST(test_font_renderer_clip_culling_and_blue_noise_dither);
    RUN_TEST(test_lucide_icons_and_qr_and_utf8);
    RUN_TEST(test_qr_byte_mode_version_boundaries_and_reuse);
    RUN_TEST(test_draw_text_ellipsis_keep_ext);
    return UNITY_END();
}
