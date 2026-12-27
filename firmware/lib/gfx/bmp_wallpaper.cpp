#include "bmp_wallpaper.h"
#include "thumbnail.h"

#include <cstring>

namespace gfx {
namespace {

using core::ErrorCode;
using core::Status;

constexpr uint16_t kMaxSide = 500u;
constexpr size_t kChunkBytes = 240u;

uint16_t le16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(le16(p)) |
           (static_cast<uint32_t>(le16(p + 2u)) << 16);
}

uint8_t luma(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint8_t>((77u * r + 150u * g + 29u * b + 128u) >> 8);
}

struct Header {
    uint32_t dataOffset = 0u;
    uint32_t fileSize = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t stride = 0u;
    uint32_t dib = 0u;
    uint32_t compression = 0u;
    uint32_t paletteOffset = 0u;
    uint16_t depth = 0u;
    uint16_t colors = 0u;
    bool topDown = false;
    bool rgb565 = false;
};

bool parseHeader(const core::IReadStream& source, Header& out, uint8_t* header) {
    if (source.size() < 54u || !source.readExact(0u, header, 54u)) return false;
    if (header[0] != 'B' || header[1] != 'M' || le16(header + 26u) != 1u) return false;

    const uint32_t dib = le32(header + 14u);
    if (dib != 40u && dib != 52u && dib != 56u && dib != 108u && dib != 124u) return false;
    const uint32_t rawHeight = le32(header + 22u);
    const bool topDown = (rawHeight & 0x80000000u) != 0u;
    const uint32_t height = topDown ? (0u - rawHeight) : rawHeight;
    const uint32_t width = le32(header + 18u);
    const uint16_t depth = le16(header + 28u);
    const uint32_t compression = le32(header + 30u);
    if (width == 0u || height == 0u || width > kMaxSide || height > kMaxSide ||
        (depth != 1u && depth != 4u && depth != 8u && depth != 16u && depth != 24u) ||
        (compression != 0u && !(compression == 3u && depth == 16u))) {
        return false;
    }

    const uint64_t stride64 = ((static_cast<uint64_t>(width) * depth + 31u) / 32u) * 4u;
    if (stride64 > UINT32_MAX) return false;
    const uint32_t stride = static_cast<uint32_t>(stride64);
    const uint32_t dataOffset = le32(header + 10u);
    const uint32_t fileSize = le32(header + 2u);
    const uint32_t headerEnd = 14u + dib;
    if (dataOffset < headerEnd || dataOffset > fileSize || fileSize > source.size() ||
        stride > UINT32_MAX / height || stride * height > fileSize - dataOffset) {
        return false;
    }

    out = {};
    out.dataOffset = dataOffset;
    out.fileSize = fileSize;
    out.width = width;
    out.height = height;
    out.stride = stride;
    out.dib = dib;
    out.compression = compression;
    out.depth = depth;
    out.topDown = topDown;
    if (depth <= 8u) {
        const uint32_t used = le32(header + 46u);
        const uint32_t limit = 1u << depth;
        if (used > limit || 4u * (used ? used : limit) > dataOffset - headerEnd) return false;
        out.colors = static_cast<uint16_t>(used ? used : limit);
        out.paletteOffset = headerEnd;
    } else if (compression == 3u) {
        if (dataOffset < 66u || !source.readExact(54u, header, 12u)) return false;
        const uint32_t red = le32(header);
        const uint32_t green = le32(header + 4u);
        const uint32_t blue = le32(header + 8u);
        out.rgb565 = red == 0xf800u && green == 0x07e0u && blue == 0x001fu;
        if (!out.rgb565 && !(red == 0x7c00u && green == 0x03e0u && blue == 0x001fu)) return false;
    }
    return true;
}

bool loadPalette(const core::IReadStream& source, const Header& hdr, uint8_t* palette) {
    uint8_t entry[4]{};
    for (uint16_t i = 0u; i < hdr.colors; ++i) {
        if (!source.readExact(hdr.paletteOffset + static_cast<uint32_t>(i) * 4u, entry, sizeof(entry))) {
            return false;
        }
        palette[i] = luma(entry[2], entry[1], entry[0]);
    }
    return true;
}

class RowReader final {
public:
    RowReader(const core::IReadStream& source, uint32_t offset, uint32_t bytes)
        : source_(source), offset_(offset), bytes_(bytes) {}

