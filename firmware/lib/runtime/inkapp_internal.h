#pragma once

#include "inkapp_program.h"
#include <cstring>

namespace runtime::inkapp {

// NUL-separated Flash dictionaries generated alongside the host types.
inline const char* afterWord(const char* word) {
    while (INKSLIP_PGM_READ_U8(word)) ++word;
    return word + 1;
}

// Require a contiguous array. ESP8266 PSTR returns a pointer to mergeable
// strings: the linker can split a dictionary at each embedded NUL.
template <size_t N>
inline int lookup(const char (&words)[N], const char* key) {
    const char* names = words;
    for (int n = 0; INKSLIP_PGM_READ_U8(names); ++n, names = afterWord(names)) {
        if (!INKSLIP_PGM_STRCMP(key, names)) return n;
    }
    return -1;
}

inline bool identifier(const char* s) {
    if (!*s || (*s >= '0' && *s <= '9')) return false;
    for (; *s; ++s) {
        if ((*s < 'a' || *s > 'z') && (*s < 'A' || *s > 'Z') &&
            (*s < '0' || *s > '9') && *s != '_') return false;
    }
    return true;
}

inline bool plain(const char* s) {
    for (; *s; ++s) if (static_cast<uint8_t>(*s) < 32 || *s == 127) return false;
    return true;
}

}  // namespace runtime::inkapp
