#pragma once

#include "mount_table.h"
#include "types.h"

namespace services {

struct RssFeed {
    const char* name;
    const char* url;
};

// Stored as one checksummed record. Wire fields are defined in schema/api.json.
struct RssConfig {
    static constexpr uint8_t kMaxFeeds = 8;
    static constexpr size_t kMaxUrl = 192;
    uint32_t version;
    char relay[128];
    char key[65];
    char feeds[1799];  // name|URL pairs, separated by '|'
    uint32_t checksum;

    bool load(vfs::MountTable& fs);
    bool save(vfs::MountTable& fs);
    bool valid() const;
    // Destructively split only the screen's disposable copy after validation.
    uint8_t split(RssFeed* out);
};
static_assert(sizeof(RssConfig) == 2000);

struct RssIndex {
    static constexpr uint8_t kMaxItems = 20;
    static constexpr uint32_t kMaxBytes = 60000;
    char rows[kMaxItems][80];
    uint16_t offsets[kMaxItems + 1];  // Absolute offsets with URL prefix, zero for directory-only rows
    uint8_t count;
    bool onDemand() const { return count && !offsets[0]; }
    const char* id(uint8_t i) const { return rows[i]; }  // A7RSS2 only.
    const char* title(uint8_t i) const { return rows[i] + 19; }
    const char* date(uint8_t i) const { return rows[i] + 13; }
    bool open(const vfs::MountTable& fs, const char* path, const char* url);
};

// Bank zero holds the directory or a legacy packet. Banks 1 and 2 hold single articles.
void rssCachePath(uint8_t slot, char (&path)[24], uint8_t bank = 0);
struct RssArticle {
    uint16_t start;
    uint16_t end;
    bool open(const vfs::MountTable& fs, const char* path, const char* url, const char* id,
              char* scratch, size_t cap);
};

// A single, cancellable transaction on internal LittleFS. Only the candidate
// offsets survive finish(), so the published article list stays readable.
class RssUpdate {
public:
    enum class Result : uint8_t { kPending, kPublished, kInvalid, kStorage };
    bool begin(vfs::MountTable& fs, const char* url, const char* id = nullptr, uint8_t bank = 0);
    bool append(const uint8_t* bytes, size_t n);
    bool writing() const { return writer_ != nullptr; }
    uint32_t received() const { return received_; }
    bool finish(const char* url, char* scratch, size_t cap);
    Result verifyStep(uint8_t slot, char* scratch, size_t cap);
    void cancel();
    ~RssUpdate() { cancel(); }
private:
    Result publish(uint8_t slot);
    vfs::MountTable* fs_ = nullptr;
    core::IStreamWriter* writer_ = nullptr;
    uint32_t received_ = 0;
    uint16_t offsets_[RssIndex::kMaxItems + 1];
    uint16_t position_ = 0;
    char id_[13]{};
    uint8_t bank_ = 0;
    uint8_t count_ = 0;
    uint8_t item_ = 0;
};

}  // namespace services
