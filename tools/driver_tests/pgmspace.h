#pragma once
#include <cstddef>
#include <cstdio>
#include <cstring>

#define PROGMEM
#ifndef PSTR
#define PSTR(x) x
#endif
#define pgm_read_byte(p) (*(p))
#define memcpy_P(dst, src, n) std::memcpy((dst), (src), (n))
#define snprintf_P std::snprintf
