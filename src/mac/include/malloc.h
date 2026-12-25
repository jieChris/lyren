#pragma once
// macOS stand-in for glibc's <malloc.h>: the allocator tuning calls become a pressure relief hint.
#include <malloc/malloc.h>

#define M_ARENA_MAX (-8)

inline int mallopt(int, int) {
    return 1;
}

inline int malloc_trim(unsigned long) {
    malloc_zone_pressure_relief(nullptr, 0);
    return 1;
}
