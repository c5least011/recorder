#pragma once
#include <windows.h>

namespace rec {
// one monotonic clock for frames, mic and clicks (seconds since the first call)
inline double nowSec() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    static LARGE_INTEGER start = [] { LARGE_INTEGER s; QueryPerformanceCounter(&s); return s; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return double(c.QuadPart - start.QuadPart) / double(freq.QuadPart);
}
}
