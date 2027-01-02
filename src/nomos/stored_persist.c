#include "stored_internal.h"

/* ---------------- Milestone M11: Crash-Safe BLAKE3 Block-Device Checkpoint & Recovery ---------------- */

static void st_put_u32_le(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8U) & 0xFFU);
    p[2] = (uint8_t)((v >> 16U) & 0xFFU);
    p[3] = (uint8_t)((v >> 24U) & 0xFFU);
}

static uint32_t st_get_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) | ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

static void st_put_u64_le(uint8_t* p, uint64_t v) {
    st_put_u32_le(p + 0U, (uint32_t)(v & 0xFFFFFFFFULL));
    st_put_u32_le(p + 4U, (uint32_t)(v >> 32U));
}

static uint64_t st_get_u64_le(const uint8_t* p) {
    return (uint64_t)st_get_u32_le(p + 0U) | ((uint64_t)st_get_u32_le(p + 4U) << 32U);
}

nomos_status_t
nomos_store_save_block_device(const nomos_store_t* s, const nomos_blk_io_t* bio, uint32_t* sectors_written_out) {
    if (sectors_written_out != NULL) {
        *sectors_written_out = 0U;
    }
    if (s == NULL || bio == NULL || bio->write_sector == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (bio->total_sectors < 4ULL) {
        return NOMOS_ERR_NO_MEMORY;
    }

    /* 1. Stream all active sealed DRON v2 objects into Sectors 3..N and hash with BLAKE3-256 */
    nomos_blake3_hasher_t objs_hasher;
    nomos_blake3_init(&objs_hasher);

    uint64_t cur_sec   = 3ULL;
    uint32_t saved_cnt = 0U;
    uint8_t  sec_buf[512];

    for (uint32_t i = 0U; i < s->obj_count; ++i) {
        const nomos_store_obj_t* obj = &s->objs[i];
        if (!obj->used || obj->sealed_ro_ptr == NULL || obj->arena_bytes < 64U ||
            obj->arena_bytes > NDRON_ARENA_QUANTUM) {
            continue;
        }
        uint32_t total_rec   = 40U + obj->arena_bytes;
        uint32_t rec_sectors = (total_rec + 511U) / 512U;
        if (cur_sec + rec_sectors > bio->total_sectors) {
            return NOMOS_ERR_NO_MEMORY;
        }

        const uint8_t* payload = (const uint8_t*)obj->sealed_ro_ptr;
        uint32_t       pay_off = 0U;

        for (uint32_t rs = 0U; rs < rec_sectors; ++rs) {
            st_zero(sec_buf, sizeof(sec_buf));
            if (rs == 0U) {
                st_put_u32_le(sec_buf + 0U, NOMOS_DISK_OBJ_MAGIC);
                st_put_u32_le(sec_buf + 4U, obj->arena_bytes);
                st_copy(sec_buf + 8U, obj->oid.bytes, 32U);
                uint32_t chunk = (obj->arena_bytes < (512U - 40U)) ? obj->arena_bytes : (512U - 40U);
                st_copy(sec_buf + 40U, payload, chunk);
                pay_off = chunk;
            } else {
                uint32_t rem   = obj->arena_bytes - pay_off;
                uint32_t chunk = rem < 512U ? rem : 512U;
                st_copy(sec_buf, payload + pay_off, chunk);
                pay_off += chunk;
            }
            nomos_blake3_update(&objs_hasher, sec_buf, sizeof(sec_buf));
            if (!bio->write_sector(bio->ctx, cur_sec++, sec_buf)) {
                return NOMOS_ERR_CAP_RIGHTS;
            }
        }
        saved_cnt++;
    }

    uint8_t objs_blake3[32];
    nomos_blake3_finalize(&objs_hasher, objs_blake3);

    /* 2. Serialize all 8 Root entries (64B each = 512B) into Sector 2 and hash with BLAKE3-256 */
    st_zero(sec_buf, sizeof(sec_buf));
    uint64_t commit_seq = 1ULL;
    for (uint32_t r = 0U; r < NOMOS_STORE_MAX_ROOTS && r < 8U; ++r) {
        uint8_t*                  ent = sec_buf + r * 64U;
        const nomos_store_root_t* rt  = &s->roots[r];
        ent[0]                        = rt->active ? 1U : 0U;
        ent[1]                        = rt->has_head ? 1U : 0U;
        st_put_u32_le(ent + 4U, s->root_gens[r]);
        st_put_u64_le(ent + 8U, rt->generation);
        st_strlcpy((char*)(ent + 16U), 16U, rt->name, st_strlen(rt->name));
        st_copy(ent + 32U, rt->head.bytes, 32U);
        commit_seq += rt->generation;
    }
    uint8_t roots_blake3[32];
    nomos_blake3_hash(sec_buf, sizeof(sec_buf), roots_blake3);
    if (!bio->write_sector(bio->ctx, 2ULL, sec_buf)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }

    /* 3. Atomically commit Sector 1 Checkpoint Header LAST! */
    uint32_t obj_sectors = (uint32_t)(cur_sec - 3ULL);
    st_zero(sec_buf, sizeof(sec_buf));
    st_put_u32_le(sec_buf + 0U, NOMOS_DISK_CKPT_MAGIC);
    st_put_u32_le(sec_buf + 4U, 1U /* format version 1 */);
    st_put_u64_le(sec_buf + 8U, commit_seq);
    st_put_u32_le(sec_buf + 16U, saved_cnt);
    st_put_u32_le(sec_buf + 20U, obj_sectors);
    st_copy(sec_buf + 24U, roots_blake3, 32U);
    st_copy(sec_buf + 56U, objs_blake3, 32U);
    if (!bio->write_sector(bio->ctx, 1ULL, sec_buf)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }

    if (sectors_written_out != NULL) {
        *sectors_written_out = obj_sectors + 2U;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_store_load_block_device(nomos_store_t*        s,
                                             const nomos_blk_io_t* bio,
                                             const char*           primary_root_name,
                                             nomos_root_cap_t*     primary_rw_cap_out,
                                             uint32_t*             objs_loaded_out) {
    if (objs_loaded_out != NULL) {
        *objs_loaded_out = 0U;
    }
    if (s == NULL || bio == NULL || bio->read_sector == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (bio->total_sectors < 4ULL) {
        return NOMOS_ERR_EMPTY;
    }

    uint8_t hdr_sec[512];
    if (!bio->read_sector(bio->ctx, 1ULL, hdr_sec)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    if (st_get_u32_le(hdr_sec + 0U) != NOMOS_DISK_CKPT_MAGIC) {
        return NOMOS_ERR_EMPTY; /* Fresh unformatted disk */
    }
    if (st_get_u32_le(hdr_sec + 4U) != 1U) {
        return NOMOS_ERR_INVALID_DRON;
    }
    uint32_t obj_count   = st_get_u32_le(hdr_sec + 16U);
    uint32_t obj_sectors = st_get_u32_le(hdr_sec + 20U);
    if (obj_count > NOMOS_STORE_MAX_OBJECTS || (3ULL + (uint64_t)obj_sectors) > bio->total_sectors) {
        return NOMOS_ERR_INVALID_DRON;
    }

    /* 1. Verify Sector 2 Root Table BLAKE3-256 digest BEFORE modifying store state */
    uint8_t root_sec[512];
    if (!bio->read_sector(bio->ctx, 2ULL, root_sec)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    uint8_t actual_roots_b3[32];
    nomos_blake3_hash(root_sec, sizeof(root_sec), actual_roots_b3);
    for (size_t b = 0U; b < 32U; ++b) {
        if (actual_roots_b3[b] != hdr_sec[24U + b]) {
            return NOMOS_ERR_INVALID_DRON;
        }
    }

    /* 2. Verify aggregate Object Stream BLAKE3-256 digest across Sectors 3 .. 3 + obj_sectors - 1 */
    nomos_blake3_hasher_t objs_hasher;
    nomos_blake3_init(&objs_hasher);
    uint8_t sec_buf[512];
    for (uint32_t k = 0U; k < obj_sectors; ++k) {
        if (!bio->read_sector(bio->ctx, 3ULL + (uint64_t)k, sec_buf)) {
            return NOMOS_ERR_CAP_RIGHTS;
        }
        nomos_blake3_update(&objs_hasher, sec_buf, sizeof(sec_buf));
    }
    uint8_t actual_objs_b3[32];
    nomos_blake3_finalize(&objs_hasher, actual_objs_b3);
    for (size_t b = 0U; b < 32U; ++b) {
        if (actual_objs_b3[b] != hdr_sec[56U + b]) {
            return NOMOS_ERR_INVALID_DRON;
        }
    }

    /* 3. Rehydrate, validate, BLAKE3-check, seal, and Datalog-index each recovered DRON v2 Arena */
    uint64_t cur_sec = 3ULL;
    for (uint32_t i = 0U; i < obj_count; ++i) {
        if (cur_sec >= 3ULL + (uint64_t)obj_sectors || !bio->read_sector(bio->ctx, cur_sec++, sec_buf)) {
            return NOMOS_ERR_INVALID_DRON;
        }
        if (st_get_u32_le(sec_buf + 0U) != NOMOS_DISK_OBJ_MAGIC) {
            return NOMOS_ERR_INVALID_DRON;
        }
        uint32_t arena_bytes = st_get_u32_le(sec_buf + 4U);
        if (arena_bytes < 64U || arena_bytes > NDRON_ARENA_QUANTUM) {
            return NOMOS_ERR_INVALID_DRON;
        }
        nomos_oid_t expected_oid;
        st_copy(expected_oid.bytes, sec_buf + 8U, 32U);

        nomos_cap_t    acap = NOMOS_CAP_INVALID;
        void*          amem = NULL;
        nomos_status_t st   = nomos_sys_arena_create(s->kernel, s->store_service_pid, &acap, &amem);
        if (st != NOMOS_OK) {
            return st;
        }
        uint8_t* dst       = (uint8_t*)amem;
        uint32_t first_len = (arena_bytes < (512U - 40U)) ? arena_bytes : (512U - 40U);
        st_copy(dst, sec_buf + 40U, first_len);
        uint32_t copied      = first_len;
        uint32_t rem_sectors = ((40U + arena_bytes + 511U) / 512U) - 1U;

        for (uint32_t rs = 0U; rs < rem_sectors; ++rs) {
            if (cur_sec >= 3ULL + (uint64_t)obj_sectors || !bio->read_sector(bio->ctx, cur_sec++, sec_buf)) {
                (void)nomos_sys_cap_drop(s->kernel, s->store_service_pid, acap);
                return NOMOS_ERR_INVALID_DRON;
            }
            uint32_t chunk = (arena_bytes - copied) < 512U ? (arena_bytes - copied) : 512U;
            st_copy(dst + copied, sec_buf, chunk);
            copied += chunk;
        }

        nomos_oid_t actual_oid;
        st = nomos_store_put(s, s->store_service_pid, &acap, &actual_oid);
        (void)nomos_sys_cap_drop(s->kernel, s->store_service_pid, acap);
        if (st != NOMOS_OK || !nomos_oid_equal(&actual_oid, &expected_oid)) {
            return NOMOS_ERR_INVALID_DRON;
        }
    }

    /* 4. Restore transactional Root CAS table from verified Sector 2 */
    nomos_root_cap_t found_primary = 0ULL;
    for (uint32_t r = 1U; r < NOMOS_STORE_MAX_ROOTS && r < 8U; ++r) {
        const uint8_t* ent = root_sec + r * 64U;
        if (ent[0] == 0U) {
            continue;
        }
        nomos_store_root_t* rt = &s->roots[r];
        st_zero(rt, sizeof(*rt));
        rt->active      = true;
        rt->owner_pid   = 1U;
        rt->has_head    = (ent[1] != 0U);
        uint32_t rgen   = st_get_u32_le(ent + 4U);
        s->root_gens[r] = (rgen > 0U) ? rgen : 1U;
        rt->generation  = st_get_u64_le(ent + 8U);
        st_strlcpy(rt->name, sizeof(rt->name), (const char*)(ent + 16U), 15U);
        st_copy(rt->head.bytes, ent + 32U, 32U);
        if (rt->has_head && find_obj_by_oid(s, &rt->head) < 0) {
            return NOMOS_ERR_INVALID_DRON;
        }
        nomos_root_cap_t cap =
            nomos_cap_make(r, s->root_gens[r], NOMOS_RIGHT_READ | NOMOS_RIGHT_WRITE | NOMOS_RIGHT_DERIVE);
        if (found_primary == 0ULL || (primary_root_name != NULL && st_streq(rt->name, primary_root_name))) {
            found_primary = cap;
        }
    }

    if (primary_rw_cap_out != NULL) {
        *primary_rw_cap_out = found_primary;
    }
    if (objs_loaded_out != NULL) {
        *objs_loaded_out = obj_count;
    }
    return NOMOS_OK;
}
