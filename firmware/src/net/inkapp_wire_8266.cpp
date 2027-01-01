#if defined(INKSLIP_INKAPP_DEVICE) && defined(FIRMWARE_TARGET_ESP8266)

#include "net/inkapp_wire.h"
#include "net/inkapp_http.h"
#include "inkapp_host_generated.h"

#include <Arduino.h>
#include <Esp.h>
#include <StackThunk.h>
#include <pgmspace.h>

#include <bearssl/bearssl.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

#include <lwip/dns.h>
#include <lwip/err.h>
#include <lwip/inet.h>
#include <lwip/ip_addr.h>
#include <lwip/pbuf.h>
#include <lwip/tcp.h>

namespace net {
namespace {

using Code = runtime::inkapp::Code;

constexpr uint32_t kDnsTimeoutMs = 10000u;
constexpr uint32_t kTcpConnectTimeoutMs = 15000u;
constexpr uint32_t kTlsHandshakeTimeoutMs = 20000u;
constexpr size_t kMaxDnsNameBytes = 253u;
constexpr size_t kMaxQueuedRxBytes = 32768u;
constexpr size_t kTcpWriteChunk = 2048u;
// Keep this at namespace scope: Xtensa LTO puts a function-local table in DRAM.
const uint16_t kBufferSizes[] PROGMEM = {16709u, 4421u, 2373u, 1349u, 837u};

// Public ISRG Root X1 trust anchor extracted from /etc/ssl/certs/ISRG_Root_X1.pem.
// No private key material is read or stored.
// SHA-256 fingerprint: 96:BC:EC:06:26:49:76:F3:74:60:77:9A:CF:28:C5:A7:CF:E8:A3:C0:AA:E1:1A:8F:FC:EE:05:C0:BD:DF:08:C6
const uint8_t kRootDn[] PROGMEM = {
    0x30, 0x4f, 0x31, 0x0b, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02, 0x55, 0x53, 0x31,
    0x29, 0x30, 0x27, 0x06, 0x03, 0x55, 0x04, 0x0a, 0x13, 0x20, 0x49, 0x6e, 0x74, 0x65, 0x72, 0x6e,
    0x65, 0x74, 0x20, 0x53, 0x65, 0x63, 0x75, 0x72, 0x69, 0x74, 0x79, 0x20, 0x52, 0x65, 0x73, 0x65,
    0x61, 0x72, 0x63, 0x68, 0x20, 0x47, 0x72, 0x6f, 0x75, 0x70, 0x31, 0x15, 0x30, 0x13, 0x06, 0x03,
    0x55, 0x04, 0x03, 0x13, 0x0c, 0x49, 0x53, 0x52, 0x47, 0x20, 0x52, 0x6f, 0x6f, 0x74, 0x20, 0x58,
    0x31,
};
const uint8_t kRootModulus[] PROGMEM = {
    0xad, 0xe8, 0x24, 0x73, 0xf4, 0x14, 0x37, 0xf3, 0x9b, 0x9e, 0x2b, 0x57, 0x28, 0x1c, 0x87, 0xbe,
    0xdc, 0xb7, 0xdf, 0x38, 0x90, 0x8c, 0x6e, 0x3c, 0xe6, 0x57, 0xa0, 0x78, 0xf7, 0x75, 0xc2, 0xa2,
    0xfe, 0xf5, 0x6a, 0x6e, 0xf6, 0x00, 0x4f, 0x28, 0xdb, 0xde, 0x68, 0x86, 0x6c, 0x44, 0x93, 0xb6,
    0xb1, 0x63, 0xfd, 0x14, 0x12, 0x6b, 0xbf, 0x1f, 0xd2, 0xea, 0x31, 0x9b, 0x21, 0x7e, 0xd1, 0x33,
    0x3c, 0xba, 0x48, 0xf5, 0xdd, 0x79, 0xdf, 0xb3, 0xb8, 0xff, 0x12, 0xf1, 0x21, 0x9a, 0x4b, 0xc1,
    0x8a, 0x86, 0x71, 0x69, 0x4a, 0x66, 0x66, 0x6c, 0x8f, 0x7e, 0x3c, 0x70, 0xbf, 0xad, 0x29, 0x22,
    0x06, 0xf3, 0xe4, 0xc0, 0xe6, 0x80, 0xae, 0xe2, 0x4b, 0x8f, 0xb7, 0x99, 0x7e, 0x94, 0x03, 0x9f,
    0xd3, 0x47, 0x97, 0x7c, 0x99, 0x48, 0x23, 0x53, 0xe8, 0x38, 0xae, 0x4f, 0x0a, 0x6f, 0x83, 0x2e,
    0xd1, 0x49, 0x57, 0x8c, 0x80, 0x74, 0xb6, 0xda, 0x2f, 0xd0, 0x38, 0x8d, 0x7b, 0x03, 0x70, 0x21,
    0x1b, 0x75, 0xf2, 0x30, 0x3c, 0xfa, 0x8f, 0xae, 0xdd, 0xda, 0x63, 0xab, 0xeb, 0x16, 0x4f, 0xc2,
    0x8e, 0x11, 0x4b, 0x7e, 0xcf, 0x0b, 0xe8, 0xff, 0xb5, 0x77, 0x2e, 0xf4, 0xb2, 0x7b, 0x4a, 0xe0,
    0x4c, 0x12, 0x25, 0x0c, 0x70, 0x8d, 0x03, 0x29, 0xa0, 0xe1, 0x53, 0x24, 0xec, 0x13, 0xd9, 0xee,
    0x19, 0xbf, 0x10, 0xb3, 0x4a, 0x8c, 0x3f, 0x89, 0xa3, 0x61, 0x51, 0xde, 0xac, 0x87, 0x07, 0x94,
    0xf4, 0x63, 0x71, 0xec, 0x2e, 0xe2, 0x6f, 0x5b, 0x98, 0x81, 0xe1, 0x89, 0x5c, 0x34, 0x79, 0x6c,
    0x76, 0xef, 0x3b, 0x90, 0x62, 0x79, 0xe6, 0xdb, 0xa4, 0x9a, 0x2f, 0x26, 0xc5, 0xd0, 0x10, 0xe1,
    0x0e, 0xde, 0xd9, 0x10, 0x8e, 0x16, 0xfb, 0xb7, 0xf7, 0xa8, 0xf7, 0xc7, 0xe5, 0x02, 0x07, 0x98,
    0x8f, 0x36, 0x08, 0x95, 0xe7, 0xe2, 0x37, 0x96, 0x0d, 0x36, 0x75, 0x9e, 0xfb, 0x0e, 0x72, 0xb1,
    0x1d, 0x9b, 0xbc, 0x03, 0xf9, 0x49, 0x05, 0xd8, 0x81, 0xdd, 0x05, 0xb4, 0x2a, 0xd6, 0x41, 0xe9,
    0xac, 0x01, 0x76, 0x95, 0x0a, 0x0f, 0xd8, 0xdf, 0xd5, 0xbd, 0x12, 0x1f, 0x35, 0x2f, 0x28, 0x17,
    0x6c, 0xd2, 0x98, 0xc1, 0xa8, 0x09, 0x64, 0x77, 0x6e, 0x47, 0x37, 0xba, 0xce, 0xac, 0x59, 0x5e,
    0x68, 0x9d, 0x7f, 0x72, 0xd6, 0x89, 0xc5, 0x06, 0x41, 0x29, 0x3e, 0x59, 0x3e, 0xdd, 0x26, 0xf5,
    0x24, 0xc9, 0x11, 0xa7, 0x5a, 0xa3, 0x4c, 0x40, 0x1f, 0x46, 0xa1, 0x99, 0xb5, 0xa7, 0x3a, 0x51,
    0x6e, 0x86, 0x3b, 0x9e, 0x7d, 0x72, 0xa7, 0x12, 0x05, 0x78, 0x59, 0xed, 0x3e, 0x51, 0x78, 0x15,
    0x0b, 0x03, 0x8f, 0x8d, 0xd0, 0x2f, 0x05, 0xb2, 0x3e, 0x7b, 0x4a, 0x1c, 0x4b, 0x73, 0x05, 0x12,
    0xfc, 0xc6, 0xea, 0xe0, 0x50, 0x13, 0x7c, 0x43, 0x93, 0x74, 0xb3, 0xca, 0x74, 0xe7, 0x8e, 0x1f,
    0x01, 0x08, 0xd0, 0x30, 0xd4, 0x5b, 0x71, 0x36, 0xb4, 0x07, 0xba, 0xc1, 0x30, 0x30, 0x5c, 0x48,
    0xb7, 0x82, 0x3b, 0x98, 0xa6, 0x7d, 0x60, 0x8a, 0xa2, 0xa3, 0x29, 0x82, 0xcc, 0xba, 0xbd, 0x83,
    0x04, 0x1b, 0xa2, 0x83, 0x03, 0x41, 0xa1, 0xd6, 0x05, 0xf1, 0x1b, 0xc2, 0xb6, 0xf0, 0xa8, 0x7c,
    0x86, 0x3b, 0x46, 0xa8, 0x48, 0x2a, 0x88, 0xdc, 0x76, 0x9a, 0x76, 0xbf, 0x1f, 0x6a, 0xa5, 0x3d,
    0x19, 0x8f, 0xeb, 0x38, 0xf3, 0x64, 0xde, 0xc8, 0x2b, 0x0d, 0x0a, 0x28, 0xff, 0xf7, 0xdb, 0xe2,
    0x15, 0x42, 0xd4, 0x22, 0xd0, 0x27, 0x5d, 0xe1, 0x79, 0xfe, 0x18, 0xe7, 0x70, 0x88, 0xad, 0x4e,
    0xe6, 0xd9, 0x8b, 0x3a, 0xc6, 0xdd, 0x27, 0x51, 0x6e, 0xff, 0xbc, 0x64, 0xf5, 0x33, 0x43, 0x4f,
};
const uint8_t kRootExponent[] PROGMEM = {0x01, 0x00, 0x01};

static_assert(sizeof(kRootDn) == 81, "ISRG Root X1 DER DN size");
static_assert(sizeof(kRootModulus) == 512, "ISRG Root X1 RSA-4096 modulus size");
static_assert(sizeof(kRootExponent) == 3, "ISRG Root X1 public exponent size");

// Keep one continuous BearSSL stack. Only the four engine acknowledgements are thunked;
// BearSSL's own engine calls on that stack are ordinary nested calls.
extern "C" __attribute__((noinline, used))
void inkapp8266_ssl_sendrec_ack(br_ssl_engine_context* cc, size_t len) {
    br_ssl_engine_sendrec_ack(cc, len);
}
extern "C" __attribute__((noinline, used))
void inkapp8266_ssl_recvrec_ack(br_ssl_engine_context* cc, size_t len) {
    br_ssl_engine_recvrec_ack(cc, len);
}
extern "C" __attribute__((noinline, used))
void inkapp8266_ssl_sendapp_ack(br_ssl_engine_context* cc, size_t len) {
    br_ssl_engine_sendapp_ack(cc, len);
}
extern "C" __attribute__((noinline, used))
void inkapp8266_ssl_recvapp_ack(br_ssl_engine_context* cc, size_t len) {
    br_ssl_engine_recvapp_ack(cc, len);
}

}  // namespace

make_stack_thunk(inkapp8266_ssl_sendrec_ack)
make_stack_thunk(inkapp8266_ssl_recvrec_ack)
make_stack_thunk(inkapp8266_ssl_sendapp_ack)
make_stack_thunk(inkapp8266_ssl_recvapp_ack)

namespace {

extern "C" {
extern void thunk_inkapp8266_ssl_sendrec_ack(br_ssl_engine_context*, size_t);
extern void thunk_inkapp8266_ssl_recvrec_ack(br_ssl_engine_context*, size_t);
extern void thunk_inkapp8266_ssl_sendapp_ack(br_ssl_engine_context*, size_t);
extern void thunk_inkapp8266_ssl_recvapp_ack(br_ssl_engine_context*, size_t);
}

// Separate DNS ticket lifetime from State. lwIP has no cancel-lookup call, so the
// resolver owns one reference until its callback fires and State owns one reference.
struct DnsTicket {
    uint32_t refs = 2;
    uint32_t addrNet = 0;
    bool done = false;
    bool ok = false;
};

void releaseDnsTicket(DnsTicket* ticket) {
    if (--ticket->refs == 0) std::free(ticket);
}

bool parseIpv4Literal(const char* text, uint32_t& hostOrder) {
    uint32_t parts[4] = {0, 0, 0, 0};
    size_t pos = 0;
    for (unsigned part = 0; part < 4; ++part) {
        const size_t start = pos;
        uint32_t value = 0;
        while (text[pos] >= '0' && text[pos] <= '9') {
            value = value * 10u + static_cast<uint32_t>(text[pos] - '0');
            if (value > 255u || pos - start >= 3u) return false;
            ++pos;
        }
        if (pos == start || (pos - start > 1u && text[start] == '0')) return false;
        parts[part] = value;
        if (part < 3) {
            if (text[pos] != '.') return false;
            ++pos;
        } else if (text[pos] != '\0') {
            return false;
        }
    }
    hostOrder = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
    return true;
}

bool isAlnumAscii(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool validHostname(const char* host) {
    const size_t len = std::strlen(host);
    if (!len || len > kMaxDnsNameBytes) return false;
    size_t labelLen = 0;
    char previous = '.';
    for (size_t i = 0; i < len; ++i) {
        const char c = host[i];
        if (c == '.') {
            if (labelLen == 0 || previous == '-') return false;
            labelLen = 0;
            previous = c;
            continue;
        }
        if (!isAlnumAscii(c) && !(c == '-' && labelLen != 0)) return false;
        ++labelLen;
        previous = c;
    }
    return previous != '-';
}

bool trustedUnixTime(uint64_t unixSeconds) {
    return unixSeconds != 0 && (unixSeconds / 86400ULL + 719528ULL) <= 0xFFFFFFFFULL;
}

}  // namespace

struct InkappWire::State {
    enum class Phase : uint8_t { kDns, kTcp, kTls, kReady };

