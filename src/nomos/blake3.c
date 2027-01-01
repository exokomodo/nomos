#include <nomos/blake3.h>

#define B3_CHUNK_START (1U << 0)
#define B3_CHUNK_END (1U << 1)
#define B3_PARENT (1U << 2)
#define B3_ROOT (1U << 3)

static const uint32_t B3_IV[8] = {
    0x6A09E667U,
    0xBB67AE85U,
    0x3C6EF372U,
    0xA54FF53AU,
    0x510E527FU,
    0x9B05688CU,
    0x1F83D9ABU,
    0x5BE0CD19U,
};

static const uint8_t B3_MSG_PERM[16] = {2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};

inline static uint32_t rotr32(uint32_t w, uint32_t c) { return (w >> c) | (w << (32U - c)); }

inline static uint32_t load_le32(const uint8_t* p) {
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8U) | ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

inline static void store_le32(uint8_t* p, uint32_t w) {
    p[0] = (uint8_t)(w & 0xFFU);
    p[1] = (uint8_t)((w >> 8U) & 0xFFU);
    p[2] = (uint8_t)((w >> 16U) & 0xFFU);
    p[3] = (uint8_t)((w >> 24U) & 0xFFU);
}

static void b3_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

static void b3_zero(void* dst, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = 0U;
    }
}

inline static void b3_g(uint32_t* state, size_t a, size_t b, size_t c, size_t d, uint32_t mx, uint32_t my) {
    state[a] = state[a] + state[b] + mx;
    state[d] = rotr32(state[d] ^ state[a], 16U);
    state[c] = state[c] + state[d];
    state[b] = rotr32(state[b] ^ state[c], 12U);
    state[a] = state[a] + state[b] + my;
    state[d] = rotr32(state[d] ^ state[a], 8U);
    state[c] = state[c] + state[d];
    state[b] = rotr32(state[b] ^ state[c], 7U);
}

static void b3_round(uint32_t state[16], const uint32_t msg[16]) {
    b3_g(state, 0, 4, 8, 12, msg[0], msg[1]);
    b3_g(state, 1, 5, 9, 13, msg[2], msg[3]);
    b3_g(state, 2, 6, 10, 14, msg[4], msg[5]);
    b3_g(state, 3, 7, 11, 15, msg[6], msg[7]);
    b3_g(state, 0, 5, 10, 15, msg[8], msg[9]);
    b3_g(state, 1, 6, 11, 12, msg[10], msg[11]);
    b3_g(state, 2, 7, 8, 13, msg[12], msg[13]);
    b3_g(state, 3, 4, 9, 14, msg[14], msg[15]);
}

static void b3_compress(const uint32_t cv[8],
                        const uint8_t  block[NOMOS_BLAKE3_BLOCK_LEN],
                        uint8_t        block_len,
                        uint64_t       counter,
                        uint8_t        flags,
                        uint32_t       out16[16]) {
    uint32_t msg[16];
    for (size_t i = 0U; i < 16U; ++i) {
        msg[i] = load_le32(block + i * 4U);
    }

    uint32_t state[16] = {
        cv[0],
        cv[1],
        cv[2],
        cv[3],
        cv[4],
        cv[5],
        cv[6],
        cv[7],
        B3_IV[0],
        B3_IV[1],
        B3_IV[2],
        B3_IV[3],
        (uint32_t)(counter & 0xFFFFFFFFULL),
        (uint32_t)(counter >> 32U),
        (uint32_t)block_len,
        (uint32_t)flags,
    };

    for (size_t r = 0U; r < 7U; ++r) {
        b3_round(state, msg);
        if (r < 6U) {
            uint32_t next_msg[16];
            for (size_t i = 0U; i < 16U; ++i) {
                next_msg[i] = msg[B3_MSG_PERM[i]];
            }
            b3_copy(msg, next_msg, sizeof(msg));
        }
    }

    for (size_t i = 0U; i < 8U; ++i) {
        out16[i]      = state[i] ^ state[i + 8U];
        out16[i + 8U] = state[i + 8U] ^ cv[i];
    }
}

