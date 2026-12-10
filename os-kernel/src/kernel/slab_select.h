#pragma once
#include <common/defines.h>

#define SLAB_MIN_SHIFT 4
#define SLAB_NCLASS 8

/* Return the smallest power-of-two slab class that can hold size. */
static INLINE int slab_class_of_loop(usize size)
{
    int i = 0;
    while ((1ull << (SLAB_MIN_SHIFT + i)) < size)
        i++;
    return i;
}

/* Equivalent CLZ implementation used to evaluate the constant-time candidate. */
static INLINE int slab_class_of_clz(usize size)
{
    if (size <= (1ull << SLAB_MIN_SHIFT))
        return 0;
    return 64 - __builtin_clzll(size - 1) - SLAB_MIN_SHIFT;
}