    const char* host = nullptr;
    uint16_t port = 0;
    bool useTls = false;
    Phase phase = Phase::kDns;
    uint32_t phaseStartMs = 0;

    DnsTicket* dns = nullptr;
    tcp_pcb* pcb = nullptr;
    pbuf* rxHead = nullptr;
    uint16_t rxOffset = 0;
    int8_t ioResult = 0;  // 0 active, otherwise -1 clean EOF, -2 I/O, -3 TLS.
    size_t rxBytes = 0;
    volatile bool tcpEstablished = false;
    volatile bool peerClosed = false;
    volatile bool tcpError = false;
    bool thunkActive = false;

    br_ssl_client_context* client = nullptr;
    br_x509_minimal_context* x509 = nullptr;
    uint8_t* ioBuffer = nullptr;
    br_x509_trust_anchor trustAnchor{};

    ~State() { cleanup(); }

    void cleanup() {
        if (dns) {
            releaseDnsTicket(dns);  // Drop only State's reference.
            dns = nullptr;
        }
        if (pcb) {
            tcp_pcb* closing = pcb;
            pcb = nullptr;
            tcp_arg(closing, nullptr);
            tcp_sent(closing, nullptr);
            tcp_recv(closing, nullptr);
            tcp_err(closing, nullptr);
            tcp_poll(closing, nullptr, 0);
            tcp_abort(closing);
        }
        if (rxHead) {
            pbuf_free(rxHead);
            rxHead = nullptr;
        }
        rxBytes = 0;
        rxOffset = 0;
        if (thunkActive) {
            stack_thunk_del_ref();
            thunkActive = false;
        }
        if (ioBuffer) {
            std::free(ioBuffer);
            ioBuffer = nullptr;
        }
        if (client) br_ssl_engine_set_x509(&client->eng, nullptr);
        delete x509;
        x509 = nullptr;
        delete client;
        client = nullptr;
    }

