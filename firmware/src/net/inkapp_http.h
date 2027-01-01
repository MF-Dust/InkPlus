#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "inkapp_host_generated.h"
#include "progmem.h"

namespace net {

// Host-order IPv4 check, matching sim_inkapp_get.cpp's publicV4().
inline bool inkappPublicV4(uint32_t ip) {
    const unsigned a = ip >> 24, b = (ip >> 16) & 255, c = (ip >> 8) & 255;
    return a && a != 10 && a != 127 && a < 224 &&
           !(a == 100 && b >= 64 && b <= 127) && !(a == 169 && b == 254) &&
           !(a == 172 && b >= 16 && b <= 31) &&
           !(a == 192 && (b == 168 || (b == 0 && (c == 0 || c == 2)) || (b == 88 && c == 99))) &&
           !(a == 198 && (b == 18 || b == 19 || (b == 51 && c == 100))) &&
           !(a == 203 && b == 0 && c == 113);
}

namespace inkapp_http_detail {

static constexpr char kHttpPrefix[] INKSLIP_PROGMEM = "HTTP/1.";
static constexpr char kContentLength[] INKSLIP_PROGMEM = "content-length";
static constexpr char kTransferEncoding[] INKSLIP_PROGMEM = "transfer-encoding";
static constexpr char kContentEncoding[] INKSLIP_PROGMEM = "content-encoding";
static constexpr char kChunked[] INKSLIP_PROGMEM = "chunked";
static constexpr char kIdentity[] INKSLIP_PROGMEM = "identity";

inline char pgmChar(const char* text, uint32_t index) {
    return static_cast<char>(INKSLIP_PGM_READ_U8(text + index));
}

inline uint8_t lowerAscii(uint8_t c) {
    return c >= 'A' && c <= 'Z' ? static_cast<uint8_t>(c + ('a' - 'A')) : c;
}

inline bool isDigit(uint8_t c) { return c >= '0' && c <= '9'; }

inline bool isTchar(uint8_t c) {
    if (isDigit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return true;
    switch (c) {
        case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
        case '+': case '-': case '.': case '^': case '_': case '`': case '|': case '~':
            return true;
        default:
            return false;
    }
}

}  // namespace inkapp_http_detail

// Incremental single-response parser for GET over HTTP/1.0 and HTTP/1.1.
// Heap-free and header-only so device adapters can place it in their own I/O state.
// kBusy means more bytes (or eof for close-delimited bodies) are needed; kOk means
// the complete response body is in dst and size() bytes are valid. A failure is
// sticky and resets size()/status() so a partial response is never reported.
// Redirect responses are parsed like any other response and returned to the
// caller with their 3xx status; this class never follows Location.
class InkappHttp final {
public:
    using Code = runtime::inkapp::Code;

    static constexpr uint32_t kMaxHeaderBytes = 8192;
    static constexpr uint32_t kMaxLineBytes = 2048;

    InkappHttp(uint8_t* dst, uint32_t capacity)
        : dst_(dst), capacity_(capacity) {
        resetLine();
        phase_ = Phase::kStatusLine;
        trailer_ = false;
    }

