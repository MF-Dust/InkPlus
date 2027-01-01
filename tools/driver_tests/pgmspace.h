#pragma once
#include <cstddef>
#include <cstdio>
#include <cstring>

#define PROGMEM
#ifndef PSTR
#define PSTR(x) x
#endif
#define snprintf_P std::snprintf
#define pgm_read_byte(p) (*(p))
#define memcpy_P(dst, src, n) std::memcpy((dst), (src), (n))
#define pgm_read_word(p) (*(p))
#define pgm_read_dword(p) (*(p))
#define pgm_read_ptr(p) (*(p))
#define strcmp_P std::strcmp
#define strncmp_P std::strncmp
#define strstr_P std::strstr
#define strncpy_P std::strncpy