    static void onDnsFound(const char*, const ip_addr_t* address, void* arg) {
        auto* ticket = static_cast<DnsTicket*>(arg);
        if (!ticket) return;
        const ip4_addr_t* v4 = address ? ip_2_ip4(address) : nullptr;
        const uint32_t addrNet = v4 ? ip4_addr_get_u32(v4) : 0u;
        ticket->addrNet = addrNet;
        ticket->ok = addrNet != 0u;
        ticket->done = true;
        releaseDnsTicket(ticket);  // Drop lwIP's callback reference.
    }

    static err_t onTcpConnected(void* arg, tcp_pcb*, err_t err) {
        auto* self = static_cast<State*>(arg);
        if (!self) return ERR_OK;
        if (err != ERR_OK) {
            // lwIP frees a failed connect PCB before reporting its error.
            self->pcb = nullptr;
            self->tcpError = true;
        } else {
            self->tcpEstablished = true;
        }
        return ERR_OK;
    }

    static err_t onTcpRecv(void* arg, tcp_pcb* tcp, pbuf* packet, err_t err) {
        auto* self = static_cast<State*>(arg);
        if (!self || self->pcb != tcp) {
            if (packet) pbuf_free(packet);
            return ERR_OK;
        }
        if (err != ERR_OK) {
            if (packet) pbuf_free(packet);
            self->tcpError = true;
            return err;
        }
        if (!packet) {
            self->peerClosed = true;
            return ERR_OK;
        }
        const size_t bytes = packet->tot_len;
        if (self->peerClosed || self->rxBytes + bytes > kMaxQueuedRxBytes) {
            self->pcb = nullptr;
            self->tcpError = true;
            tcp_arg(tcp, nullptr);
            tcp_sent(tcp, nullptr);
            tcp_recv(tcp, nullptr);
            tcp_err(tcp, nullptr);
            tcp_poll(tcp, nullptr, 0);
            tcp_abort(tcp);
            pbuf_free(packet);
            return ERR_ABRT;
        }
        if (self->rxHead) pbuf_cat(self->rxHead, packet);
        else self->rxHead = packet;
        self->rxBytes += bytes;
        return ERR_OK;
    }

