#pragma once

// Only the LX106 simulator supplies this peripheral. See tools/a7_network.cjs.
#if !defined(INKSLIP_A7_SIM)
#error A7 virtual network requires the simulator build
#endif

#include <ESP8266WiFi.h>
#include <WiFiClient.h>
#include <cstddef>
#include <cstdio>

namespace net::a7 {

struct Channel {
    uint32_t connected;
    uint32_t available;
    uint32_t receive;
    uint32_t peek;
    uint32_t send;  // Read the available write capacity, or send one byte.
    uint32_t close;
};

struct Network {
    uint32_t listen;
    uint32_t pending;
    uint32_t accept;
    uint32_t startTransfer;
    Channel inbound;
    Channel outbound;
    uint32_t freshFlash;
    uint32_t unixTime;
};

static_assert(sizeof(Channel) == 24);
static_assert(offsetof(Network, inbound) == 16);
static_assert(offsetof(Network, outbound) == 40);
static_assert(offsetof(Network, freshFlash) == 64);
static_assert(offsetof(Network, unixTime) == 68);

inline volatile Network& network() {
    return *reinterpret_cast<volatile Network*>(0x6003f000u);
}

class Client final : public WiFiClient {
public:
    explicit Client(volatile Channel* channel = nullptr) : channel_(channel) {}
    Client(const Client&) = default;
    Client& operator=(const Client& other) {
        // ESP8266WebServer releases its accepted connection by assigning an empty client.
        if (channel_ != other.channel_) {
            stop();
            channel_ = other.channel_;
        }
        return *this;
    }

    int connect(const char*, uint16_t port) override {
        if (port != 80) return 0;
        channel_ = &network().outbound;
        channel_->connected = 1;
        return connected();
    }
    uint8_t connected() override { return channel_ && channel_->connected; }
    operator bool() override { return connected(); }
    int available() override { return channel_ ? channel_->available : 0; }
    int peek() override { return available() ? static_cast<int>(channel_->peek) : -1; }
    int read() override { return available() ? static_cast<int>(channel_->receive) : -1; }
    int read(uint8_t* out, size_t size) override {
        const size_t ready = available();
        if (size > ready) size = ready;
        for (size_t i = 0; i < size; ++i) out[i] = channel_->receive;
        return static_cast<int>(size);
    }
    bool hasPeekBufferAPI() const override { return false; }
    int availableForWrite() override { return channel_ ? channel_->send : 0; }
    size_t write(uint8_t byte) override { return write(&byte, 1); }
    size_t write(const uint8_t* data, size_t size) override {
        size_t written = 0;
        uint32_t progressAt = millis();
        while (written < size) {
            const size_t ready = availableForWrite();
            if (ready == 0) {
                if (!connected() || millis() - progressAt >= getTimeout()) break;
                delay(1);
                continue;
            }
            const size_t remaining = size - written;
            const size_t count = ready < remaining ? ready : remaining;
            for (size_t i = 0; i < count; ++i) channel_->send = data[written++];
            progressAt = millis();
        }
        return written;
    }
    void flush() override {}
    void stop() override {
        if (channel_) channel_->close = 1;
        channel_ = nullptr;
    }

private:
    volatile Channel* channel_;
};

class Server {
public:
    using ClientType = Client;
    explicit Server(int) {}
    void begin() { network().listen = 1; }
    void close() { network().listen = 0; }
    Client accept() { return Client(network().accept ? &network().inbound : nullptr); }
    bool hasClient() const { return network().pending != 0; }
    bool hasClientData() const { return hasClient(); }
    bool hasMaxPendingClients() const { return network().pending >= 8; }
};

class Radio {
public:
    void forceSleepWake() {}
    void persistent(bool) {}
    void mode(WiFiMode_t mode) { mode_ = mode; }
    WiFiMode_t getMode() const { return mode_; }
    void begin(const char* ssid, const char*) {
        mode_ = WIFI_STA;
        if (ssid && ssid[0]) {
            std::snprintf(staSsid_, sizeof(staSsid_), "%s", ssid);
        } else {
            staSsid_[0] = '\0';
        }
    }
    void disconnect(bool) {
        mode_ = WIFI_OFF;
        staSsid_[0] = '\0';
    }
    int status() const { return mode_ == WIFI_STA ? WL_CONNECTED : WL_DISCONNECTED; }
    const char* staSsid() const { return staSsid_; }
    bool softAP(const char*, const char*, int, int, int) { return true; }
    IPAddress localIP() const { return IPAddress(127, 0, 0, 1); }
    IPAddress softAPIP() const { return localIP(); }
    int scanNetworks(bool, bool) { return 1; }
    void scanDelete() {}
    String SSID(int) const { return F("InkSlip-Sim"); }
    int RSSI(int) const { return -42; }
    int channel(int) const { return 1; }
    int encryptionType(int) const { return ENC_TYPE_NONE; }

private:
    WiFiMode_t mode_ = WIFI_OFF;
    char staSsid_[33]{};
};

}  // namespace net::a7