    Code feed(const uint8_t* data, size_t n) {
        using namespace inkapp_http_detail;
        if (phase_ == Phase::kFailed) return result_;
        if ((n && !data) || (!dst_ && capacity_)) return fail(Code::kInvalid);
        size_t i = 0;
        while (i < n) {
            if (phase_ == Phase::kDone) return fail(Code::kInvalid);
            const uint8_t b = data[i];

            switch (phase_) {
                case Phase::kStatusLine:
                case Phase::kStatusLf:
                case Phase::kHeaderLf:
                    if (++headerBytes_ > kMaxHeaderBytes) return fail(Code::kQuota);
                    break;
                case Phase::kHeaderName:
                case Phase::kHeaderValue:
                    if (trailer_) {
                        if (++trailerBytes_ > kMaxHeaderBytes) return fail(Code::kQuota);
                    } else if (++headerBytes_ > kMaxHeaderBytes) return fail(Code::kQuota);
                    break;
                default:
                    break;
            }

            switch (phase_) {
                case Phase::kStatusLine: {
                    if (b == '\r') {
                        if (lineBytes_ < 13 || status_ < 100 || status_ > 599) {
                            return fail(Code::kInvalid);
                        }
                        phase_ = Phase::kStatusLf;
                        ++i;
                        break;
                    }
                    if (b == '\n' || ++lineBytes_ > kMaxLineBytes) {
                        return fail(b == '\n' ? Code::kInvalid : Code::kQuota);
                    }
                    const uint32_t pos = lineBytes_ - 1;
                    if (pos < 7) {
                        if (b != static_cast<uint8_t>(pgmChar(kHttpPrefix, pos))) {
                            return fail(Code::kInvalid);
                        }
                    } else if (pos == 7) {
                        if (b != '0' && b != '1') return fail(Code::kInvalid);
                        http11_ = b == '1';
                    } else if (pos == 8 || pos == 12) {
                        if (b != ' ') return fail(Code::kInvalid);
                    } else if (pos >= 9 && pos <= 11) {
                        if (!isDigit(b)) return fail(Code::kInvalid);
                        status_ = static_cast<uint16_t>(status_ * 10 + (b - '0'));
                    } else if (b != '\t' && (b < 32 || b == 127)) {
                        return fail(Code::kInvalid);
                    }
                    ++i;
                    break;
                }

                case Phase::kStatusLf:
                    if (b != '\n') return fail(Code::kInvalid);
                    ++i;
                    resetLine();
                    break;

                case Phase::kHeaderName:
                    if (b == '\r') {
                        if (nameLen_ != 0) return fail(Code::kInvalid);  // Missing colon.
                        lineBlank_ = true;
                        phase_ = Phase::kHeaderLf;
                        ++i;
                        break;
                    }
                    if (++lineBytes_ > kMaxLineBytes) return fail(Code::kQuota);
                    if (b == ':') {
                        if (nameLen_ == 0) return fail(Code::kInvalid);
                        headerKind_ = matchedHeaderKind();
                        if (trailer_) {
                            // Never allow framing or content-coding changes via trailers.
                            if (headerKind_ != kHdrOther) return fail(Code::kInvalid);
                        } else {
                            if (headerKind_ == kHdrContentLength) {
                                if (seenContentLength_) return fail(Code::kInvalid);
                                seenContentLength_ = true;
                            } else if (headerKind_ == kHdrTransferEncoding) {
                                if (seenTransferEncoding_) return fail(Code::kInvalid);
                                seenTransferEncoding_ = true;
                            } else if (headerKind_ == kHdrContentEncoding) {
                                if (seenContentEncoding_) return fail(Code::kInvalid);
                                seenContentEncoding_ = true;
                            }
                        }
                        number_ = 0;
                        valueDigits_ = 0;
                        tokenPos_ = 0;
                        valueTrailingOws_ = false;
                        phase_ = Phase::kHeaderValue;
                        ++i;
                        break;
                    }
                    if (!isTchar(b)) return fail(Code::kInvalid);
                    updateNameMask(b);
                    ++nameLen_;
                    ++i;
                    break;

                case Phase::kHeaderValue: {
                    if (b == '\r') {
                        const Code code = finishHeaderValue();
                        if (code != Code::kOk) return fail(code);
                        phase_ = Phase::kHeaderLf;
                        ++i;
                        break;
                    }
                    if (++lineBytes_ > kMaxLineBytes) return fail(Code::kQuota);
                    if (b != '\t' && (b < 32 || b == 127)) return fail(Code::kInvalid);
                    const bool ows = b == ' ' || b == '\t';
                    if (headerKind_ == kHdrContentLength) {
                        if (isDigit(b)) {
                            if (valueTrailingOws_) return fail(Code::kInvalid);
                            ++valueDigits_;
                            const uint32_t digit = b - '0';
                            if (number_ > (0xFFFFFFFFu - digit) / 10u) {
                                return fail(Code::kQuota);
                            }
                            number_ = number_ * 10u + digit;
                        } else if (ows) {
                            if (valueDigits_) valueTrailingOws_ = true;
                        } else {
                            return fail(Code::kInvalid);
                        }
                    } else if (headerKind_ == kHdrTransferEncoding ||
                               headerKind_ == kHdrContentEncoding) {
                        const bool isTe = headerKind_ == kHdrTransferEncoding;
                        const char* token = isTe ? kChunked : kIdentity;
                        const uint32_t tokenLen = isTe ? sizeof(kChunked) - 1 : sizeof(kIdentity) - 1;
                        if (ows) {
                            if (tokenPos_) valueTrailingOws_ = true;
                        } else {
                            if (valueTrailingOws_ || tokenPos_ >= tokenLen ||
                                lowerAscii(b) != static_cast<uint8_t>(pgmChar(token, tokenPos_))) {
                                return fail(Code::kUnsupported);
                            }
                            ++tokenPos_;
                        }
                    }
                    ++i;
                    break;
                }

                case Phase::kHeaderLf: {
                    if (b != '\n') return fail(Code::kInvalid);
                    ++i;
                    lineBytes_ = 0;
                    if (!lineBlank_) {
                        resetLine();
                        break;
                    }
                    const Code code = finishHeaderSection();
                    if (code != Code::kOk) return fail(code);
                    break;
                }

                case Phase::kBodyContentLength:
                case Phase::kBodyUntilClose: {
                    size_t count = n - i;
                    if (phase_ == Phase::kBodyContentLength) {
                        const uint32_t left = contentLength_ - received_;
                        if (count > left) count = left;
                    } else if (count > capacity_ - received_) {
                        return fail(Code::kQuota);
                    }
                    if (count) std::memcpy(dst_ + received_, data + i, count);
                    received_ += static_cast<uint32_t>(count);
                    i += count;
                    if (phase_ == Phase::kBodyContentLength && received_ == contentLength_) {
                        phase_ = Phase::kDone;
                    }
                    break;
                }

                case Phase::kChunkSize: {
                    if (b == '\r') {
                        if (!validChunkLineEnd()) return fail(Code::kInvalid);
                        phase_ = Phase::kChunkLf;
                        ++i;
                        break;
                    }
                    if (++lineBytes_ > kMaxLineBytes) return fail(Code::kQuota);
                    if (!consumeChunkSizeByte(b)) return fail(Code::kInvalid);
                    ++i;
                    break;
                }

                case Phase::kChunkLf: {
                    if (b != '\n') return fail(Code::kInvalid);
                    ++i;
                    lineBytes_ = 0;
                    if (number_ == 0) {
                        trailer_ = true;
                        resetLine();
                        break;
                    }
                    if (number_ > capacity_ - received_) return fail(Code::kQuota);
                    chunkLeft_ = number_;
                    number_ = 0;
                    chunkDigits_ = false;
                    chunkExtState_ = kCsHex;
                    phase_ = Phase::kChunkData;
                    break;
                }

                case Phase::kChunkData: {
                    size_t count = n - i;
                    if (count > chunkLeft_) count = chunkLeft_;
                    if (static_cast<uint32_t>(count) > capacity_ - received_) {
                        return fail(Code::kQuota);
                    }
                    if (count) std::memcpy(dst_ + received_, data + i, count);
                    received_ += static_cast<uint32_t>(count);
                    chunkLeft_ -= static_cast<uint32_t>(count);
                    i += count;
                    if (chunkLeft_ == 0) phase_ = Phase::kChunkDataCr;
                    break;
                }

                case Phase::kChunkDataCr:
                    if (b != '\r') return fail(Code::kInvalid);
                    phase_ = Phase::kChunkDataLf;
                    ++i;
                    break;

                case Phase::kChunkDataLf:
                    if (b != '\n') return fail(Code::kInvalid);
                    phase_ = Phase::kChunkSize;
                    lineBytes_ = 0;
                    number_ = 0;
                    chunkDigits_ = false;
                    chunkExtState_ = kCsHex;
                    ++i;
                    break;

                case Phase::kDone:
                    return fail(Code::kInvalid);

                case Phase::kFailed:
                    return result_;
            }
        }
        result_ = phase_ == Phase::kDone ? Code::kOk : Code::kBusy;
        return result_;
    }