    static void onTcpError(void* arg, err_t) {
        auto* self = static_cast<State*>(arg);
        if (!self) return;
        // The PCB has already been freed by lwIP.
        self->pcb = nullptr;
        self->tcpError = true;
    }

    size_t consumeTcp(uint8_t* dst, size_t capacity) {
        const size_t wanted = rxBytes < capacity ? rxBytes : capacity;
        size_t copied = 0;
        while (copied < wanted && rxHead) {
            const size_t available = rxHead->len - rxOffset;
            size_t count = wanted - copied;
            if (count > available) count = available;
            std::memcpy(dst + copied,
                        static_cast<const uint8_t*>(rxHead->payload) + rxOffset, count);
            copied += count;
            rxBytes -= count;
            if (rxOffset + count < rxHead->len) {
                rxOffset = static_cast<uint16_t>(rxOffset + count);
            } else {
                pbuf* consumed = rxHead;
                rxHead = consumed->next;
                consumed->next = nullptr;
                rxOffset = 0;
                pbuf_free(consumed);
            }
        }
        if (copied && pcb) tcp_recved(pcb, static_cast<u16_t>(copied));
        return copied;
    }

    Code startTcp(uint32_t addrNet) {
        ip_addr_t remote;
        ip_addr_set_ip4_u32(&remote, addrNet);
        pcb = tcp_new();
        if (!pcb) return Code::kIo;
        tcp_arg(pcb, this);
        tcp_recv(pcb, &State::onTcpRecv);
        tcp_err(pcb, &State::onTcpError);
        tcp_poll(pcb, nullptr, 0);
        tcp_sent(pcb, nullptr);
        phase = Phase::kTcp;
        phaseStartMs = millis();
        if (tcp_connect(pcb, &remote, port, &State::onTcpConnected) != ERR_OK) {
            tcp_abort(pcb);
            pcb = nullptr;
            tcpError = true;
            return Code::kOffline;
        }
        return Code::kBusy;
    }

