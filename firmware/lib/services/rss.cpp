#include "rss.h"
#include "fhs_paths.h"
#include "record_store.h"
#include "utf8.h"
#include <cstring>

namespace services {
namespace {

bool printable(const char* text, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (static_cast<unsigned char>(text[i]) < 32 || text[i] == 127) return false;
    }
    return gfx::isValidUtf8(text, n);
}

bool http(const char* url, size_t n, bool allowHttps) {
    if (n < 8 || url[0] != 'h' || url[1] != 't' || url[2] != 't' || url[3] != 'p') return false;
    const size_t i = allowHttps && url[4] == 's' ? 5 : 4;
    if (n <= i + 3 || url[i] != ':' || url[i+1] != '/' || url[i+2] != '/' || url[i+3] == '/') return false;
    for (size_t j = i + 3; j < n; ++j) {
        const unsigned char c = url[j];
        if (c <= 32 || c >= 127 || c == '#' || c == '\\' || c == '@' || c == '|' ||
            (!allowHttps && (c == '?' || c == ':'))) return false;
    }
    return true;
}

int digits(const char* p, int width) {
    int value = 0;
    while (width--) {
        if (*p < '0' || *p > '9') return -1;
        value = value * 10 + *p++ - '0';
    }
    return value;
}

}  // namespace

bool RssConfig::valid() const {
    if (relay[sizeof(relay)-1] || key[sizeof(key)-1] || feeds[sizeof(feeds)-1]) return false;
    if (!*feeds) return !*relay && !*key;
    if (!http(relay, std::strlen(relay), false)) return false;
    for (const char* k = key; *k; ++k) {
        if (!gfx::isAsciiWordChar(*k)) return false;
    }
    const char* name = feeds;
    for (uint8_t i = 0; i < kMaxFeeds; ++i) {
        const char* sep = std::strchr(name, '|');
        if (!sep || sep == name || sep - name > 30 || !printable(name, sep - name)) return false;
        const char* url = sep + 1;
        const char* next = std::strchr(url, '|');
        const size_t len = next ? static_cast<size_t>(next - url) : std::strlen(url);
        if (len > kMaxUrl || !http(url, len, true)) return false;
        if (!next) return true;
        name = next + 1;
    }
    return false;
}

bool RssConfig::load(vfs::MountTable& fs) {
    vfs::VfsRecordStore store(fs, vfs::kRssStatePath);
    auto* data = reinterpret_cast<uint8_t*>(this);
    if (vfs::loadWithBackup(store, data, sizeof(*this), [&](size_t n) {
        return n == sizeof(*this) && version == 1 && checksum == core::checksum32(data, offsetof(RssConfig, checksum))
               && valid();
    })) return true;
    std::memset(this, 0, sizeof(*this));
    return false;
}

bool RssConfig::save(vfs::MountTable& fs) {
    if (!valid()) return false;
    version = 1;
    const auto* data = reinterpret_cast<const uint8_t*>(this);
    checksum = core::checksum32(data, offsetof(RssConfig, checksum));
    return vfs::VfsRecordStore(fs, vfs::kRssStatePath).replace(data, sizeof(*this));
}

uint8_t RssConfig::split(RssFeed* out) {
    uint8_t count = 0;
    for (char* name = feeds; *name && count < kMaxFeeds;) {
        char* sep = std::strchr(name, '|');
        if (!sep) break;
        *sep++ = 0;
        out[count++] = {name, sep};
        char* next = std::strchr(sep, '|');
        if (!next) break;
        *next = 0;
        name = next + 1;
    }
    return count;
}

void rssCachePath(uint8_t slot, char (&path)[24], uint8_t bank) {
    if (bank) {
        INKSLIP_SNPRINTF_P(path, sizeof(path), INKSLIP_PSTR("/var/cache/rss%u.%u"), unsigned(slot), unsigned(bank));
        return;
    }
    INKSLIP_SNPRINTF_P(path, sizeof(path), INKSLIP_PSTR("/var/cache/rss%u"), unsigned(slot));
}