    Code eof() {
        if (phase_ == Phase::kFailed) return result_;
        if ((!dst_ && capacity_)) return fail(Code::kInvalid);
        if (phase_ == Phase::kDone) return Code::kOk;
        if (phase_ == Phase::kBodyUntilClose) {
            phase_ = Phase::kDone;
            result_ = Code::kOk;
            return result_;
        }
        return fail(Code::kIo);
    }

    uint16_t status() const { return status_; }
    uint32_t size() const { return received_; }

private:
    enum HeaderKind : uint8_t {
        kHdrOther = 0,
        kHdrContentLength = 1,
        kHdrTransferEncoding = 2,
        kHdrContentEncoding = 3,
    };

    // Chunk-size / extension substate, used only while phase_ == kChunkSize.
    enum ChunkExtState : uint8_t {
        kCsHex = 0,
        kCsPostSize,
        kCsExtNameStart,
        kCsExtName,
        kCsAfterExtName,
        kCsExtValStart,
        kCsExtVal,
        kCsExtQuoted,
        kCsExtEnd,
    };

    enum class Phase : uint8_t {
        kStatusLine,
        kStatusLf,
        kHeaderName,
        kHeaderValue,
        kHeaderLf,
        kBodyContentLength,
        kBodyUntilClose,
        kChunkSize,
        kChunkLf,
        kChunkData,
        kChunkDataCr,
        kChunkDataLf,
        kDone,
        kFailed,
    };

