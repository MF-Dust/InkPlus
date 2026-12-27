#include "wifi_history.h"
#include "fhs_paths.h"
#include "record_store.h"
#include "progmem.h"

namespace services {
namespace {

constexpr uint32_t kMagic = 0x57494649u;
constexpr uint16_t kVersion = 1;

void pathFor(uint32_t page, char (&path)[40]) {
    if (!page) std::strcpy(path, vfs::kWifiHistoryStatePath);
    else INKSLIP_SNPRINTF_P(path, sizeof(path), INKSLIP_PSTR("/var/state/wifi%lu.bin"),
                            static_cast<unsigned long>(page));
}

bool pageExists(const vfs::MountTable& fs, uint32_t number) {
    char path[40];
    pathFor(number, path);
    if (fs.exists(path)) return true;
    char* suffix = path + std::strlen(path);
    std::strcpy(suffix, ".old");
    if (fs.exists(path)) return true;
    std::strcpy(suffix, ".bak");
    return fs.exists(path);
}

uint32_t checksum(const WifiPage& page) {
    return core::checksum32(reinterpret_cast<const uint8_t*>(&page), offsetof(WifiPage, checksum));
}

}  // namespace

int WifiPage::find(const char* ssid) const {
    for (uint8_t i = 0; i < count; ++i) {
        if (std::strcmp(entries[i].ssid, ssid) == 0) return i;
    }
    return -1;
}

bool WifiPage::valid() const {
    if (magic != kMagic || version != kVersion || count > kSlots ||
        (legacyActive != 0xff && legacyActive >= count) || checksum != services::checksum(*this)) return false;
    for (uint8_t i = 0; i < count; ++i) {
        const auto& e = entries[i];
        if (e.ssid[sizeof(e.ssid) - 1] || e.pass[sizeof(e.pass) - 1] ||
            !WifiHistory::validSsid(e.ssid) || !WifiHistory::validPass(e.pass)) return false;
        for (uint8_t j = 0; j < i; ++j) {
            if (!std::strcmp(e.ssid, entries[j].ssid)) return false;
        }
    }
    return true;
}

bool WifiHistory::load(vfs::MountTable& fs, uint32_t pageNumber) {
    number = pageNumber;
    more = pageExists(fs, number + 1);
    char path[40];
    pathFor(number, path);
    vfs::VfsRecordStore store(fs, path);
    if (vfs::loadWithBackup(store, reinterpret_cast<uint8_t*>(&page), sizeof(page),
                            [&](size_t got) { return got == sizeof(page) && page.valid(); })) return true;
    page = {};
    page.magic = kMagic;
    page.version = kVersion;
    page.legacyActive = 0xff;
    // A damaged page must never be mistaken for free space.
    return !pageExists(fs, number) && !more;
}

bool WifiHistory::save(vfs::MountTable& fs) {
    char path[40];
    pathFor(number, path);
    vfs::VfsRecordStore store(fs, path);
    page.legacyActive = 0xff;
    page.checksum = checksum(page);
    return store.replace(reinterpret_cast<const uint8_t*>(&page), sizeof(page));
}

bool WifiHistory::locate(vfs::MountTable& fs, const char* ssid) {
    if (!validSsid(ssid)) return false;
    uint32_t available = UINT32_MAX;
    for (uint32_t i = 0; ; ++i) {
        if (!load(fs, i)) return false;
        if (page.find(ssid) >= 0) return true;
        if (available == UINT32_MAX && page.count < WifiPage::kSlots) available = i;
        if (!more) break;
    }
    if (available == UINT32_MAX) available = number + 1;
    return available == number || load(fs, available);
}

bool WifiHistory::remember(vfs::MountTable& fs, const char* ssid, const char* pass,
                           WifiPage* beforeWrite) {
    if (!ssid || !ssid[0]) return load(fs, 0);
    if (!validPass(pass) || !locate(fs, ssid)) return false;
    const int slot = page.find(ssid);
    if (slot >= 0 && (!pass || !std::strcmp(page.entries[slot].pass, pass))) return true;
    if (!pass) pass = "";
    if (beforeWrite) *beforeWrite = page;
    auto& e = page.entries[slot >= 0 ? slot : page.count++];
    e = {};
    std::strcpy(e.ssid, ssid);
    std::strcpy(e.pass, pass);
    return save(fs);
}

bool WifiHistory::erase(vfs::MountTable& fs, uint8_t slot) {
    if (slot >= page.count) return false;
    for (uint8_t i = slot + 1; i < page.count; ++i) page.entries[i - 1] = page.entries[i];
    page.entries[--page.count] = {};
    return save(fs);
}

}  // namespace services
