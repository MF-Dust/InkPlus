#pragma once

// Minimal host stub so the ESP8266 PROGMEM branch of progmem.h can be tested offline.
#include <cstdint>
#include <cstring>
#include <cstdio>

#define PROGMEM
#define pgm_read_byte(p) (*reinterpret_cast<const uint8_t*>(p))
#define pgm_read_word(p) (*reinterpret_cast<const uint16_t*>(p))
#define pgm_read_dword(p) (*reinterpret_cast<const uint32_t*>(p))
#define pgm_read_ptr(p) (*(p))
#define memcpy_P std::memcpy
#define strncpy_P std::strncpy
#define strcmp_P std::strcmp
#define strstr_P std::strstr
#define snprintf_P std::snprintf
#define PSTR(s) (s)