    void resetLine() {
        phase_ = Phase::kHeaderName;
        lineBlank_ = false;
        nameMask_ = 0x0E;  // Bits 1..3: Content-Length, Transfer-Encoding, Content-Encoding.
        nameLen_ = 0;
        lineBytes_ = 0;
        headerKind_ = kHdrOther;
        number_ = 0;
        valueDigits_ = 0;
        tokenPos_ = 0;
        valueTrailingOws_ = false;
    }

    void updateNameMask(uint8_t b) {
        using namespace inkapp_http_detail;
        const uint8_t lower = lowerAscii(b);
        uint8_t mask = 0;
        if ((nameMask_ & 2) && nameLen_ < sizeof(kContentLength) - 1 &&
            lower == static_cast<uint8_t>(pgmChar(kContentLength, nameLen_))) mask |= 2;
        if ((nameMask_ & 4) && nameLen_ < sizeof(kTransferEncoding) - 1 &&
            lower == static_cast<uint8_t>(pgmChar(kTransferEncoding, nameLen_))) mask |= 4;
        if ((nameMask_ & 8) && nameLen_ < sizeof(kContentEncoding) - 1 &&
            lower == static_cast<uint8_t>(pgmChar(kContentEncoding, nameLen_))) mask |= 8;
        nameMask_ = mask;
    }

    uint8_t matchedHeaderKind() const {
        using namespace inkapp_http_detail;
        if (nameLen_ == sizeof(kContentLength) - 1 && (nameMask_ & 2)) return kHdrContentLength;
        if (nameLen_ == sizeof(kTransferEncoding) - 1 && (nameMask_ & 4)) return kHdrTransferEncoding;
        if (nameLen_ == sizeof(kContentEncoding) - 1 && (nameMask_ & 8)) return kHdrContentEncoding;
        return kHdrOther;
    }

    Code finishHeaderValue() {
        if (headerKind_ == kHdrContentLength) {
            if (!valueDigits_) return Code::kInvalid;
            contentLength_ = number_;
        } else if (headerKind_ == kHdrTransferEncoding) {
            if (tokenPos_ != sizeof(inkapp_http_detail::kChunked) - 1) return Code::kUnsupported;
        } else if (headerKind_ == kHdrContentEncoding) {
            if (tokenPos_ != sizeof(inkapp_http_detail::kIdentity) - 1) return Code::kUnsupported;
        }
        return Code::kOk;
    }

    Code finishHeaderSection() {
        if (trailer_) {
            phase_ = Phase::kDone;
            return Code::kOk;
        }
        if (status_ >= 100 && status_ < 200) {
            if (status_ == 101) return Code::kUnsupported;  // Protocol switch, not an HTTP body.
            // Interim response: parse one final response, retaining cumulative header budget.
            seenContentLength_ = seenTransferEncoding_ = seenContentEncoding_ = false;
            contentLength_ = 0;
            status_ = 0;
            http11_ = false;
            resetLine();
            phase_ = Phase::kStatusLine;
            return Code::kOk;
        }
        if (seenContentLength_ && seenTransferEncoding_) return Code::kInvalid;
        if (!http11_ && seenTransferEncoding_) return Code::kInvalid;
        if (status_ == 204 || status_ == 304) {
            phase_ = Phase::kDone;
            return Code::kOk;
        }
        if (seenTransferEncoding_) {
            phase_ = Phase::kChunkSize;
            number_ = 0;
            chunkDigits_ = false;
            chunkExtState_ = kCsHex;
            return Code::kOk;
        }
        if (seenContentLength_) {
            if (contentLength_ > capacity_) return Code::kQuota;
            if (!contentLength_) {
                phase_ = Phase::kDone;
            } else {
                phase_ = Phase::kBodyContentLength;
            }
            return Code::kOk;
        }
        phase_ = Phase::kBodyUntilClose;
        return Code::kOk;
    }

    static int hexValue(uint8_t b) {
        if (b >= '0' && b <= '9') return b - '0';
        if (b >= 'a' && b <= 'f') return b - 'a' + 10;
        if (b >= 'A' && b <= 'F') return b - 'A' + 10;
        return -1;
    }

    bool validChunkLineEnd() const {
        switch (chunkExtState_) {
            case kCsHex:
                return chunkDigits_;
            case kCsPostSize:
            case kCsExtName:
            case kCsAfterExtName:
            case kCsExtVal:
            case kCsExtEnd:
                return true;
            default:
                return false;
        }
    }

