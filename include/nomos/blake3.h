#ifndef NOMOS_BLAKE3_H
#define NOMOS_BLAKE3_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Zero-dependency, freestanding-clean C23 BLAKE3-256 cryptographic hash implementation.
 * Compliant with the official BLAKE3 specification test vectors.
 */

#define NOMOS_BLAKE3_OUT_LEN 32U
#define NOMOS_BLAKE3_BLOCK_LEN 64U
#define NOMOS_BLAKE3_CHUNK_LEN 1024U
#define NOMOS_BLAKE3_MAX_DEPTH 54U

typedef struct nomos_blake3_chunk {
    uint32_t cv[8];
    uint64_t chunk_counter;
    uint8_t  buf[NOMOS_BLAKE3_BLOCK_LEN];
    uint8_t  buf_len;
    uint8_t  blocks_compressed;
    uint8_t  flags;
} nomos_blake3_chunk_t;

typedef struct nomos_blake3_hasher {
    uint32_t             key[8];
    nomos_blake3_chunk_t chunk;
    uint8_t              cv_stack_len;
    uint8_t              cv_stack[NOMOS_BLAKE3_MAX_DEPTH * NOMOS_BLAKE3_OUT_LEN];
} nomos_blake3_hasher_t;

void nomos_blake3_init(nomos_blake3_hasher_t* h);
void nomos_blake3_update(nomos_blake3_hasher_t* h, const void* input, size_t input_len);
void nomos_blake3_finalize(const nomos_blake3_hasher_t* h, uint8_t out[NOMOS_BLAKE3_OUT_LEN]);
void nomos_blake3_hash(const void* input, size_t input_len, uint8_t out[NOMOS_BLAKE3_OUT_LEN]);
void nomos_blake3_hex(const uint8_t hash[NOMOS_BLAKE3_OUT_LEN], char hex_out[65]);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_BLAKE3_H */
