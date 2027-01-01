#include <cassert>
#include <cstdio>
#include <map>
#include "net/rss_sync.h"
#include "ESP8266WiFi.h"
#include "WiFiClient.h"
#include "app_runtime.h"
#include "config_generated.h"
#include "work_arena.h"

namespace platform {
unsigned stopNetworkCalls = 0;
void stopNetwork() {
    ++stopNetworkCalls;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}
}  // namespace platform

namespace {
struct Storage final : core::IVfsBackend, core::IStreamWriter {
    std::map<std::string, std::string> files;
    std::string writing;
    bool isMounted() const override { return true; }
    bool isReadOnly() const override { return false; }
    core::VfsStat stat(const char* path) const override {
        auto it = files.find(path);
        if (it == files.end()) return {};
        return {uint32_t(it->second.size()), true, false, false};
    }
    size_t readAt(const char* path, uint32_t offset, uint8_t* dst, size_t n) const override {
        if (files.find(path) == files.end()) return 0;
        const auto& data = files.at(path);
        if (offset >= data.size()) return 0;
        n = std::min(n, data.size() - offset);
        std::memcpy(dst, data.data() + offset, n);
        return n;
    }
    bool writeAll(const char* path, const uint8_t* data, size_t n) override {
        assert(writing.empty());
        files[path].assign(reinterpret_cast<const char*>(data), n);
        return true;
    }
    core::IStreamWriter* openWriteStream(const char* path) override {
        assert(writing.empty());
        writing = path;
        files[writing].clear();
        return this;
    }
    bool write(const uint8_t* data, size_t n) override {
        assert(!writing.empty() && n <= 512);
        files[writing].append(reinterpret_cast<const char*>(data), n);
        return true;
    }
    bool commit() override { writing.clear(); return true; }
    void abort() override { files.erase(writing); writing.clear(); }
    bool mkdir(const char*) override { return false; }
    bool remove(const char* path) override { return files.erase(path); }
    bool rename(const char* from, const char* to) override {
        files[to] = files.at(from);
        return files.erase(from);
    }
    size_t listDir(const char*, core::VfsDirEntry*, size_t) const override { return 0; }
    core::StorageStats storageStats() const override { return {}; }
};
}  // namespace