static void b3_compress_in_place(
    uint32_t cv[8], const uint8_t block[NOMOS_BLAKE3_BLOCK_LEN], uint8_t block_len, uint64_t counter, uint8_t flags) {
    uint32_t out16[16];
    b3_compress(cv, block, block_len, counter, flags, out16);
    b3_copy(cv, out16, 8U * sizeof(uint32_t));
}

static void cv_words_to_bytes(const uint32_t cv[8], uint8_t out[32]) {
    for (size_t i = 0U; i < 8U; ++i) {
        store_le32(out + i * 4U, cv[i]);
    }
}

static void chunk_init(nomos_blake3_chunk_t* c, const uint32_t key[8], uint64_t chunk_counter) {
    b3_zero(c, sizeof(*c));
    b3_copy(c->cv, key, 8U * sizeof(uint32_t));
    c->chunk_counter = chunk_counter;
}

static size_t chunk_len(const nomos_blake3_chunk_t* c) {
    return (size_t)NOMOS_BLAKE3_BLOCK_LEN * (size_t)c->blocks_compressed + (size_t)c->buf_len;
}

static uint8_t chunk_start_flag(const nomos_blake3_chunk_t* c) {
    return c->blocks_compressed == 0U ? B3_CHUNK_START : 0U;
}

static void chunk_update(nomos_blake3_chunk_t* c, const uint8_t* input, size_t input_len) {
    while (input_len > 0U) {
        if (c->buf_len == NOMOS_BLAKE3_BLOCK_LEN) {
            b3_compress_in_place(
                c->cv, c->buf, NOMOS_BLAKE3_BLOCK_LEN, c->chunk_counter, c->flags | chunk_start_flag(c));
            c->blocks_compressed++;
            b3_zero(c->buf, NOMOS_BLAKE3_BLOCK_LEN);
            c->buf_len = 0U;
        }
        size_t want = (size_t)NOMOS_BLAKE3_BLOCK_LEN - (size_t)c->buf_len;
        size_t take = input_len < want ? input_len : want;
        b3_copy(c->buf + c->buf_len, input, take);
        c->buf_len = (uint8_t)(c->buf_len + take);
        input += take;
        input_len -= take;
    }
}

typedef struct b3_output {
    uint32_t input_cv[8];
    uint8_t  block[NOMOS_BLAKE3_BLOCK_LEN];
    uint8_t  block_len;
    uint64_t counter;
    uint8_t  flags;
} b3_output_t;

static b3_output_t chunk_output(const nomos_blake3_chunk_t* c) {
    b3_output_t o;
    b3_zero(&o, sizeof(o));
    b3_copy(o.input_cv, c->cv, sizeof(o.input_cv));
    b3_copy(o.block, c->buf, c->buf_len);
    o.block_len = c->buf_len;
    o.counter   = c->chunk_counter;
    o.flags     = (uint8_t)(c->flags | chunk_start_flag(c) | B3_CHUNK_END);
    return o;
}

static b3_output_t parent_output(const uint8_t block[NOMOS_BLAKE3_BLOCK_LEN], const uint32_t key[8], uint8_t flags) {
    b3_output_t o;
    b3_zero(&o, sizeof(o));
    b3_copy(o.input_cv, key, sizeof(o.input_cv));
    b3_copy(o.block, block, NOMOS_BLAKE3_BLOCK_LEN);
    o.block_len = NOMOS_BLAKE3_BLOCK_LEN;
    o.counter   = 0ULL;
    o.flags     = (uint8_t)(flags | B3_PARENT);
    return o;
}

static void output_chaining_value(const b3_output_t* o, uint8_t cv_bytes[32]) {
    uint32_t cv_words[8];
    b3_copy(cv_words, o->input_cv, sizeof(cv_words));
    b3_compress_in_place(cv_words, o->block, o->block_len, o->counter, o->flags);
    cv_words_to_bytes(cv_words, cv_bytes);
}