    void sendRecAck(size_t len) {
        if (thunkActive) thunk_inkapp8266_ssl_sendrec_ack(&client->eng, len);
        else br_ssl_engine_sendrec_ack(&client->eng, len);
    }

    void recvRecAck(size_t len) {
        if (thunkActive) thunk_inkapp8266_ssl_recvrec_ack(&client->eng, len);
        else br_ssl_engine_recvrec_ack(&client->eng, len);
    }

    void sendAppAck(size_t len) {
        if (thunkActive) thunk_inkapp8266_ssl_sendapp_ack(&client->eng, len);
        else br_ssl_engine_sendapp_ack(&client->eng, len);
    }

    void recvAppAck(size_t len) {
        if (thunkActive) thunk_inkapp8266_ssl_recvapp_ack(&client->eng, len);
        else br_ssl_engine_recvapp_ack(&client->eng, len);
    }

    int writeRecord(const uint8_t* data, size_t size) {
        if (!pcb || tcpError || peerClosed) return -1;
        const size_t room = tcp_sndbuf(pcb);
        if (!room) {
            tcp_output(pcb);
            return 0;
        }
        size_t count = size < room ? size : room;
        if (count > kTcpWriteChunk) count = kTcpWriteChunk;
        uint8_t flags = TCP_WRITE_FLAG_COPY;
        if (count < size) flags |= TCP_WRITE_FLAG_MORE;
        const err_t err = tcp_write(pcb, data, static_cast<u16_t>(count), flags);
        if (err == ERR_MEM) {
            tcp_output(pcb);
            return 0;
        }
        if (err != ERR_OK) return -1;
        tcp_output(pcb);
        return static_cast<int>(count);
    }

    // Drive at most a bounded number of engine transitions per foreground call.
    // Positive result: target reached; 0: pending; -2: transport I/O; -3: TLS closed.
    int pumpTls(unsigned target) {
        if (!client) return -2;
        for (unsigned step = 0; step < 12u; ++step) {
            const unsigned state = br_ssl_engine_current_state(&client->eng);
            if (state & BR_SSL_CLOSED) return -3;

            if (state & BR_SSL_SENDREC) {
                size_t len = 0;
                unsigned char* buffer = br_ssl_engine_sendrec_buf(&client->eng, &len);
                if (buffer && len) {
                    const int written = writeRecord(buffer, len);
                    if (written < 0) return -2;
                    if (written > 0) {
                        sendRecAck(static_cast<size_t>(written));
                        continue;
                    }
                    return 0;
                }
            }

            if (state & target) return 1;

            if (state & BR_SSL_RECVREC) {
                size_t capacity = 0;
                unsigned char* buffer = br_ssl_engine_recvrec_buf(&client->eng, &capacity);
                if (buffer && capacity && rxBytes) {
                    const size_t count = consumeTcp(buffer, capacity);
                    if (count) {
                        recvRecAck(count);
                        continue;
                    }
                }
            }

            // Shared input/output buffer: flush buffered plaintext so input can advance.
            if (target != BR_SSL_SENDAPP && (state & BR_SSL_SENDAPP)) {
                br_ssl_engine_flush(&client->eng, 0);
                if (br_ssl_engine_current_state(&client->eng) & BR_SSL_SENDREC) continue;
            }

            if (tcpError) return -2;
            // TCP EOF before a TLS close_notify is a truncated session, not clean EOF.
            if (peerClosed && !rxBytes) return -3;
            return 0;
        }
        if (br_ssl_engine_current_state(&client->eng) & BR_SSL_CLOSED) return -3;
        return 0;
    }

