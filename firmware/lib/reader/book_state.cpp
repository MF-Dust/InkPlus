#include "book_state.h"
#include "record_store.h"
#include "types.h"

#include <cstring>

namespace reader {

namespace {
constexpr size_t kSampleBytes = 256u;

bool sampleBook(const core::IReadStream& stream, const char* path, BookIdentity& result,
                uint8_t* chunk, size_t capacity, EncodingDetection* detection) {
    BookIdentity id{};
    id.fileSize = stream.size();
    id.pathHash = path ? core::fnv1a32(path) : 0u;
    const size_t n = id.fileSize < kSampleBytes ? id.fileSize : kSampleBytes;
    auto checksumWindow = [&](uint32_t offset, uint32_t& hash) {
        hash = 2166136261u;
        for (size_t done = 0; done < n;) {
            const size_t take = n - done < capacity ? n - done : capacity;
            if (!stream.readExact(offset + done, chunk, take)) return false;
            hash = core::checksum32Update(hash, chunk, take);
            done += take;
        }
        return true;
    };
    if (!checksumWindow(0u, id.headHash)) return false;
    // The document overload supplies a full sample; metadata reads are chunked.
    if (detection) *detection = detectTextEncoding(chunk, n);
    id.tailHash = id.headHash;
    if (id.fileSize > n) {
        const uint32_t tail = id.fileSize - static_cast<uint32_t>(n);
        if (!checksumWindow(tail, id.tailHash)) return false;
        if (tail > n) {
            if (!checksumWindow(tail / 2u, id.middleHash)) return false;
        }
    }
    result = id;
    return true;
}

}  // namespace

bool computeBookIdentity(const core::IReadStream& stream, const char* path, BookIdentity& result) {
    uint8_t chunk[64];
    return sampleBook(stream, path, result, chunk, sizeof(chunk), nullptr);
}

bool computeBookIdentity(const core::IReadStream& stream, const char* path, BookIdentity& result,
                         EncodingDetection& detection) {
    uint8_t sample[kSampleBytes];
    return sampleBook(stream, path, result, sample, sizeof(sample), &detection);
}

uint32_t alignOffsetToCharBoundary(const core::IReadStream& stream, TextEncoding encoding,
                                   uint32_t offset, uint8_t bomBytes) {
    const uint32_t total = stream.size();
    const uint32_t minOff = bomBytes <= total ? static_cast<uint32_t>(bomBytes) : total;
    if (offset <= minOff) return minOff;
    if (offset >= total) return total;

    if (isUtf16(encoding)) {
        // Align to 2-byte code-unit boundary relative to BOM.
        uint32_t aligned = minOff + (((offset - minOff) / 2u) * 2u);
        if (aligned + 2u > total) {
            return aligned >= minOff + 2u ? aligned - 2u : minOff;
        }
        uint8_t unitBytes[2]{};
        if (stream.readAt(aligned, unitBytes, 2u) == 2u) {
            const uint16_t unit = (encoding == TextEncoding::kUtf16LE)
                                      ? static_cast<uint16_t>(unitBytes[0] | (unitBytes[1] << 8))
                                      : static_cast<uint16_t>((unitBytes[0] << 8) | unitBytes[1]);
            // Never resume on a trailing low surrogate (U+DC00..U+DFFF); step back to high surrogate.
            if (unit >= 0xDC00u && unit <= 0xDFFFu && aligned >= minOff + 2u) {
                uint8_t prevBytes[2]{};
                if (stream.readAt(aligned - 2u, prevBytes, 2u) == 2u) {
                    const uint16_t prev = (encoding == TextEncoding::kUtf16LE)
                                              ? static_cast<uint16_t>(prevBytes[0] | (prevBytes[1] << 8))
                                              : static_cast<uint16_t>((prevBytes[0] << 8) | prevBytes[1]);
                    if (prev >= 0xD800u && prev <= 0xDBFFu) {
                        aligned -= 2u;
                    }
                }
            }
        }
        return aligned;
    }

    // UTF-8: if offset lands on a continuation byte (10xxxxxx), walk back at most 3 bytes.
    uint32_t cur = offset;
    for (uint8_t back = 0u; back < 3u && cur > minOff; ++back) {
        uint8_t b = 0u;
        if (stream.readAt(cur, &b, 1u) != 1u) break;
        if ((b & 0xC0u) != 0x80u) break;
        --cur;
    }
    return cur;
}

void BookState::alignAllOffsets(const core::IReadStream& stream, TextEncoding encoding, uint8_t bomBytes) {
    if (hasResume_) {
        resume_ = alignOffsetToCharBoundary(stream, encoding, resume_, bomBytes);
    }
    for (uint8_t i = 0; i < count_; ++i) {
        offsets_[i] = alignOffsetToCharBoundary(stream, encoding, offsets_[i], bomBytes);
    }
}

bool BookState::toggleBookmark(uint32_t byteOffset) {
    for (uint8_t i = 0; i < count_; ++i) {
        if (offsets_[i] == byteOffset) {
            for (uint8_t j = i; j + 1u < count_; ++j) {
                offsets_[j] = offsets_[j + 1u];
            }
            --count_;
            return false;  // Removed
        }
    }
    if (count_ >= kMaxBookmarks) return false;
    uint8_t pos = count_;
    while (pos > 0u && offsets_[pos - 1u] > byteOffset) {
        offsets_[pos] = offsets_[pos - 1u];
        --pos;
    }
    offsets_[pos] = byteOffset;
    ++count_;
    return true;  // Added
}

bool BookState::containsBookmark(uint32_t byteOffset) const {
    for (uint8_t i = 0; i < count_; ++i) {
        if (offsets_[i] == byteOffset) return true;
    }
    return false;
}

void BookState::consider(const Record& rec, size_t got, const BookIdentity& id, bool backup) {
    const Header& h = rec.header;
    if (got < sizeof(Header) || std::memcmp(h.magic, "BKST", 4) != 0 ||
        (h.version != 4 && h.version != kFormatVersion) || h.count > kMaxBookmarks ||
        h.preference > static_cast<uint16_t>(EncodingPreference::kUtf16BE) ||
        h.fileSize != id.fileSize || h.headHash != id.headHash ||
        h.tailHash != id.tailHash || h.middleHash != id.middleHash) return;

    const bool legacy = h.version == 4;
    const size_t resume = legacy ? kMaxBookmarks : h.count;
    const size_t checksum = resume + (legacy ? 1u : 2u);
    if (got != sizeof(Header) + (checksum + 1) * sizeof(uint32_t) ||
        rec.words[checksum] != core::checksum32(reinterpret_cast<const uint8_t*>(&rec),
                                                got - sizeof(uint32_t))) return;
    const uint32_t sequence = legacy ? 0u : rec.words[resume + 1];
    if (!legacy && !sequence) return;
    // Primary wins ties, including a pair of v4 records. Compare serials
    // modulo 2^32, never compare offsets (a back turn is also an update).
    if (hasResume_ && (legacy || sequence == sequence_ ||
        (sequence_ && sequence - sequence_ >= 0x80000000u))) return;
    if (rec.words[resume] >= id.fileSize && rec.words[resume] != 0u) return;
    for (uint8_t i = 0; i < h.count; ++i) {
        if (rec.words[i] >= id.fileSize || (i && rec.words[i] < rec.words[i - 1])) return;
    }

    sequence_ = sequence;
    writeBackup_ = !backup;
    preference_ = static_cast<EncodingPreference>(h.preference);
    count_ = h.count;
    std::memcpy(offsets_, rec.words, count_ * sizeof(uint32_t));
    setResume(rec.words[resume]);
}

bool BookState::load(const core::IRecordStore& store, const BookIdentity& identity) {
    clear();
    Record rec{};
    auto* bytes = reinterpret_cast<uint8_t*>(&rec);
    size_t got = 0;
    if (store.readPrimary(bytes, sizeof(rec), got)) consider(rec, got, identity, false);
    if (store.readBackup(bytes, sizeof(rec), got)) consider(rec, got, identity, true);
    return hasResume_;
}

bool BookState::save(vfs::VfsRecordStore& store, const BookIdentity& identity) {
    if ((resume_ && resume_ >= identity.fileSize) ||
        (count_ && offsets_[count_ - 1] >= identity.fileSize) ||
        preference_ > EncodingPreference::kUtf16BE) return false;
    Record rec{};
    std::memcpy(rec.header.magic, "BKST", 4);
    rec.header.version = kFormatVersion;
    rec.header.count = count_;
    rec.header.preference = static_cast<uint16_t>(preference_);
    rec.header.fileSize = identity.fileSize;
    rec.header.headHash = identity.headHash;
    rec.header.tailHash = identity.tailHash;
    rec.header.middleHash = identity.middleHash;
    std::memcpy(rec.words, offsets_, count_ * sizeof(uint32_t));
    rec.words[count_] = resume_;
    const uint32_t next = sequence_ == UINT32_MAX ? 1u : sequence_ + 1u;
    rec.words[count_ + 1] = next;
    const size_t payload = sizeof(Header) + (count_ + 2u) * sizeof(uint32_t);
    const auto* bytes = reinterpret_cast<const uint8_t*>(&rec);
    rec.words[count_ + 2] = core::checksum32(bytes, payload);
    if (!store.writeSlot(writeBackup_, bytes, payload + sizeof(uint32_t))) return false;
    sequence_ = next;
    writeBackup_ = !writeBackup_;
    return true;
}

}  // namespace reader