static void output_root_bytes(const b3_output_t* o, uint8_t out[32]) {
    uint32_t words[16];
    b3_compress(o->input_cv, o->block, o->block_len, 0ULL, (uint8_t)(o->flags | B3_ROOT), words);
    cv_words_to_bytes(words, out);
}

static void hasher_push_cv(nomos_blake3_hasher_t* h, const uint8_t new_cv[32], uint64_t total_chunks) {
    uint8_t cv[32];
    b3_copy(cv, new_cv, 32U);
    while ((total_chunks & 1ULL) == 0ULL) {
        uint8_t block[64];
        h->cv_stack_len--;
        b3_copy(block, h->cv_stack + (size_t)h->cv_stack_len * 32U, 32U);
        b3_copy(block + 32U, cv, 32U);
        b3_output_t po = parent_output(block, h->key, h->chunk.flags);
        output_chaining_value(&po, cv);
        total_chunks >>= 1U;
    }
    b3_copy(h->cv_stack + (size_t)h->cv_stack_len * 32U, cv, 32U);
    h->cv_stack_len++;
}

void nomos_blake3_init(nomos_blake3_hasher_t* h) {
    if (h == NULL) {
        return;
    }
    b3_zero(h, sizeof(*h));
    b3_copy(h->key, B3_IV, sizeof(B3_IV));
    chunk_init(&h->chunk, B3_IV, 0ULL);
}

void nomos_blake3_update(nomos_blake3_hasher_t* h, const void* input_ptr, size_t input_len) {
    if (h == NULL || (input_ptr == NULL && input_len > 0U)) {
        return;
    }
    const uint8_t* input = (const uint8_t*)input_ptr;
    while (input_len > 0U) {
        if (chunk_len(&h->chunk) == NOMOS_BLAKE3_CHUNK_LEN) {
            b3_output_t co = chunk_output(&h->chunk);
            uint8_t     chunk_cv[32];
            output_chaining_value(&co, chunk_cv);
            uint64_t total_chunks = h->chunk.chunk_counter + 1ULL;
            hasher_push_cv(h, chunk_cv, total_chunks);
            chunk_init(&h->chunk, h->key, total_chunks);
        }
        size_t want = NOMOS_BLAKE3_CHUNK_LEN - chunk_len(&h->chunk);
        size_t take = input_len < want ? input_len : want;
        chunk_update(&h->chunk, input, take);
        input += take;
        input_len -= take;
    }
}

void nomos_blake3_finalize(const nomos_blake3_hasher_t* h, uint8_t out[NOMOS_BLAKE3_OUT_LEN]) {
    if (h == NULL || out == NULL) {
        return;
    }
    b3_output_t o            = chunk_output(&h->chunk);
    size_t      parent_nodes = h->cv_stack_len;
    while (parent_nodes > 0U) {
        parent_nodes--;
        uint8_t current_cv[32];
        output_chaining_value(&o, current_cv);
        uint8_t block[64];
        b3_copy(block, h->cv_stack + parent_nodes * 32U, 32U);
        b3_copy(block + 32U, current_cv, 32U);
        o = parent_output(block, h->key, h->chunk.flags);
    }
    output_root_bytes(&o, out);
}

void nomos_blake3_hash(const void* input, size_t input_len, uint8_t out[NOMOS_BLAKE3_OUT_LEN]) {
    nomos_blake3_hasher_t h;
    nomos_blake3_init(&h);
    nomos_blake3_update(&h, input, input_len);
    nomos_blake3_finalize(&h, out);
}

void nomos_blake3_hex(const uint8_t hash[NOMOS_BLAKE3_OUT_LEN], char hex_out[65]) {
    static const char HEX[] = "0123456789abcdef";
    for (size_t i = 0U; i < NOMOS_BLAKE3_OUT_LEN; ++i) {
        hex_out[i * 2U]      = HEX[hash[i] >> 4U];
        hex_out[i * 2U + 1U] = HEX[hash[i] & 0x0FU];
    }
    hex_out[64] = '\0';
}
