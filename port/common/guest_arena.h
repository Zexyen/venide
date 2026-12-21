/*
 * guest_arena.h -- 4 GB-aligned POSIX guest VM arena (from ps3recomp template).
 */
#ifndef VENIDE_GUEST_ARENA_H
#define VENIDE_GUEST_ARENA_H

#if !defined(_WIN32)
#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>

#define GUEST_ARENA_ALIGN 0x100000000ull

static inline uint8_t* guest_arena_map(uint64_t size)
{
    if (size == 0 || size > SIZE_MAX - GUEST_ARENA_ALIGN) return NULL;
    const size_t span = (size_t)(size + GUEST_ARENA_ALIGN);
    uint8_t* raw = (uint8_t*)mmap(NULL, span, PROT_NONE,
                                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED) return NULL;
    uint8_t* base = (uint8_t*)(((uintptr_t)raw + (uintptr_t)(GUEST_ARENA_ALIGN - 1u))
                               & ~(uintptr_t)(GUEST_ARENA_ALIGN - 1u));
    if (base > raw)
        munmap(raw, (size_t)(base - raw));
    if (raw + span > base + size)
        munmap(base + size, (size_t)((raw + span) - (base + size)));
    if (mprotect(base, (size_t)size, PROT_READ | PROT_WRITE) != 0) {
        munmap(base, (size_t)size);
        return NULL;
    }
    return base;
}

static inline void guest_arena_unmap(uint8_t* base, uint64_t size)
{
    if (base) munmap(base, (size_t)size);
}
#endif /* !_WIN32 */

#endif /* VENIDE_GUEST_ARENA_H */
