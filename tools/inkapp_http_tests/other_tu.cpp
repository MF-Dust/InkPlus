#include "net/inkapp_http.h"

namespace net {
bool inkappHttpOtherTuV4(uint32_t ip) {
    return inkappPublicV4(ip);
}
uint32_t inkappHttpOtherTuLineLimit() {
    return InkappHttp::kMaxLineBytes;
}
}