    Code setupTls() {
        // Avoid StackThunk's fatal OOM abort by checking DRAM capacity first.
        if (stack_thunk_get_refcnt() == 0u && ESP.getMaxFreeBlockSize() < 6500u) {
            return Code::kIo;
        }
        stack_thunk_add_ref();
        thunkActive = true;
        stack_thunk_repaint();

        client = new (std::nothrow) br_ssl_client_context();
        x509 = new (std::nothrow) br_x509_minimal_context();
        if (!client || !x509) return Code::kIo;
        br_ssl_client_zero(client);

        uint16_t suites[2] = {
            BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
            BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        };
        br_ssl_engine_set_versions(&client->eng, BR_TLS12, BR_TLS12);
        br_ssl_engine_set_suites(&client->eng, suites, 2);
        br_ssl_engine_add_flags(&client->eng, BR_OPT_NO_RENEGOTIATION);

        br_ssl_engine_set_ec(&client->eng, &br_ec_prime_i15);
        br_ssl_engine_set_rsavrfy(&client->eng, &br_rsa_i15_pkcs1_vrfy);
        br_ssl_engine_set_ecdsa(&client->eng, &br_ecdsa_i15_vrfy_asn1);
        br_ssl_engine_set_hash(&client->eng, br_sha256_ID, &br_sha256_vtable);
        br_ssl_engine_set_hash(&client->eng, br_sha384_ID, &br_sha384_vtable);
        br_ssl_engine_set_prf_sha256(&client->eng, &br_tls12_sha256_prf);

        // Constant-time AES/CTR + GHASH and GCM record layer only.
        br_ssl_engine_set_aes_ctr(&client->eng, &br_aes_ct_ctr_vtable);
        br_ssl_engine_set_ghash(&client->eng, &br_ghash_ctmul32);
        br_ssl_engine_set_gcm(&client->eng, &br_sslrec_in_gcm_vtable,
                              &br_sslrec_out_gcm_vtable);

        // Use full 16 KiB records when contiguous heap allows it. Otherwise a
        // half-duplex 4 KiB buffer advertises RFC 6066 MFLN=4096 automatically.
        size_t ioBufferSize = 0;
        for (const auto& entry : kBufferSizes) {
            const size_t candidate = pgm_read_word(&entry);
            if (candidate + 4096u <= ESP.getMaxFreeBlockSize() &&
                candidate + 8192u <= ESP.getFreeHeap()) {
                ioBuffer = static_cast<uint8_t*>(std::malloc(candidate));
                if (ioBuffer) {
                    ioBufferSize = candidate;
                    break;
                }
            }
        }
        if (!ioBuffer) return Code::kIo;
        br_ssl_engine_set_buffer(&client->eng, ioBuffer, ioBufferSize, 0);
        if (br_ssl_engine_last_error(&client->eng) != BR_ERR_OK) return Code::kIo;

        trustAnchor.dn.data = const_cast<uint8_t*>(kRootDn);
        trustAnchor.dn.len = sizeof(kRootDn);
        trustAnchor.flags = BR_X509_TA_CA;
        trustAnchor.pkey.key_type = BR_KEYTYPE_RSA;
        trustAnchor.pkey.key.rsa.n = const_cast<uint8_t*>(kRootModulus);
        trustAnchor.pkey.key.rsa.nlen = sizeof(kRootModulus);
        trustAnchor.pkey.key.rsa.e = const_cast<uint8_t*>(kRootExponent);
        trustAnchor.pkey.key.rsa.elen = sizeof(kRootExponent);

        br_x509_minimal_init(x509, &br_sha256_vtable, &trustAnchor, 1);
        br_x509_minimal_set_hash(x509, br_sha256_ID, &br_sha256_vtable);
        br_x509_minimal_set_hash(x509, br_sha384_ID, &br_sha384_vtable);
        br_x509_minimal_set_rsa(x509, &br_rsa_i15_pkcs1_vrfy);
        br_x509_minimal_set_ecdsa(x509, &br_ec_prime_i15, &br_ecdsa_i15_vrfy_asn1);
        br_x509_minimal_set_minrsa(x509, 256);  // Reject RSA keys below 2048 bits.

        const uint64_t unixSeconds = trustedSeconds;
        br_x509_minimal_set_time(
            x509, static_cast<uint32_t>(unixSeconds / 86400ULL + 719528ULL),
            static_cast<uint32_t>(unixSeconds % 86400ULL));
        br_ssl_engine_set_x509(&client->eng, &x509->vtable);

        // Copies host into server_name (SNI) and sets the X.509 expected name.
        if (!br_ssl_client_reset(client, host, 0)) return Code::kTls;

        phase = Phase::kTls;
        phaseStartMs = millis();
        return Code::kBusy;
    }

    uint64_t trustedSeconds = 0;