    bool next(uint8_t& out) {
        if (at_ == filled_) {
            if (pos_ >= bytes_) return false;
            const uint32_t remaining = bytes_ - pos_;
            const size_t want = remaining < sizeof(chunk_) ? remaining : sizeof(chunk_);
            const size_t got = source_.readAt(offset_ + pos_, chunk_, want);
            if (got != want) return false;
            pos_ += static_cast<uint32_t>(got);
            at_ = 0u;
            filled_ = static_cast<uint8_t>(got);
        }
        out = chunk_[at_++];
        return true;
    }

private:
    const core::IReadStream& source_;
    uint32_t offset_ = 0u;
    uint32_t bytes_ = 0u;
    uint32_t pos_ = 0u;
    uint8_t at_ = 0u;
    uint8_t filled_ = 0u;
    uint8_t chunk_[kChunkBytes]{};
};

bool readPixel(RowReader& row, uint16_t depth, bool rgb565, uint8_t* packed, uint8_t& packedBits,
               uint8_t& b, uint8_t& g, uint8_t& r, uint8_t& index) {
    if (depth <= 8u) {
        if (packedBits == 0u && !row.next(*packed)) return false;
        index = static_cast<uint8_t>(*packed >> (8u - depth));
        *packed = static_cast<uint8_t>(*packed << depth);
        packedBits = static_cast<uint8_t>(packedBits ? packedBits - depth : 8u - depth);
        return true;
    }
    if (depth == 16u) {
        uint8_t lo = 0u, hi = 0u;
        if (!row.next(lo) || !row.next(hi)) return false;
        const uint16_t value = static_cast<uint16_t>(lo | (static_cast<uint16_t>(hi) << 8));
        const uint8_t rv = static_cast<uint8_t>((value >> (rgb565 ? 11u : 10u)) & 31u);
        const uint8_t gv = static_cast<uint8_t>((value >> 5u) & (rgb565 ? 63u : 31u));
        const uint8_t bv = static_cast<uint8_t>(value & 31u);
        r = static_cast<uint8_t>(rv * 255u / 31u);
        g = static_cast<uint8_t>(gv * 255u / (rgb565 ? 63u : 31u));
        b = static_cast<uint8_t>(bv * 255u / 31u);
        return true;
    }
    if (!row.next(b) || !row.next(g) || !row.next(r)) return false;
    return true;
}

bool processRows(Canvas* canvas, const core::IReadStream& source, const Header& hdr,
                 core::Rect area, const uint8_t* palette, int16_t dstX, int16_t dstY,
                 uint16_t copyW, uint16_t copyH) {
    for (uint16_t dy = 0u; dy < copyH; ++dy) {
        const uint32_t sy = static_cast<uint32_t>(hdr.topDown ?
            (static_cast<uint32_t>(dy) + (hdr.height - copyH) / 2u) :
            (hdr.height - 1u - ((static_cast<uint32_t>(dy) + (hdr.height - copyH) / 2u))));
        RowReader row(source, hdr.dataOffset + sy * hdr.stride, hdr.stride);
        uint8_t packed = 0u;
        uint8_t packedBits = 0u;
        for (uint32_t sx = 0u; sx < hdr.width; ++sx) {
            uint8_t b = 0u, g = 0u, r = 0u, index = 0u;
            if (!readPixel(row, hdr.depth, hdr.rgb565, &packed, packedBits, b, g, r, index)) return false;
            uint8_t gray = 0u;
            if (hdr.depth <= 8u) {
                if (index >= hdr.colors) return false;
                gray = palette[index];
            } else {
                gray = luma(r, g, b);
            }
            const uint32_t left = (hdr.width - copyW) / 2u;
            if (sx >= left && sx < left + copyW && canvas) {
                const uint16_t dx = static_cast<uint16_t>(sx - left);
                const bool black = ditherBlack(gray, dstX + dx, dstY + dy);
                canvas->setPixel(static_cast<int16_t>(dstX + dx), static_cast<int16_t>(dstY + dy), black);
            }
        }
    }
    (void)area;
    return true;
}

}  // namespace

core::Status renderBmpWallpaper(Canvas& canvas, const core::IReadStream& source, core::Rect area) {
    if (area.empty() || source.size() < 54u) return Status::Fail(ErrorCode::kInvalidArgument);
    uint8_t header[64]{};
    Header hdr{};
    if (!parseHeader(source, hdr, header)) return Status::Fail(ErrorCode::kUnsupported);

    uint8_t palette[256]{};
    if (hdr.depth <= 8u && !loadPalette(source, hdr, palette)) {
        return Status::Fail(ErrorCode::kIoError);
    }

    const uint16_t copyW = static_cast<uint16_t>(hdr.width < static_cast<uint32_t>(area.w)
                                                     ? hdr.width : area.w);
    const uint16_t copyH = static_cast<uint16_t>(hdr.height < static_cast<uint32_t>(area.h)
                                                     ? hdr.height : area.h);
    if (copyW == 0u || copyH == 0u) return Status::Fail(ErrorCode::kInvalidArgument);
    const int16_t dstX = static_cast<int16_t>(area.x + (area.w - copyW) / 2);
    const int16_t dstY = static_cast<int16_t>(area.y + (area.h - copyH) / 2);

    // Validate the complete source before touching the framebuffer. This keeps
    // a previously loaded raw wallpaper intact when a legacy BMP is truncated.
    if (!processRows(nullptr, source, hdr, area, palette, dstX, dstY, copyW, copyH)) {
        return Status::Fail(ErrorCode::kIoError);
    }
    canvas.fillRect(area, false);
    if (!processRows(&canvas, source, hdr, area, palette, dstX, dstY, copyW, copyH)) {
        return Status::Fail(ErrorCode::kIoError);
    }
    return Status::Ok();
}

}  // namespace gfx
