#include "net/inkapp_http.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace net {
bool inkappHttpOtherTuV4(uint32_t ip);
uint32_t inkappHttpOtherTuLineLimit();
}

static size_t g_allocations = 0;
static bool g_countAllocations = false;

__attribute__((noinline)) void* operator new(size_t n) {
    if (g_countAllocations) ++g_allocations;
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
__attribute__((noinline)) void operator delete(void* p) noexcept { std::free(p); }
__attribute__((noinline)) void operator delete(void* p, size_t) noexcept { std::free(p); }

namespace {

using Code = runtime::inkapp::Code;
using net::InkappHttp;
int failures = 0;
int checks = 0;

void check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

bool isFailure(Code c) { return c != Code::kOk && c != Code::kBusy; }

struct RunResult {
    Code last = Code::kOk;
    Code eofCode = Code::kOk;
    uint16_t status = 0;
    uint32_t size = 0;
    std::string body;
    bool failedMidFeed = false;
    bool completedBeforeEnd = false;
};

std::string asString(const uint8_t* p, size_t n) {
    return std::string(reinterpret_cast<const char*>(p), n);
}

RunResult runChunked(const std::string& wire, uint32_t capacity,
                     const std::vector<size_t>& cuts, bool callEof) {
    std::vector<uint8_t> storage(capacity + 32, 0xA5);
    uint8_t* dst = storage.data() + 16;
    InkappHttp parser(dst, capacity);
    RunResult out{};
    size_t offset = 0;
    Code last = Code::kBusy;
    size_t stepIndex = 0;
    while (offset < wire.size()) {
        size_t step = stepIndex < cuts.size() ? cuts[stepIndex++] : wire.size();
        if (!step) step = 1;
        if (step > wire.size() - offset) step = wire.size() - offset;
        last = parser.feed(reinterpret_cast<const uint8_t*>(wire.data() + offset), step);
        offset += step;
        // A non-blocking empty input never advances or fails a healthy parser.
        if (parser.feed(nullptr, 0) != last && last != Code::kOk) out.failedMidFeed = true;
        if (isFailure(last)) {
            out.failedMidFeed = true;
            break;
        }
        if (last == Code::kOk && offset != wire.size()) out.completedBeforeEnd = true;
    }
    out.last = last;
    out.status = parser.status();
    out.size = parser.size();
    out.body = out.size <= capacity ? asString(dst, out.size) : std::string();
    if (callEof) {
        out.eofCode = parser.eof();
        out.status = parser.status();
        out.size = parser.size();
        out.body = out.size <= capacity ? asString(dst, out.size) : std::string();
    }
    for (size_t i = 0; i < 16; ++i) {
        if (storage[i] != 0xA5 || storage[16 + capacity + i] != 0xA5) {
            out.failedMidFeed = true;
        }
    }
    return out;
}

void expectOkAllSplits(const std::string& wire, const std::string& expectedBody,
                       uint16_t expectedStatus, bool closeDelimited = false) {
    for (size_t cut = 1; cut <= wire.size() + 1; cut = cut < 2 ? 2 : cut * 2) {
        std::vector<size_t> cuts;
        for (size_t left = wire.size(); left > 0; left -= std::min(left, cut)) {
            cuts.push_back(std::min(left, cut));
        }
        RunResult r = runChunked(wire, 4096, cuts, closeDelimited);
        Code expectedLast = closeDelimited ? Code::kBusy : Code::kOk;
        if (closeDelimited) {
            check(r.last == Code::kBusy && r.eofCode == Code::kOk, "close body ok on eof");
        } else {
            check(r.last == Code::kOk, "complete response returns kOk on final feed");
        }
        check(!r.failedMidFeed && !r.completedBeforeEnd, "no premature completion or canary overwrite");
        check(r.status == expectedStatus && r.size == expectedBody.size() && r.body == expectedBody,
              "body and status match expected");
        check(expectedLast == r.last, "expected terminal feed code");
        if (failures) return;
    }
    // Byte-at-a-time with zero-byte feeds interleaved.
    std::vector<uint8_t> dst(4096, 0x5A);
    InkappHttp parser(dst.data(), dst.size());
    for (size_t i = 0; i < wire.size(); ++i) {
        const uint8_t b = static_cast<uint8_t>(wire[i]);
        Code c = parser.feed(&b, 1);
        if (i + 1 < wire.size()) {
            check(c == Code::kBusy, "byte-at-a-time stays busy before final byte");
        } else if (!closeDelimited) {
            check(c == Code::kOk, "byte-at-a-time completes on last byte");
        }
        check(parser.feed(nullptr, 0) == c, "zero-byte feed preserves state");
        if (failures) return;
    }
    if (closeDelimited) check(parser.eof() == Code::kOk, "close byte-at-a-time eof ok");
    check(parser.eof() == Code::kOk, "repeated eof after completion stays ok");
    check(parser.size() == expectedBody.size() && parser.status() == expectedStatus &&
          std::memcmp(dst.data(), expectedBody.data(), expectedBody.size()) == 0,
          "byte-at-a-time result matches");
}

void expectBad(const std::string& wire) {
    for (int mode = 0; mode < 3; ++mode) {
        std::vector<uint8_t> dst(256, 0xA5);
        InkappHttp parser(dst.data(), 256);
        Code c = Code::kBusy;
        if (mode == 0) {
            c = parser.feed(reinterpret_cast<const uint8_t*>(wire.data()), wire.size());
        } else if (mode == 1) {
            for (char ch : wire) {
                const uint8_t b = static_cast<uint8_t>(ch);
                c = parser.feed(&b, 1);
                if (isFailure(c)) break;
            }
        } else {
            for (size_t i = 0; i < wire.size(); i += 7) {
                const size_t n = std::min<size_t>(7, wire.size() - i);
                c = parser.feed(reinterpret_cast<const uint8_t*>(wire.data() + i), n);
                if (isFailure(c)) break;
            }
        }
        if (c == Code::kBusy) c = parser.eof();
        check(isFailure(c), "malformed/truncated response must fail");
        check(parser.size() == 0 && parser.status() == 0, "failure reports zero size and status");
        const Code again = parser.feed(reinterpret_cast<const uint8_t*>("x"), 1);
        check(isFailure(again) && parser.eof() == again && parser.size() == 0,
              "failure is sticky and does not deliver partial data");
        if (failures) return;
    }
}

std::string paddedResponse(size_t totalBytes) {
    const std::string base = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n";
    std::string headers;
    const size_t fixedEnd = 2;  // Final blank-line CRLF.
    while (totalBytes - (base.size() + fixedEnd) - headers.size() > 850) {
        headers += "X-Pad: " + std::string(800, 'x') + "\r\n";
    }
    const size_t used = base.size() + headers.size() + fixedEnd;
    check(totalBytes >= used + 7, "padding builder can fit exact header length");
    const size_t valueLen = totalBytes - used - 7;  // "X-Z: " (5) + CRLF (2).
    return base + headers + "X-Z: " + std::string(valueLen, 'z') + "\r\n\r\n";
}

void testPublicIp() {
    struct Case { uint32_t ip; bool expected; };
    auto ip = [](unsigned a, unsigned b, unsigned c, unsigned d) {
        return (a << 24) | (b << 16) | (c << 8) | d;
    };
    const Case cases[] = {
        {ip(0, 1, 1, 1), false}, {ip(10, 0, 0, 1), false}, {ip(127, 255, 255, 255), false},
        {ip(224, 0, 0, 1), false}, {ip(255, 255, 255, 255), false},
        {ip(100, 63, 255, 255), true}, {ip(100, 64, 0, 0), false}, {ip(100, 127, 255, 255), false},
        {ip(100, 128, 0, 0), true}, {ip(169, 254, 1, 1), false}, {ip(169, 253, 1, 1), true},
        {ip(172, 15, 1, 1), true}, {ip(172, 16, 0, 1), false}, {ip(172, 31, 255, 255), false},
        {ip(172, 32, 0, 1), true}, {ip(192, 168, 0, 1), false},
        {ip(192, 0, 0, 0), false}, {ip(192, 0, 0, 1), false}, {ip(192, 0, 0, 2), false},
        {ip(192, 0, 3, 1), true},
        {ip(192, 0, 2, 1), false}, {ip(192, 88, 99, 1), false}, {ip(192, 88, 98, 1), true},
        {ip(198, 18, 0, 1), false}, {ip(198, 19, 255, 1), false}, {ip(198, 20, 0, 1), true},
        {ip(198, 51, 100, 1), false}, {ip(198, 51, 101, 1), true},
        {ip(203, 0, 113, 1), false}, {ip(203, 0, 114, 1), true},
        {ip(8, 8, 8, 8), true}, {ip(1, 1, 1, 1), true},
    };
    for (const auto& c : cases) {
        check(net::inkappPublicV4(c.ip) == c.expected, "public IPv4 boundary matches sim");
        check(net::inkappHttpOtherTuV4(c.ip) == c.expected, "public IPv4 inline ODR across TUs");
    }
    check(net::inkappHttpOtherTuLineLimit() == net::InkappHttp::kMaxLineBytes, "line limit shared across TUs");
}

void testFramingAndSplits() {
    expectOkAllSplits("HTTP/1.1 200 OK\r\nContent-Length: 13\r\nContent-Encoding: Identity \t\r\nX-Empty:\r\n\r\nhello world!!",
                      "hello world!!", 200);
    std::string binaryCl = "HTTP/1.0 404 Not Found\r\ncontent-length: \t0007 \r\n\r\n";
    binaryCl.append("a\0b\r\nc", 7);
    expectOkAllSplits(binaryCl, std::string("a\0b\r\nc", 7), 404);
    expectOkAllSplits("HTTP/1.1 200 \r\nContent-Length: 0\r\n\r\n", "", 200);
    expectOkAllSplits("HTTP/1.1 201 Created\r\nContent-Length: 5\r\n\r\nabcde", "abcde", 201);
    expectOkAllSplits("HTTP/1.0 503 Down\r\n\r\nclose body\r\nwith\nlines", "close body\r\nwith\nlines", 503, true);
    expectOkAllSplits("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n", "", 200, true);
    expectOkAllSplits("HTTP/1.1 204 No Content\r\nContent-Length: 999\r\n\r\n", "", 204);
    expectOkAllSplits("HTTP/1.1 304 Not Modified\r\nETag: \"v1\"\r\n\r\n", "", 304);
    expectOkAllSplits("HTTP/1.1 100 Continue\r\nX-A: 1\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nxyz",
                      "xyz", 200);
    expectOkAllSplits("HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1/private\r\nContent-Length: 8\r\n\r\nredirect",
                      "redirect", 302);

    const std::string validChunkWire =
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: ChUnKeD\r\n\r\n"
        "4;name=value;other = \"a;\\\"b\\\\c\";bare\r\nWiki\r\n"
        "5\r\npedia\r\n8\r\n in hex!\r\n0\r\nX-Trailer: yes\r\nX-Other: ok\r\n\r\n";
    expectOkAllSplits(validChunkWire, "Wikipedia in hex!", 200);
    expectOkAllSplits("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", "", 200);
    expectOkAllSplits("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2;key=value\r\nhi\r\n2;x=1;y=\"z\"\r\n+!\r\n0;done\r\n\r\n",
                      "hi+!", 200);

    // Interim responses are bounded by the cumulative header budget too.
    std::string manyInterim = "HTTP/1.1 100 Continue\r\n" + std::string("X-A: ") + std::string(2020, 'a') + "\r\n\r\n";
    for (int i = 0; i < 4; ++i) manyInterim += manyInterim.substr(0, manyInterim.find("\r\n\r\n") + 4);
    manyInterim += "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    expectBad(manyInterim);
}

void testErrors() {
    expectBad("");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nabc");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\nEXTRA");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Length: 3\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nContent-Length: 3\r\n\r\nabc");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 3, 3\r\n\r\nabc");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length:\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: +1\r\n\r\na");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 0x1\r\n\r\na");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 1 0\r\n\r\n1234567890");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 42949672960\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 3 \r\n\r\nab");
    expectBad("HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: 1\r\n\r\nx");
    expectBad("HTTP/1.1 200 OK\r\nContent-Encoding: br\r\n\r\nx");
    expectBad("HTTP/1.1 200 OK\r\nContent-Encoding: identity, identity\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nContent-Encoding: identity\r\nContent-Encoding: identity\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\nx");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip, chunked\r\n\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked, chunked\r\n\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n");
    expectBad("HTTP/1.0 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n");

    expectBad("HTTP/1.1 200 OK\r\nContent-Length : 0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nContent-Length: 1\r\n 2\r\n\r\n12");
    expectBad("HTTP/1.1 200 OK\r\nX: a\x00""b\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nX: a\x7f""b\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\nContent-Length: 0\n\n");
    expectBad("HTTP/1.1 200 OK\rX: a\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\n: empty\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nBad@Name: x\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nNoColon\r\n\r\n");
    expectBad("HTTP/2.0 200 OK\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.2 200 OK\r\nContent-Length: 0\r\n\r\n");
    expectBad("http/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 20 OK\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 2000 OK\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 200\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 099 Low\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 600 High\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 200 \x01""Bad\r\nContent-Length: 0\r\n\r\n");
    expectBad("HTTP/1.1 101 Switching Protocols\r\n\r\n");
    expectBad("HTTP/1.1 100 Continue\r\n\r\n");

    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nabc");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nabcdXX\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nabcd\rX0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n+4\r\nabcd\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0x4\r\nabcd\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n 4\r\nabcd\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n100000000\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4;bad=\"unterminated\r\nabcd\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4;\r\nabcd\r\n0\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nContent-Length: 3\r\n\r\nabc");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nTransfer-Encoding: chunked\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nBadTrailer\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\nX-Fold: a\r\n b\r\n\r\n");
    expectBad("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n");
}