namespace {
bool readIndex(const vfs::MountTable& fs, const char* path, const char* url, uint8_t* bytes,
               uint16_t (&offsets)[RssIndex::kMaxItems + 1], uint8_t& count,
               const char* expectedId = nullptr) {
    count = 0;
    const auto st = fs.stat(path);
    const size_t prefix = std::strlen(url) + 1;
    if (!st.exists || st.isDir || prefix > RssConfig::kMaxUrl + 1 || st.size < prefix + 80 ||
        st.size > prefix + RssIndex::kMaxBytes) return false;
    // Reuse the as-yet empty row storage to compare the exact source address.
    if (fs.readAt(path, 0, bytes, prefix) != prefix || std::memcmp(bytes, url, prefix)) return false;
    char h[80];
    if (fs.readAt(path, prefix, reinterpret_cast<uint8_t*>(h), 80) != 80 ||
        h[79] != '\n' || h[6] != ' ' || h[9] != ' ' || h[16] != ' ' || !printable(h, 79)) return false;
    h[6] = 0;
    const bool v2 = !INKSLIP_PGM_STRCMP(h, INKSLIP_PSTR("A7RSS2"));
    if (!v2 && (expectedId || INKSLIP_PGM_STRCMP(h, INKSLIP_PSTR("A7RSS1")))) return false;
    const int n = digits(h + 7, 2);
    const int total = digits(h + 10, 6);
    if (n <= 0 || n > RssIndex::kMaxItems || total != int(st.size - prefix) ||
        fs.readAt(path, prefix + 80, bytes, n * 80) != size_t(n * 80)) return false;
    int off = (n + 1) * 80;
    if (v2 && (expectedId ? (n != 1 || total <= off) : total != off)) return false;
    for (int i = 0; i < n; ++i) {
        char* r = reinterpret_cast<char*>(bytes + i * 80);
        if (r[12] != ' ' || r[18] != ' ' || r[79] != '\n' ||
            !printable(r + 13, 5) || !printable(r + 19, 60)) return false;
        if (v2) {
            for (int j = 0; j < 12; ++j) if (!gfx::isAsciiWordChar(r[j])) return false;
            r[12] = 0;
            for (int j = 0; j < i; ++j) if (!std::memcmp(r, bytes + j * 80, 12)) return false;
            if (expectedId && std::strcmp(expectedId, r)) return false;
            offsets[i] = expectedId ? static_cast<uint16_t>(prefix + off) : 0;
            if (expectedId) off = total;
        } else {
            const int length = digits(r + 7, 5);
            if (r[6] != ' ' || digits(r, 6) != off || length <= 0 || length > total - off) return false;
            offsets[i] = static_cast<uint16_t>(prefix + off);
            off += length;
        }
        r[18] = 0;
        int end = 79;
        while (end > 19 && r[end-1] == ' ') --end;
        if (end == 19) return false;
        r[end] = 0;
    }
    if (off != total) return false;
    offsets[n] = st.size;
    count = n;
    return true;
}
}  // namespace

bool RssIndex::open(const vfs::MountTable& fs, const char* path, const char* url) {
    return readIndex(fs, path, url, reinterpret_cast<uint8_t*>(rows), offsets, count);
}

bool RssArticle::open(const vfs::MountTable& fs, const char* path, const char* url, const char* id,
                      char* scratch, size_t cap) {
    uint16_t offsets[RssIndex::kMaxItems + 1];
    uint8_t count;
    if (!id || !scratch || cap < sizeof(RssIndex::rows) ||
        !readIndex(fs, path, url, reinterpret_cast<uint8_t*>(scratch), offsets, count, id)) return false;
    start = offsets[0];
    end = offsets[1];
    return true;
}

bool RssUpdate::begin(vfs::MountTable& fs, const char* url, const char* id, uint8_t bank) {
    cancel();
    if (id ? (!bank || bank > 2 || std::strlen(id) != 12) : bank != 0) return false;
    bank_ = bank;
    if (id) std::memcpy(id_, id, sizeof(id_));
    fs_ = &fs;
    received_ = position_ = item_ = 0;
    writer_ = fs.openWriteStream(vfs::kRssTempPath);
    if (writer_ && writer_->write(reinterpret_cast<const uint8_t*>(url), std::strlen(url) + 1)) return true;
    cancel();
    return false;
}

bool RssUpdate::append(const uint8_t* bytes, size_t n) {
    if (!writer_ || n > RssIndex::kMaxBytes - received_ || !writer_->write(bytes, n)) {
        cancel();
        return false;
    }
    received_ += n;
    return true;
}

bool RssUpdate::finish(const char* url, char* scratch, size_t cap) {
    if (!writer_ || !scratch || cap < sizeof(RssIndex::rows) || !writer_->commit()) {
        cancel();
        return false;
    }
    writer_ = nullptr;
    if (!readIndex(*fs_, vfs::kRssTempPath, url, reinterpret_cast<uint8_t*>(scratch), offsets_, count_,
                   bank_ ? id_ : nullptr) ||
        offsets_[count_] != received_ + std::strlen(url) + 1) {
        cancel();
        return false;
    }
    position_ = offsets_[0];
    return true;
}

RssUpdate::Result RssUpdate::verifyStep(uint8_t slot, char* scratch, size_t cap) {
    if (!fs_ || writer_ || !scratch || cap < 4 || item_ >= count_) {
        cancel();
        return Result::kInvalid;
    }
    // A directory has no text beyond the already checked rows.
    if (!position_) return publish(slot);
    const size_t left = offsets_[item_ + 1] - position_;
    const size_t n = left < cap ? left : cap;
    if (fs_->readAt(vfs::kRssTempPath, position_, reinterpret_cast<uint8_t*>(scratch), n) != n) {
        cancel();
        return Result::kStorage;
    }
    size_t used = 0;
    while (used < n) {
        auto c = gfx::decodeUtf8(scratch + used, n - used);
        if (c.truncated && left > n) break;  // Re-read the entire scalar next tick.
        if (!c.valid || (c.codepoint < 32 && c.codepoint != '\n' && c.codepoint != '\r' && c.codepoint != '\t')) {
            cancel();
            return Result::kInvalid;
        }
        used += c.bytesConsumed;
    }
    position_ += used;
    if (used != left || ++item_ != count_) return Result::kPending;
    return publish(slot);
}

RssUpdate::Result RssUpdate::publish(uint8_t slot) {
    char path[24];
    rssCachePath(slot, path, bank_);
    if (!fs_->rename(vfs::kRssTempPath, path)) {
        cancel();
        return Result::kStorage;
    }
    fs_ = nullptr;
    return Result::kPublished;
}

void RssUpdate::cancel() {
    if (writer_) writer_->abort();
    writer_ = nullptr;
    if (fs_) fs_->remove(vfs::kRssTempPath);
    fs_ = nullptr;
}

}  // namespace services
