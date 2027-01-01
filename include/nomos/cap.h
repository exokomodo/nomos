#ifndef NOMOS_CAP_H
#define NOMOS_CAP_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Unforgeable 64-bit Kernel Capability Descriptors (CSpace Handles).
 *
 * Layout:
 *   bits [63..40] : 24-bit CSpace slot index (0 = invalid)
 *   bits [39..16] : 24-bit slot generation counter (incremented on move/drop)
 *   bits [15.. 0] : 16-bit attenuated rights mask
 */

typedef uint64_t nomos_cap_t;

#define NOMOS_CAP_INVALID ((nomos_cap_t)0ULL)

#define NOMOS_RIGHT_READ (1U << 0)
#define NOMOS_RIGHT_WRITE (1U << 1)
#define NOMOS_RIGHT_MOVE (1U << 2)
#define NOMOS_RIGHT_SEAL (1U << 3)
#define NOMOS_RIGHT_PUBLISH (1U << 4)
#define NOMOS_RIGHT_SEND (1U << 5)
#define NOMOS_RIGHT_RECV (1U << 6)
#define NOMOS_RIGHT_SPAWN (1U << 7)
#define NOMOS_RIGHT_DERIVE (1U << 8)
#define NOMOS_RIGHT_MMIO (1U << 9)

#define NOMOS_RIGHTS_ARENA_OWNER \
    (NOMOS_RIGHT_READ | NOMOS_RIGHT_WRITE | NOMOS_RIGHT_MOVE | NOMOS_RIGHT_SEAL | NOMOS_RIGHT_DERIVE)

#define NOMOS_RIGHTS_ARENA_SEALED (NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE)

inline static nomos_cap_t nomos_cap_make(uint32_t slot, uint32_t gen, uint16_t rights) {
    return (((uint64_t)(slot & 0xFFFFFFU)) << 40U) | (((uint64_t)(gen & 0xFFFFFFU)) << 16U) | (uint64_t)rights;
}

inline static uint32_t nomos_cap_slot(nomos_cap_t cap) { return (uint32_t)((cap >> 40U) & 0xFFFFFFU); }

inline static uint32_t nomos_cap_gen(nomos_cap_t cap) { return (uint32_t)((cap >> 16U) & 0xFFFFFFU); }

inline static uint16_t nomos_cap_rights(nomos_cap_t cap) { return (uint16_t)(cap & 0xFFFFU); }

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_CAP_H */