    Code tick() {
        switch (phase) {
            case Phase::kDns: {
                if (dns) {
                    const bool done = dns->done;
                    const uint32_t addrNet = done ? dns->addrNet : 0u;
                    const bool ok = done && dns->ok;
                    if (done) {
                        releaseDnsTicket(dns);
                        dns = nullptr;
                        if (!ok) return Code::kOffline;
                        const uint32_t hostOrder = lwip_ntohl(addrNet);
                        if (!inkappPublicV4(hostOrder)) return Code::kDenied;
                        // Binary address only: tcp_connect never resolves again.
                        return startTcp(addrNet);
                    }
                }
                if (millis() - phaseStartMs >= kDnsTimeoutMs) return Code::kTimeout;
                return Code::kBusy;
            }

            case Phase::kTcp: {
                if (tcpError) return Code::kOffline;
                if (tcpEstablished) {
                    phaseStartMs = millis();
                    if (!useTls) {
                        phase = Phase::kReady;
                        return Code::kOk;
                    }
                    return setupTls();
                }
                if (millis() - phaseStartMs >= kTcpConnectTimeoutMs) return Code::kTimeout;
                return Code::kBusy;
            }

            case Phase::kTls: {
                const int result = pumpTls(BR_SSL_SENDAPP);
                if (result < 0) {
                    if (result == -2) return Code::kIo;
                    return Code::kTls;
                }
                if (result > 0) {
                    // Free the validator, but retain the thunk stack for every engine ack.
                    br_ssl_engine_set_x509(&client->eng, nullptr);
                    delete x509;
                    x509 = nullptr;
                    phase = Phase::kReady;
                    return Code::kOk;
                }
                if (millis() - phaseStartMs >= kTlsHandshakeTimeoutMs) return Code::kTimeout;
                return Code::kBusy;
            }

            case Phase::kReady:
                return Code::kOk;
        }
        return Code::kIo;
    }

    int closedTlsResult(int pumpResult) {
        if (pumpResult == -2) {
            if (!ioResult) ioResult = -2;
            return ioResult;
        }
        if (!ioResult) {
            // BearSSL enters BR_SSL_CLOSED with BR_ERR_OK only after the peer's
            // close_notify has been processed (this SDK build leaves close_received=0).
            if (client && (br_ssl_engine_current_state(&client->eng) & BR_SSL_CLOSED) &&
                br_ssl_engine_last_error(&client->eng) == BR_ERR_OK) {
                ioResult = -1;
            } else {
                ioResult = -3;
            }
        }
        return ioResult;
    }

    int sendPlain(const uint8_t* data, size_t len) {
        if (ioResult) return ioResult;
        if (!pcb || tcpError) return -2;
        if (peerClosed) {
            ioResult = -2;
            return -2;
        }
        const size_t room = tcp_sndbuf(pcb);
        if (!room) {
            tcp_output(pcb);
            return 0;
        }
        size_t count = len < room ? len : room;
        if (count > kTcpWriteChunk) count = kTcpWriteChunk;
        uint8_t flags = TCP_WRITE_FLAG_COPY;
        if (count < len) flags |= TCP_WRITE_FLAG_MORE;
        const err_t err = tcp_write(pcb, data, static_cast<u16_t>(count), flags);
        if (err == ERR_MEM) {
            tcp_output(pcb);
            return 0;
        }
        if (err != ERR_OK) {
            ioResult = -2;
            return -2;
        }
        tcp_output(pcb);
        return static_cast<int>(count);
    }

    int receivePlain(uint8_t* dst, size_t capacity) {
        if (rxBytes) {
            const size_t count = consumeTcp(dst, capacity);
            if (count) return static_cast<int>(count);
        }
        if (ioResult) return ioResult;
        if (tcpError || (!pcb && !peerClosed)) ioResult = -2;
        else if (peerClosed) ioResult = -1;
        return ioResult;
    }

    int sendTls(const uint8_t* data, size_t len) {
        if (ioResult) return ioResult;
        const int pumped = pumpTls(BR_SSL_SENDAPP);
        if (pumped < 0) return closedTlsResult(pumped);
        size_t available = 0;
        unsigned char* buffer = br_ssl_engine_sendapp_buf(&client->eng, &available);
        if (!buffer || !available) {
            if (br_ssl_engine_current_state(&client->eng) & BR_SSL_CLOSED) {
                return closedTlsResult(-3);
            }
            if (tcpError) return closedTlsResult(-2);
            return 0;
        }
        const size_t count = len < available ? len : available;
        std::memcpy(buffer, data, count);
        sendAppAck(count);
        br_ssl_engine_flush(&client->eng, 0);
        const int flushed = pumpTls(BR_SSL_SENDAPP);
        if (br_ssl_engine_last_error(&client->eng) != BR_ERR_OK) return closedTlsResult(-3);
        if (flushed < 0) return closedTlsResult(flushed);
        return static_cast<int>(count);
    }

