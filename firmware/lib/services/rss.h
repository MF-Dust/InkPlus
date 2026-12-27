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
    uint16_t offsets[kMaxItems + 1];  // Absolute file offsets including URL prefix
    uint8_t count;
    const char* title(uint8_t i) const { return rows[i] + 19; }
    const char* date(uint8_t i) const { return rows[i] + 13; }
    bool open(const vfs::MountTable& fs, const char* path, const char* url);
};

void rssCachePath(uint8_t slot, char (&path)[24]);

// A single, cancellable transaction on internal LittleFS. The caller supplies
// one scratch buffer and reuses its index while the list is hidden.
class RssUpdate {
public:
    enum class Result : uint8_t { kPending, kPublished, kInvalid, kStorage };
    bool begin(vfs::MountTable& fs, const char* url);
    bool append(const uint8_t* bytes, size_t n);
    bool writing() const { return writer_ != nullptr; }
    uint32_t received() const { return received_; }
    bool finish(const char* url, RssIndex& index);
    Result verifyStep(const RssIndex& index, uint8_t slot, char* scratch, size_t cap);
    void cancel();
    ~RssUpdate() { cancel(); }
private:
    vfs::MountTable* fs_ = nullptr;
    core::IStreamWriter* writer_ = nullptr;
    uint32_t received_ = 0;
    uint16_t position_ = 0;
    uint8_t item_ = 0;
};

}  // namespace services