int main() {
    Storage flash;
    vfs::MountTable fs;
    assert(fs.mount("/", &flash, false));
    runtime::WorkArena arena{};
    runtime::ArenaHandle<runtime::RssWorkspace> handle;
    auto& ws = *arena.acquireRss(handle);
    using Phase = runtime::RssPhase;
    services::Config cfg{};
    std::strcpy(cfg.wifiSsid, "sim");
    std::strcpy(ws.config.relay, "http://relay.invalid/rss");
    ws.feeds[0] = {"Daily", "https://feed.invalid/?a=1&b=2"};
    uint32_t ms = UINT32_MAX - 600;
    auto tick = [&] { return net::tickRssSync(arena, fs, cfg, ms += 10); };
    auto start = [&](const std::string& response) {
        WiFiClient::response = response;
        WiFiClient::request.clear();
        ws.phase = Phase::kRequested;
        assert(tick() && ws.phase == Phase::kConnecting);
        assert(WiFi.ssid == cfg.wifiSsid && WiFi.password == cfg.wifiPassword);
        WiFi.connected = true;
        assert(tick() && ws.phase == Phase::kWaiting);
        assert(tick());
        const std::string target = "GET /rss?k=&u=https:%2F%2Ffeed.invalid%2F%3Fa%3D1%26b%3D2";
        const auto suffix = ws.fetchingBank ? std::string("&id=") + ws.requestedId() : std::string();
        assert(WiFiClient::request.find(target + suffix + " HTTP/1.0\r\n") == 0);
    };
    auto finish = [&](Phase expected) {
        unsigned steps = 0;
        while (tick()) assert(++steps < 1000);
        assert(ws.phase == expected && !WiFi.connected && flash.writing.empty());
        assert(!fs.exists(vfs::kRssTempPath));
    };
    const std::string packet = "A7RSS1 01 060000 " + std::string(62, 'a') + "\n000160 59840 12-25 " +
                               std::string(60, 'b') + "\n" + std::string(59840, 'x');
    const std::string ok = "HTTP/1.0 200 OK\r\nContent-Length: 60000\r\n\r\n";
    start(ok + packet);
    assert(tick() && ws.phase == Phase::kDownloading);
    assert(tick() && ws.update.received() > 0 && ws.update.received() < 60000);
    finish(Phase::kSuccess);
    char path[24];
    services::rssCachePath(0, path);
    const auto saved = flash.files.at(path);
    assert(saved == std::string(ws.feeds[0].url) + '\0' + packet);

    std::strcpy(cfg.wifiSsid, "new-network");
    std::strcpy(cfg.wifiPassword, "test-only");
    for (const auto& bad : {std::string("HTTP/1.0 502 Error\r\n\r\n"), ok + packet.substr(0, 190),
                            ok + packet + "x", "HTTP/1.1 200 OK\r\ncontent-length: 1\r\n\r\n" + packet,
                            "HTTP/1.0 302 200\r\n\r\n" + packet}) {
        start(bad);
        finish(Phase::kFailed);
        assert(flash.files.at(path) == saved);
    }
    ws.phase = Phase::kRequested;
    assert(tick());
    ms += 16000;
    finish(Phase::kFailed);
    WiFiClient::holdOpen = true;
    start("");
    ms += 21000;
    finish(Phase::kFailed);
    WiFiClient::holdOpen = false;
    start("HTTP/1.0 200 OK\r\n\r\n" + packet);
    finish(Phase::kSuccess);
    const std::string list = "A7RSS2 02 000240 " + std::string(62, ' ') + "\n" +
        "article-0001 12-25 " + std::string(60, 'a') + "\narticle-0002 12-26 " + std::string(60, 'b') + "\n";
    const std::string detail = "A7RSS2 01 000166 " + std::string(62, ' ') + "\n" + list.substr(80, 80) + "Hello\n";
    auto response = [](const std::string& data) {
        return "HTTP/1.0 200 OK\r\nContent-Length: " + std::to_string(data.size()) + "\r\n\r\n" + data;
    };
    start(response(list));
    finish(Phase::kSuccess);
    assert(ws.index.open(fs, path, ws.feeds[0].url) && ws.index.onDemand() && ws.index.count == 2);
    const auto titles = flash.files.at(path);
    ws.list.configure({0, 0, 296, 100}, 3);
    ws.list.setSelected(1);
    ws.fetchingBank = 1;
    start(response(detail));
    finish(Phase::kSuccess);
    char articlePath[24];
    services::rssCachePath(0, articlePath, 1);
    assert(ws.article.open(fs, articlePath, ws.feeds[0].url, ws.requestedId(),
                           ws.window.bytes, sizeof(ws.window.bytes)));
    const auto cached = flash.files.at(articlePath);
    assert(cached.substr(ws.article.start, ws.article.end - ws.article.start) == detail.substr(160));
    ws.list.setSelected(2);
    for (const auto& bad : {detail, list, packet}) {
        start(response(bad));
        finish(Phase::kFailed);
        assert(flash.files.at(path) == titles && flash.files.at(articlePath) == cached);
    }
    assert(!ws.article.open(fs, articlePath, ws.feeds[0].url, ws.requestedId(),
                            ws.window.bytes, sizeof(ws.window.bytes)));
    ws.fetchingBank = 0;
    start(ok + packet);
    finish(Phase::kSuccess);
    flash.remove(articlePath);
    start(ok + packet);
    assert(tick() && tick() && !flash.writing.empty());
    arena.release(handle);
    assert(!tick() && !WiFi.connected && flash.writing.empty());
    assert(flash.files.at(path) == saved && flash.files.size() == 1);

    // Run the same boot scheduler and transport combination as loop(), including
    // a failed first feed and an interrupted second download.
    services::RssConfig subscriptions{};
    std::strcpy(subscriptions.relay, "http://relay.invalid/rss");
    std::strcpy(subscriptions.feeds, "One|https://feed.invalid/one|Two|https://feed.invalid/two");
    assert(subscriptions.save(fs));
    runtime::AppRuntime rt;
    rt.init(&fs, core::kCapWifi);
    std::strcpy(rt.config().wifiSsid, "sim");
    rt.start({0, 0, 296, 128}, ms);
    auto bootTick = [&] {
        ms += 10;
        rt.tickBootRssUpdate(ms);
        return net::tickRssSync(rt.arena(), fs, rt.config(), ms);
    };
    const auto connections = WiFi.connections;
    ms += 2000;
    assert(bootTick());
    WiFi.connected = true;
    WiFiClient::response = "HTTP/1.0 502 Error\r\n\r\n";
    assert(bootTick() && bootTick());
    assert(WiFiClient::request.find("feed.invalid%2Fone HTTP/1.0") != std::string::npos);
    assert(!bootTick() && rt.arena().rss()->phase == Phase::kFailed);
    assert(flash.files.at(path) == saved);
    for (bool interrupt : {true, false}) {
        assert(bootTick());
        WiFi.connected = true;
        WiFiClient::response = response(list);
        assert(bootTick() && bootTick() && bootTick());
        assert(WiFiClient::request.find("feed.invalid%2Ftwo HTTP/1.0") != std::string::npos);
        assert(bootTick() && !flash.writing.empty());
        if (interrupt) {
            rt.arena().acquireFiles();
            assert(flash.writing.empty() && !fs.exists(vfs::kRssTempPath));
            assert(!bootTick() && !WiFi.connected && rt.arena().files());
            rt.arena().release();
            ms += 5000;
        }
    }
    for (unsigned i = 0; bootTick(); ++i) assert(i < 20);
    assert(!WiFi.connected && rt.arena().rss()->phase == Phase::kSuccess);
    assert(!bootTick() && !rt.arena().hasOwner());
    ms += 60000;
    assert(!bootTick() && WiFi.connections == connections + 3);
    services::rssCachePath(1, path);
    assert(flash.files.at(path) == std::string("https://feed.invalid/two") + '\0' + list);
    std::puts("PASS RSS transport, deadlines, boot queue, interrupted publication and retry");
}