    int receiveTls(uint8_t* dst, size_t capacity) {
        if (ioResult) return ioResult;
        auto take = [&]() -> int {
            size_t available = 0;
            unsigned char* buffer = br_ssl_engine_recvapp_buf(&client->eng, &available);
            if (!buffer || !available) return 0;
            const size_t count = capacity < available ? capacity : available;
            std::memcpy(dst, buffer, count);
            recvAppAck(count);
            return static_cast<int>(count);
        };

        int count = take();
        if (count > 0) {
            (void)pumpTls(BR_SSL_RECVAPP);
            return count;
        }
        const int pumped = pumpTls(BR_SSL_RECVAPP);
        count = take();
        if (count > 0) return count;
        if (pumped < 0) return closedTlsResult(pumped);
        if (br_ssl_engine_current_state(&client->eng) & BR_SSL_CLOSED) {
            return closedTlsResult(-3);
        }
        if (tcpError && !rxBytes) return closedTlsResult(-2);
        return 0;
    }
};

Code InkappWire::connect(const char* host, uint16_t port, bool tls, uint64_t unixSeconds) {
    if (!host || !host[0] || port == 0 || (tls && !trustedUnixTime(unixSeconds))) {
        stop();
        return Code::kInvalid;
    }
    if (state_ && state_->phase == State::Phase::kReady) {
        // Like the other device wire adapters, connect() after completion starts a new run.
        stop();
    }
    if (!state_) {
        uint32_t literalHostOrder = 0;
        const bool literal = parseIpv4Literal(host, literalHostOrder);
        if (!literal && !validHostname(host)) return Code::kInvalid;

        auto* created = new (std::nothrow) State();
        if (!created) return Code::kIo;
        state_ = created;
        state_->host = host;
        state_->port = port;
        state_->useTls = tls;
        state_->trustedSeconds = unixSeconds;
        state_->phaseStartMs = millis();

        if (literal) {
            if (!inkappPublicV4(literalHostOrder)) {
                stop();
                return Code::kDenied;
            }
            const uint32_t addrNet = lwip_htonl(literalHostOrder);
            const Code code = state_->startTcp(addrNet);
            if (code != Code::kBusy && code != Code::kOk) stop();
            return code;
        }

        auto* ticket = static_cast<DnsTicket*>(std::malloc(sizeof(DnsTicket)));
        if (!ticket) {
            stop();
            return Code::kIo;
        }
        new (ticket) DnsTicket();
        ip_addr_t immediate;
        const err_t err = dns_gethostbyname_addrtype(
            host, &immediate, &State::onDnsFound, ticket, LWIP_DNS_ADDRTYPE_IPV4);
        if (err != ERR_INPROGRESS && err != ERR_OK) {
            // Synchronous error: lwIP will not invoke the callback.
            releaseDnsTicket(ticket);  // Drop the non-running callback's reference.
            releaseDnsTicket(ticket);  // Drop State's reference.
            stop();
            return err == ERR_MEM ? Code::kIo : Code::kOffline;
        }
        if (err == ERR_OK) {
            // Immediate answer: lwIP returns the address and skips the callback.
            const ip4_addr_t* v4 = ip_2_ip4(&immediate);
            const uint32_t addrNet = v4 ? ip4_addr_get_u32(v4) : 0u;
            releaseDnsTicket(ticket);
            releaseDnsTicket(ticket);
            if (!addrNet) {
                stop();
                return Code::kOffline;
            }
            if (!inkappPublicV4(lwip_ntohl(addrNet))) {
                stop();
                return Code::kDenied;
            }
            return state_->startTcp(addrNet);
        }

        // ERR_INPROGRESS: State and lwIP's future callback each own one reference.
        state_->dns = ticket;
        state_->phase = State::Phase::kDns;
        state_->phaseStartMs = millis();
        return Code::kBusy;
    }

    const Code code = state_->tick();
    if (code != Code::kBusy && code != Code::kOk) stop();
    return code;
}

int InkappWire::send(const uint8_t* data, size_t n) {
    if (!data) return -2;
    if (!n) return 0;
    if (!state_ || state_->phase != State::Phase::kReady) return -2;
    return state_->useTls ? state_->sendTls(data, n) : state_->sendPlain(data, n);
}

int InkappWire::receive(uint8_t* data, size_t capacity) {
    if (!data) return -2;
    if (!capacity) return 0;
    if (!state_ || state_->phase != State::Phase::kReady) return -2;
    return state_->useTls ? state_->receiveTls(data, capacity)
                          : state_->receivePlain(data, capacity);
}

void InkappWire::stop() {
    if (state_) {
        State* closing = state_;
        state_ = nullptr;
        delete closing;
    }
}

}  // namespace net

#endif  // defined(INKSLIP_INKAPP_DEVICE) && defined(FIRMWARE_TARGET_ESP8266)
