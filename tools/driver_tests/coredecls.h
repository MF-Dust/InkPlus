#pragma once

inline void (*fakeTimeCallback)(bool);
inline void settimeofday_cb(void (*callback)(bool)) { fakeTimeCallback = callback; }