    bool consumeChunkSizeByte(uint8_t b) {
        const bool ows = b == ' ' || b == '\t';
        const int hex = hexValue(b);
        switch (chunkExtState_) {
            case kCsHex:
                if (hex >= 0) {
                    if (number_ > 0x0FFFFFFFu) return false;  // Exceeds uint32_t.
                    number_ = (number_ << 4) | static_cast<uint32_t>(hex);
                    chunkDigits_ = true;
                    return true;
                }
                if (chunkDigits_ && ows) {
                    chunkExtState_ = kCsPostSize;
                    return true;
                }
                if (chunkDigits_ && b == ';') {
                    chunkExtState_ = kCsExtNameStart;
                    return true;
                }
                return false;

            case kCsPostSize:
                if (ows) return true;
                if (b == ';') {
                    chunkExtState_ = kCsExtNameStart;
                    return true;
                }
                return false;

            case kCsExtNameStart:
                if (ows) return true;  // BWS after ';'.
                if (inkapp_http_detail::isTchar(b)) {
                    chunkExtState_ = kCsExtName;
                    return true;
                }
                return false;

            case kCsExtName:
                if (inkapp_http_detail::isTchar(b)) return true;
                if (ows) {
                    chunkExtState_ = kCsAfterExtName;
                    return true;
                }
                if (b == '=') {
                    chunkExtState_ = kCsExtValStart;
                    return true;
                }
                if (b == ';') {
                    chunkExtState_ = kCsExtNameStart;
                    return true;
                }
                return false;

            case kCsAfterExtName:
                if (ows) return true;
                if (b == '=') {
                    chunkExtState_ = kCsExtValStart;
                    return true;
                }
                if (b == ';') {
                    chunkExtState_ = kCsExtNameStart;
                    return true;
                }
                return false;

            case kCsExtValStart:
                if (ows) return true;  // BWS after '='.
                if (inkapp_http_detail::isTchar(b)) {
                    chunkExtState_ = kCsExtVal;
                    return true;
                }
                if (b == '"') {
                    quotedEscape_ = false;
                    chunkExtState_ = kCsExtQuoted;
                    return true;
                }
                return false;

            case kCsExtVal:
                if (inkapp_http_detail::isTchar(b)) return true;
                if (ows) {
                    chunkExtState_ = kCsExtEnd;
                    return true;
                }
                if (b == ';') {
                    chunkExtState_ = kCsExtNameStart;
                    return true;
                }
                return false;

            case kCsExtQuoted:
                if (quotedEscape_) {
                    if (b != '\t' && (b < 32 || b == 127)) return false;
                    quotedEscape_ = false;
                    return true;
                }
                if (b == '\\') {
                    quotedEscape_ = true;
                    return true;
                }
                if (b == '"') {
                    chunkExtState_ = kCsExtEnd;
                    return true;
                }
                return b == '\t' || (b >= 32 && b != 127);

            case kCsExtEnd:
                if (ows) return true;
                if (b == ';') {
                    chunkExtState_ = kCsExtNameStart;
                    return true;
                }
                return false;
        }
        return false;
    }

    Code fail(Code code) {
        phase_ = Phase::kFailed;
        result_ = code;
        status_ = 0;
        received_ = 0;
        return code;
    }

    uint8_t* dst_ = nullptr;
    uint32_t capacity_ = 0;
    uint32_t received_ = 0;
    uint32_t contentLength_ = 0;
    uint32_t chunkLeft_ = 0;
    uint32_t number_ = 0;
    static_assert(kMaxHeaderBytes < UINT16_MAX); // Allow one extra byte for the quota check.
    uint16_t headerBytes_ = 0;
    uint16_t trailerBytes_ = 0;
    uint16_t lineBytes_ = 0;
    uint16_t nameLen_ = 0;
    uint16_t valueDigits_ = 0;
    uint16_t tokenPos_ = 0;
    uint16_t status_ = 0;
    Code result_ = Code::kBusy;
    Phase phase_ = Phase::kStatusLine;
    uint8_t nameMask_ = 0x0E;
    uint8_t headerKind_ = kHdrOther;
    uint8_t chunkExtState_ = kCsHex;
    bool trailer_ = false;
    bool lineBlank_ = false;
    bool seenContentLength_ = false;
    bool seenTransferEncoding_ = false;
    bool seenContentEncoding_ = false;
    bool http11_ = false;
    bool valueTrailingOws_ = false;
    bool chunkDigits_ = false;
    bool quotedEscape_ = false;
};

}  // namespace net