uint32_t nextRandom(uint32_t& state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

void testRandomizedChunkSplits() {
    uint32_t rng = 0x51A7C0DEu;
    for (unsigned iteration = 0; iteration < 180; ++iteration) {
        const size_t bodyLen = nextRandom(rng) % 513;
        std::string body(bodyLen, '\0');
        for (char& ch : body) ch = static_cast<char>(nextRandom(rng) & 0xFFu);
        uint16_t status = static_cast<uint16_t>(200 + nextRandom(rng) % 400);
        if (status == 204 || status == 304) status = 200;
        const unsigned mode = iteration % 3;
        std::string wire = "HTTP/1.1 " + std::to_string(status) + " Test Reason\r\n";
        if (mode == 0) {
            wire += "Content-Length: " + std::to_string(bodyLen) + "\r\n\r\n" + body;
        } else if (mode == 1) {
            wire += "Transfer-Encoding: chunked\r\n\r\n";
            size_t pos = 0;
            while (pos < body.size()) {
                const size_t take = std::min<size_t>(1 + nextRandom(rng) % 41, body.size() - pos);
                char hex[16];
                std::snprintf(hex, sizeof(hex), "%zx", take);
                wire += hex;
                if (iteration % 2) wire += ";tag=\"ok\"";
                wire += "\r\n";
                wire.append(body.data() + pos, take);
                wire += "\r\n";
                pos += take;
            }
            wire += "0\r\nX-End: 1\r\n\r\n";
        } else {
            wire += "Connection: close\r\n\r\n" + body;
        }

        std::vector<uint8_t> storage(bodyLen + 40, 0x3C);
        uint8_t* dst = storage.data() + 16;
        InkappHttp parser(dst, bodyLen);
        size_t offset = 0;
        bool unexpected = false;
        while (offset < wire.size()) {
            size_t take = 1 + nextRandom(rng) % 37;
            if (take > wire.size() - offset) take = wire.size() - offset;
            const Code c = parser.feed(reinterpret_cast<const uint8_t*>(wire.data() + offset), take);
            offset += take;
            if (offset < wire.size() && c != Code::kBusy) unexpected = true;
            if (isFailure(c)) unexpected = true;
        }
        const Code finalCode = parser.eof();
        if (unexpected || finalCode != Code::kOk || parser.status() != status || parser.size() != body.size()) {
            std::fprintf(stderr, "random failure it=%u mode=%u bodyLen=%zu offset=%zu/%zu unexpected=%d final=%d st=%u size=%u\n",
                         iteration, mode, bodyLen, offset, wire.size(), unexpected, static_cast<int>(finalCode),
                         parser.status(), parser.size());
        }
        check(!unexpected && finalCode == Code::kOk && parser.status() == status &&
              parser.size() == body.size() &&
              std::memcmp(dst, body.data(), body.size()) == 0,
              "random valid response and random feed slices complete identically");
        for (size_t i = 0; i < 16; ++i) {
            check(storage[i] == 0x3C && storage[16 + bodyLen + i] == 0x3C, "random canary intact");
        }
        if (mode != 2) {
            const size_t cut = wire.size() > 1 ? (nextRandom(rng) % (wire.size() - 1)) : 0;
            InkappHttp truncated(dst, bodyLen);
            Code tc = truncated.feed(reinterpret_cast<const uint8_t*>(wire.data()), cut);
            if (tc == Code::kBusy) tc = truncated.eof();
            check(isFailure(tc) && truncated.size() == 0 && truncated.status() == 0,
                  "random prefix truncation never reports a partial reply");
        }
        if (failures) return;
    }
}

void testLimitsAndNoHeap() {
    const std::string exact = paddedResponse(8192);
    check(exact.size() == 8192, "exact header fixture is 8192 bytes");
    expectOkAllSplits(exact, "", 200);
    expectBad(paddedResponse(8193));

    const std::string lineOk = "HTTP/1.1 200 OK\r\nX-Long: " +
        std::string(net::InkappHttp::kMaxLineBytes - 10, 'a') + "\r\nContent-Length: 0\r\n\r\n";
    expectOkAllSplits(lineOk, "", 200);
    const std::string lineTooLong = "HTTP/1.1 200 OK\r\nX-Long: " +
        std::string(net::InkappHttp::kMaxLineBytes + 1, 'a') + "\r\nContent-Length: 0\r\n\r\n";
    expectBad(lineTooLong);
    const std::string hugeTrailer = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nx\r\n0\r\nX-T: " +
        std::string(8200, 't') + "\r\n\r\n";
    expectBad(hugeTrailer);

    uint8_t exactCloseBuf[5];
    InkappHttp exactClose(exactCloseBuf, sizeof(exactCloseBuf));
    const std::string closeExact = "HTTP/1.0 200 OK\r\n\r\n12345";
    check(exactClose.feed(reinterpret_cast<const uint8_t*>(closeExact.data()), closeExact.size()) == Code::kBusy &&
          exactClose.eof() == Code::kOk && exactClose.size() == 5, "close body may fill capacity exactly");

    // Capacity boundaries and null/zero-capacity behavior.
    uint8_t dst[8];
    InkappHttp fit(dst, sizeof(dst));
    const std::string eight = "HTTP/1.1 200 OK\r\nContent-Length: 8\r\n\r\n12345678";
    check(fit.feed(reinterpret_cast<const uint8_t*>(eight.data()), eight.size()) == Code::kOk &&
          fit.size() == 8, "exact capacity body fits");

    InkappHttp tooBig(dst, 4);
    check(tooBig.feed(reinterpret_cast<const uint8_t*>(eight.data()), eight.size()) == Code::kQuota &&
          tooBig.size() == 0, "Content-Length over capacity is quota without partial delivery");

    InkappHttp closeTooBig(dst, 4);
    const std::string closeWire = "HTTP/1.0 200 OK\r\n\r\n12345";
    check(closeTooBig.feed(reinterpret_cast<const uint8_t*>(closeWire.data()), closeWire.size()) == Code::kQuota &&
          closeTooBig.size() == 0, "close-delimited body over capacity is quota");

    InkappHttp chunkTooBig(dst, 4);
    const std::string chunkWire = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\n12345\r\n0\r\n\r\n";
    check(chunkTooBig.feed(reinterpret_cast<const uint8_t*>(chunkWire.data()), chunkWire.size()) != Code::kOk &&
          chunkTooBig.size() == 0, "chunk larger than capacity fails without delivery");

    InkappHttp zeroCap(nullptr, 0);
    const std::string zero = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
    check(zeroCap.feed(reinterpret_cast<const uint8_t*>(zero.data()), zero.size()) == Code::kOk,
          "null dst is fine for empty response at zero capacity");

    InkappHttp badPtr(nullptr, 4);
    check(badPtr.feed(reinterpret_cast<const uint8_t*>(zero.data()), zero.size()) == Code::kInvalid &&
          badPtr.size() == 0, "null dst with nonzero capacity fails cleanly");

    // Extra bytes in a subsequent feed cannot silently extend a completed response.
    uint8_t buf[32];
    InkappHttp afterDone(buf, sizeof(buf));
    check(afterDone.feed(reinterpret_cast<const uint8_t*>(zero.data()), zero.size()) == Code::kOk, "pre-extra complete");
    check(isFailure(afterDone.feed(reinterpret_cast<const uint8_t*>("z"), 1)) && afterDone.size() == 0,
          "post-completion extra byte rejected");

    static_assert(sizeof(InkappHttp) <= 128, "parser state stays compact for stack placement");
    g_allocations = 0;
    g_countAllocations = true;
    InkappHttp noHeap(buf, sizeof(buf));
    for (size_t i = 0; i < eight.size(); ++i) {
        const uint8_t b = static_cast<uint8_t>(eight[i]);
        noHeap.feed(&b, 1);
    }
    noHeap.eof();
    g_countAllocations = false;
    check(g_allocations == 0, "parser performs zero heap allocations");

    // Calling with nullptr and nonzero count is an error, not a crash.
    InkappHttp badInput(buf, sizeof(buf));
    check(isFailure(badInput.feed(nullptr, 1)), "null input with positive length rejected");
}

}  // namespace

int main() {
    testPublicIp();
    testFramingAndSplits();
    if (!failures) testRandomizedChunkSplits();
    if (!failures) testErrors();
    if (!failures) testLimitsAndNoHeap();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed (%d checks run)\n", failures, checks);
        return 1;
    }
    std::printf("inkapp_http: all %d checks passed\n", checks);
    return 0;
}
