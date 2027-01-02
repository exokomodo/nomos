#include <nomos/stored.h>

static void st_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

static void st_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

static bool st_streq(const char* a, const char* b) {
    size_t i = 0U;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

static void st_strlcpy(char* dst, size_t cap, const char* src, size_t src_len) {
    if (cap == 0U) {
        return;
    }
    size_t n = src_len < (cap - 1U) ? src_len : (cap - 1U);
    if (n > 0U && src != NULL) {
        st_copy(dst, src, n);
    }
    dst[n] = '\0';
}

static size_t st_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

bool nomos_oid_equal(const nomos_oid_t* a, const nomos_oid_t* b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    for (size_t i = 0U; i < NOMOS_BLAKE3_OUT_LEN; ++i) {
        if (a->bytes[i] != b->bytes[i]) {
            return false;
        }
    }
    return true;
}

static int find_obj_by_oid(const nomos_store_t* s, const nomos_oid_t* oid) {
    for (uint32_t i = 0U; i < s->obj_count; ++i) {
        if (s->objs[i].used && nomos_oid_equal(&s->objs[i].oid, oid)) {
            return (int)i;
        }
    }
    return -1;
}

static int find_obj_by_prefix(const nomos_store_t* s, const char* ref_str) {
    /* Accept `blake3/<hexprefix>` or raw `<hexprefix>` (>= 8 hex chars) */
    const char* hex = ref_str;
    if (st_strlen(ref_str) > 7U && ref_str[0] == 'b' && ref_str[1] == 'l' && ref_str[2] == 'a' && ref_str[3] == 'k' &&
        ref_str[4] == 'e' && ref_str[5] == '3' && (ref_str[6] == '/' || ref_str[6] == ':')) {
        hex = ref_str + 7U;
    }
    size_t hlen = st_strlen(hex);
    if (hlen < 8U) {
        return -1;
    }
    if (hlen > 16U) {
        hlen = 16U;
    }
    for (uint32_t i = 0U; i < s->obj_count; ++i) {
        if (!s->objs[i].used) {
            continue;
        }
        bool match = true;
        for (size_t k = 0U; k < hlen; ++k) {
            if (s->objs[i].hex_prefix[k] != hex[k]) {
                match = false;
                break;
            }
        }
        if (match) {
            return (int)i;
        }
    }
    return -1;
}

static void add_fact(nomos_store_t* s,
                     uint8_t        kind,
                     uint32_t       obj_idx,
                     const char*    key,
                     size_t         key_len,
                     const char*    sval,
                     size_t         sval_len,
                     int64_t        ival) {
    if (s->fact_count >= NOMOS_STORE_MAX_FACTS) {
        return;
    }
    nomos_fact_t* f = &s->facts[s->fact_count++];
    st_zero(f, sizeof(*f));
    f->kind    = kind;
    f->obj_idx = obj_idx;
    st_strlcpy(f->key, sizeof(f->key), key, key_len);
    st_strlcpy(f->str_val, sizeof(f->str_val), sval, sval_len);
    f->int_val = ival;
}

static void record_obj_ref(nomos_store_obj_t* obj, const char* ref_name, uint32_t ref_len) {
    const char* hex = ref_name;
    uint32_t    len = ref_len;
    if (len > 7U && ref_name[0] == 'b' && ref_name[1] == 'l' && ref_name[2] == 'a' && ref_name[3] == 'k' &&
        ref_name[4] == 'e' && ref_name[5] == '3' && (ref_name[6] == '/' || ref_name[6] == ':')) {
        hex = ref_name + 7U;
        len -= 7U;
    }
    if (len < 8U || obj->ref_count >= NOMOS_STORE_MAX_REFS_PER_OBJ) {
        return;
    }
    st_strlcpy(obj->child_ref_prefixes[obj->ref_count++], 17U, hex, len > 16U ? 16U : len);
}

static void
index_dron_val(nomos_store_t* s, uint32_t obj_idx, const void* arena, const ndron_val_t* v, uint32_t depth) {
    if (v == NULL || depth > 8U) {
        return;
    }
    if (v->kind == (uint8_t)NDRON_REF) {
        uint32_t    rlen  = 0U;
        const char* rname = ndron_sym_lookup(arena, v->sym_or_len, &rlen);
        if (rname != NULL) {
            record_obj_ref(&s->objs[obj_idx], rname, rlen);
        }
        return;
    }
    if (v->kind == (uint8_t)NDRON_TAGGED) {
        uint32_t    tlen  = 0U;
        const char* tname = ndron_sym_lookup(arena, v->sym_or_len, &tlen);
        if (tname != NULL && depth == 0U) {
            add_fact(s, NOMOS_FACT_TAG, obj_idx, "tag", 3U, tname, tlen, 0);
        }
        index_dron_val(s, obj_idx, arena, ndron_tagged_inner(v), depth + 1U);
        return;
    }
    if (v->kind == (uint8_t)NDRON_LIST) {
        for (uint32_t i = 0U; i < v->sym_or_len; ++i) {
            index_dron_val(s, obj_idx, arena, ndron_list_get(v, i), depth + 1U);
        }
        return;
    }
    if (v->kind == (uint8_t)NDRON_MAP) {
        for (uint32_t i = 0U; i < v->sym_or_len; ++i) {
            const ndron_val_t* k   = ndron_map_key_at(v, i);
            const ndron_val_t* val = ndron_map_val_at(v, i);
            if (k != NULL && k->kind == (uint8_t)NDRON_KEYWORD && val != NULL) {
                uint32_t    klen  = 0U;
                const char* kname = ndron_sym_lookup(arena, k->sym_or_len, &klen);
                if (kname != NULL && depth <= 1U) {
                    if (val->kind == (uint8_t)NDRON_INT64) {
                        add_fact(s, NOMOS_FACT_ATTR_INT, obj_idx, kname, klen, NULL, 0U, val->as.i64);
                    } else if (val->kind == (uint8_t)NDRON_STRING) {
                        uint32_t       slen = 0U;
                        const uint8_t* sp   = ndron_bytes_ptr(val, &slen);
                        add_fact(s, NOMOS_FACT_ATTR_STR, obj_idx, kname, klen, (const char*)sp, slen, 0);
                    } else if (val->kind == (uint8_t)NDRON_SYMBOL || val->kind == (uint8_t)NDRON_KEYWORD) {
                        uint32_t    slen = 0U;
                        const char* sp   = ndron_sym_lookup(arena, val->sym_or_len, &slen);
                        add_fact(s, NOMOS_FACT_ATTR_STR, obj_idx, kname, klen, sp, slen, 0);
                    } else if (val->kind == (uint8_t)NDRON_REF) {
                        uint32_t    rlen = 0U;
                        const char* rp   = ndron_sym_lookup(arena, val->sym_or_len, &rlen);
                        add_fact(s, NOMOS_FACT_ATTR_REF, obj_idx, kname, klen, rp, rlen, 0);
                    }
                }
            }
            index_dron_val(s, obj_idx, arena, val, depth + 1U);
        }
    }
}

nomos_status_t nomos_store_init(nomos_store_t* s, nomos_kernel_t* k, uint32_t service_pid) {
    if (s == NULL || k == NULL) {
        return NOMOS_ERR_NULL;
    }
    st_zero(s, sizeof(*s));
    s->kernel            = k;
    s->store_service_pid = service_pid;
    return NOMOS_OK;
}

nomos_status_t
nomos_store_put(nomos_store_t* s, uint32_t caller_pid, nomos_cap_t* arena_cap_inout, nomos_oid_t* oid_out) {
    if (s == NULL || arena_cap_inout == NULL || oid_out == NULL) {
        return NOMOS_ERR_NULL;
    }
    void*          ro_ptr = NULL;
    nomos_status_t st     = nomos_sys_arena_map(s->kernel, caller_pid, *arena_cap_inout, false, &ro_ptr);
    if (st != NOMOS_OK) {
        return st;
    }
    if (ndron_validate(ro_ptr, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }

    /* Always seal the kernel Arena via CSpace (never trust user-set header flags alone!) */
    if ((nomos_cap_rights(*arena_cap_inout) & NOMOS_RIGHT_SEAL) != 0U) {
        st = nomos_sys_arena_seal(s->kernel, caller_pid, arena_cap_inout);
        if (st != NOMOS_OK && st != NOMOS_ERR_ALREADY_SEALED) {
            return st;
        }
    }

    const ndron_header_t* hdr = ndron_header(ro_ptr);
    nomos_oid_t           oid;
    nomos_blake3_hash(ro_ptr, hdr->total_bytes, oid.bytes);
    *oid_out = oid;

    /* Automatic content-addressed deduplication */
    int existing = find_obj_by_oid(s, &oid);
    if (existing >= 0) {
        return NOMOS_OK;
    }
    if (s->obj_count >= NOMOS_STORE_MAX_OBJECTS) {
        return NOMOS_ERR_NO_MEMORY;
    }

    /* Install a permanent read-only reference into `stored`'s own CSpace via temporary channel */
    nomos_cap_t ch_a = NOMOS_CAP_INVALID;
    nomos_cap_t ch_b = NOMOS_CAP_INVALID;
    st               = nomos_sys_chan_create(s->kernel, caller_pid, 2U, &ch_a, &ch_b);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_cap_t srv_ep = ch_b;
    if (caller_pid != s->store_service_pid) {
        st = nomos_sys_chan_grant_ep(s->kernel, caller_pid, ch_b, s->store_service_pid, &srv_ep);
        if (st != NOMOS_OK) {
            return st;
        }
    }
    st = nomos_sys_chan_send(s->kernel, caller_pid, ch_a, *arena_cap_inout, NOMOS_XFER_SHARE, NULL, 0U);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_ipc_msg_t rx;
    st = nomos_sys_chan_recv(s->kernel, s->store_service_pid, srv_ep, &rx);
    (void)nomos_sys_cap_drop(s->kernel, caller_pid, ch_a);
    (void)nomos_sys_cap_drop(s->kernel, s->store_service_pid, srv_ep);
    if (st != NOMOS_OK) {
        return st;
    }

    uint32_t           idx = s->obj_count++;
    nomos_store_obj_t* obj = &s->objs[idx];
    st_zero(obj, sizeof(*obj));
    obj->used = true;
    obj->oid  = oid;
    char full_hex[65];
    nomos_blake3_hex(oid.bytes, full_hex);
    st_strlcpy(obj->hex_prefix, sizeof(obj->hex_prefix), full_hex, 16U);
    obj->arena_bytes       = hdr->total_bytes;
    obj->kernel_sealed_cap = rx.arena_cap;
    obj->sealed_ro_ptr     = rx.arena_ro_ptr;

    index_dron_val(s, idx, rx.arena_ro_ptr, ndron_root(rx.arena_ro_ptr), 0U);
    return NOMOS_OK;
}

static nomos_status_t lookup_root_cap(const nomos_store_t*       s,
                                      nomos_root_cap_t           cap,
                                      uint16_t                   req_rights,
                                      const nomos_store_root_t** root_out,
                                      uint32_t*                  idx_out) {
    uint32_t slot   = nomos_cap_slot(cap);
    uint32_t gen    = nomos_cap_gen(cap);
    uint16_t rights = nomos_cap_rights(cap);
    if (slot == 0U || slot >= NOMOS_STORE_MAX_ROOTS) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if (!s->roots[slot].active || s->root_gens[slot] != gen) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if ((rights & req_rights) != req_rights) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    if (root_out != NULL) {
        *root_out = &s->roots[slot];
    }
    if (idx_out != NULL) {
        *idx_out = slot;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_store_root_create(nomos_store_t*     s,
                                       uint32_t           owner_pid,
                                       const char*        name,
                                       const nomos_oid_t* initial_oid,
                                       nomos_root_cap_t*  rw_root_cap_out) {
    if (s == NULL || rw_root_cap_out == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (initial_oid != NULL && find_obj_by_oid(s, initial_oid) < 0) {
        return NOMOS_ERR_CAP_INVALID;
    }
    for (uint32_t r = 1U; r < NOMOS_STORE_MAX_ROOTS; ++r) {
        if (!s->roots[r].active) {
            uint32_t            gen = ++s->root_gens[r];
            nomos_store_root_t* rt  = &s->roots[r];
            st_zero(rt, sizeof(*rt));
            rt->active     = true;
            rt->owner_pid  = owner_pid;
            const char* nm = name != NULL ? name : "root";
            st_strlcpy(rt->name, sizeof(rt->name), nm, st_strlen(nm));
            if (initial_oid != NULL) {
                rt->head       = *initial_oid;
                rt->has_head   = true;
                rt->generation = 1ULL;
            }
            uint16_t rights  = NOMOS_RIGHT_READ | NOMOS_RIGHT_WRITE | NOMOS_RIGHT_DERIVE;
            *rw_root_cap_out = nomos_cap_make(r, gen, rights);
            return NOMOS_OK;
        }
    }
    return NOMOS_ERR_NO_MEMORY;
}

nomos_status_t nomos_store_root_derive_ro(nomos_store_t* s, nomos_root_cap_t rw_cap, nomos_root_cap_t* ro_cap_out) {
    if (s == NULL || ro_cap_out == NULL) {
        return NOMOS_ERR_NULL;
    }
    uint32_t       slot = 0U;
    nomos_status_t st   = lookup_root_cap(s, rw_cap, NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE, NULL, &slot);
    if (st != NOMOS_OK) {
        return st;
    }
    *ro_cap_out = nomos_cap_make(slot, s->root_gens[slot], NOMOS_RIGHT_READ);
    return NOMOS_OK;
}

nomos_status_t nomos_store_root_cas(nomos_store_t*     s,
                                    nomos_root_cap_t   rw_cap,
                                    const nomos_oid_t* expected_old,
                                    const nomos_oid_t* desired_new,
                                    uint64_t*          new_gen_out) {
    if (s == NULL || desired_new == NULL) {
        return NOMOS_ERR_NULL;
    }
    uint32_t       slot = 0U;
    nomos_status_t st   = lookup_root_cap(s, rw_cap, NOMOS_RIGHT_WRITE, NULL, &slot);
    if (st != NOMOS_OK) {
        return st;
    }
    if (find_obj_by_oid(s, desired_new) < 0) {
        return NOMOS_ERR_CAP_INVALID;
    }
    nomos_store_root_t* rt = &s->roots[slot];
    if (expected_old == NULL) {
        if (rt->has_head) {
            return NOMOS_ERR_WOULD_BLOCK; /* CAS mismatch */
        }
    } else if (!rt->has_head || !nomos_oid_equal(&rt->head, expected_old)) {
        return NOMOS_ERR_WOULD_BLOCK; /* CAS mismatch */
    }
    rt->head     = *desired_new;
    rt->has_head = true;
    rt->generation++;
    if (new_gen_out != NULL) {
        *new_gen_out = rt->generation;
    }
    return NOMOS_OK;
}

nomos_status_t
nomos_store_root_head(const nomos_store_t* s, nomos_root_cap_t root_cap, nomos_oid_t* head_out, uint64_t* gen_out) {
    if (s == NULL) {
        return NOMOS_ERR_NULL;
    }
    const nomos_store_root_t* rt = NULL;
    nomos_status_t            st = lookup_root_cap(s, root_cap, NOMOS_RIGHT_READ, &rt, NULL);
    if (st != NOMOS_OK) {
        return st;
    }
    if (!rt->has_head) {
        return NOMOS_ERR_EMPTY;
    }
    if (head_out != NULL) {
        *head_out = rt->head;
    }
    if (gen_out != NULL) {
        *gen_out = rt->generation;
    }
    return NOMOS_OK;
}

/* Computes transitive reachability bitset from a set of authorized Root capabilities */
static nomos_status_t compute_reachable_objs(const nomos_store_t*    s,
                                             const nomos_root_cap_t* roots,
                                             uint32_t                root_count,
                                             bool                    reachable[NOMOS_STORE_MAX_OBJECTS]) {
    st_zero(reachable, NOMOS_STORE_MAX_OBJECTS * sizeof(bool));
    uint32_t queue[NOMOS_STORE_MAX_OBJECTS];
    uint32_t q_head = 0U;
    uint32_t q_tail = 0U;

    for (uint32_t i = 0U; i < root_count; ++i) {
        const nomos_store_root_t* rt = NULL;
        nomos_status_t            st = lookup_root_cap(s, roots[i], NOMOS_RIGHT_READ, &rt, NULL);
        if (st != NOMOS_OK) {
            return st;
        }
        if (rt->has_head) {
            int idx = find_obj_by_oid(s, &rt->head);
            if (idx >= 0 && !reachable[idx]) {
                reachable[idx]  = true;
                queue[q_tail++] = (uint32_t)idx;
            }
        }
    }

    while (q_head < q_tail) {
        uint32_t                 cur = queue[q_head++];
        const nomos_store_obj_t* obj = &s->objs[cur];
        for (uint32_t r = 0U; r < obj->ref_count; ++r) {
            int child = find_obj_by_prefix(s, obj->child_ref_prefixes[r]);
            if (child >= 0 && !reachable[child]) {
                reachable[child] = true;
                queue[q_tail++]  = (uint32_t)child;
            }
        }
    }
    return NOMOS_OK;
}

nomos_status_t nomos_store_get(nomos_store_t*     s,
                               uint32_t           caller_pid,
                               nomos_root_cap_t   auth_root_cap,
                               const nomos_oid_t* target_oid,
                               nomos_cap_t*       ro_arena_cap_out,
                               const void**       ro_arena_ptr_out) {
    if (s == NULL || target_oid == NULL) {
        return NOMOS_ERR_NULL;
    }
    bool           reachable[NOMOS_STORE_MAX_OBJECTS];
    nomos_status_t st = compute_reachable_objs(s, &auth_root_cap, 1U, reachable);
    if (st != NOMOS_OK) {
        return st;
    }
    int idx = find_obj_by_oid(s, target_oid);
    if (idx < 0 || !reachable[idx]) {
        return NOMOS_ERR_CAP_RIGHTS; /* Unauthorized or unreferenced hash! */
    }
    const nomos_store_obj_t* obj = &s->objs[idx];
    if (ro_arena_ptr_out != NULL) {
        *ro_arena_ptr_out = obj->sealed_ro_ptr;
    }
    if (ro_arena_cap_out != NULL) {
        if (caller_pid == s->store_service_pid) {
            return nomos_sys_cap_derive(
                s->kernel, s->store_service_pid, obj->kernel_sealed_cap, NOMOS_RIGHT_READ, ro_arena_cap_out);
        }
        nomos_cap_t ch_a = NOMOS_CAP_INVALID;
        nomos_cap_t ch_b = NOMOS_CAP_INVALID;
        st               = nomos_sys_chan_create(s->kernel, s->store_service_pid, 2U, &ch_a, &ch_b);
        if (st != NOMOS_OK) {
            return st;
        }
        nomos_cap_t caller_ep = NOMOS_CAP_INVALID;
        st                    = nomos_sys_chan_grant_ep(s->kernel, s->store_service_pid, ch_b, caller_pid, &caller_ep);
        if (st != NOMOS_OK) {
            return st;
        }
        st = nomos_sys_chan_send(
            s->kernel, s->store_service_pid, ch_a, obj->kernel_sealed_cap, NOMOS_XFER_SHARE, NULL, 0U);
        if (st != NOMOS_OK) {
            return st;
        }
        nomos_ipc_msg_t rx;
        st = nomos_sys_chan_recv(s->kernel, caller_pid, caller_ep, &rx);
        (void)nomos_sys_cap_drop(s->kernel, s->store_service_pid, ch_a);
        (void)nomos_sys_cap_drop(s->kernel, caller_pid, caller_ep);
        if (st != NOMOS_OK) {
            return st;
        }
        *ro_arena_cap_out = rx.arena_cap;
    }
    return NOMOS_OK;
}

static bool obj_matches_clause(const nomos_store_t* s, uint32_t obj_idx, const nomos_dl_clause_t* c) {
    const char* key = c->key[0] == ':' ? (c->key + 1U) : c->key;
    for (uint32_t i = 0U; i < s->fact_count; ++i) {
        const nomos_fact_t* f = &s->facts[i];
        if (f->obj_idx != obj_idx) {
            continue;
        }
        switch (c->op) {
        case NOMOS_DL_TAG_EQ:
            if (f->kind == (uint8_t)NOMOS_FACT_TAG && st_streq(f->str_val, c->str_val)) {
                return true;
            }
            break;
        case NOMOS_DL_STR_EQ:
            if (f->kind == (uint8_t)NOMOS_FACT_ATTR_STR && st_streq(f->key, key) && st_streq(f->str_val, c->str_val)) {
                return true;
            }
            break;
        case NOMOS_DL_REF_EQ:
            if (f->kind == (uint8_t)NOMOS_FACT_ATTR_REF && st_streq(f->key, key) && st_streq(f->str_val, c->str_val)) {
                return true;
            }
            break;
        case NOMOS_DL_INT_EQ:
            if (f->kind == (uint8_t)NOMOS_FACT_ATTR_INT && st_streq(f->key, key) && f->int_val == c->int_val) {
                return true;
            }
            break;
        case NOMOS_DL_INT_GT:
            if (f->kind == (uint8_t)NOMOS_FACT_ATTR_INT && st_streq(f->key, key) && f->int_val > c->int_val) {
                return true;
            }
            break;
        case NOMOS_DL_INT_LT:
            if (f->kind == (uint8_t)NOMOS_FACT_ATTR_INT && st_streq(f->key, key) && f->int_val < c->int_val) {
                return true;
            }
            break;
        default:
            break;
        }
    }
    return false;
}

nomos_status_t nomos_store_query(const nomos_store_t*    s,
                                 const nomos_root_cap_t* auth_roots,
                                 uint32_t                auth_root_count,
                                 const nomos_dl_query_t* query,
                                 nomos_oid_t*            results_out,
                                 const void**            arena_ptrs_out,
                                 uint32_t                max_results,
                                 uint32_t*               match_count_out) {
    if (s == NULL || query == NULL || match_count_out == NULL) {
        return NOMOS_ERR_NULL;
    }
    bool           reachable[NOMOS_STORE_MAX_OBJECTS];
    nomos_status_t st = compute_reachable_objs(s, auth_roots, auth_root_count, reachable);
    if (st != NOMOS_OK) {
        return st;
    }

    uint32_t matches = 0U;
    for (uint32_t obj_idx = 0U; obj_idx < s->obj_count; ++obj_idx) {
        if (!s->objs[obj_idx].used || !reachable[obj_idx]) {
            continue;
        }
        bool ok = true;
        for (uint32_t c = 0U; c < query->clause_count; ++c) {
            bool hit = obj_matches_clause(s, obj_idx, &query->clauses[c]);
            if (query->clauses[c].negated ? hit : !hit) {
                ok = false;
                break;
            }
        }
        if (ok) {
            if (matches < max_results) {
                if (results_out != NULL) {
                    results_out[matches] = s->objs[obj_idx].oid;
                }
                if (arena_ptrs_out != NULL) {
                    arena_ptrs_out[matches] = s->objs[obj_idx].sealed_ro_ptr;
                }
            }
            matches++;
        }
    }
    *match_count_out = matches;
    return NOMOS_OK;
}

nomos_status_t nomos_store_spawn_package(nomos_store_t*     s,
                                         uint32_t           launcher_pid,
                                         nomos_root_cap_t   pkg_root_cap,
                                         const nomos_oid_t* pkg_oid,
                                         uint32_t*          spawned_pid_out,
                                         uint32_t*          verified_dep_count_out) {
    if (s == NULL || pkg_oid == NULL || spawned_pid_out == NULL) {
        return NOMOS_ERR_NULL;
    }
    nomos_cap_t    pkg_arena_cap = NOMOS_CAP_INVALID;
    const void*    pkg_arena     = NULL;
    nomos_status_t st            = nomos_store_get(s, launcher_pid, pkg_root_cap, pkg_oid, &pkg_arena_cap, &pkg_arena);
    if (st != NOMOS_OK) {
        return st;
    }

    /* Validate `^Package {:name "..." :deps {...}}` declarative sysroot graph */
    const ndron_val_t* root = ndron_root(pkg_arena);
    if (root == NULL || root->kind != (uint8_t)NDRON_TAGGED) {
        return NOMOS_ERR_INVALID_DRON;
    }
    uint32_t    tlen  = 0U;
    const char* tname = ndron_sym_lookup(pkg_arena, root->sym_or_len, &tlen);
    if (tname == NULL || tlen != 7U || !st_streq(tname, "Package")) {
        return NOMOS_ERR_INVALID_DRON;
    }
    const ndron_val_t* pkg_map = ndron_tagged_inner(root);
    const ndron_val_t* name_v  = ndron_map_get_kw(pkg_arena, pkg_map, ":name");
    uint32_t           nlen    = 0U;
    const uint8_t*     nbytes  = ndron_bytes_ptr(name_v, &nlen);
    char               proc_name[24];
    st_strlcpy(proc_name, sizeof(proc_name), (const char*)nbytes, nlen);

    /* Verify every pinned `@blake3/<prefix>` dependency exists and matches its BLAKE3 hash! */
    uint32_t           dep_count = 0U;
    const ndron_val_t* deps_v    = ndron_map_get_kw(pkg_arena, pkg_map, ":deps");
    if (deps_v != NULL && deps_v->kind == (uint8_t)NDRON_MAP) {
        for (uint32_t i = 0U; i < deps_v->sym_or_len; ++i) {
            const ndron_val_t* dref = ndron_map_val_at(deps_v, i);
            if (dref == NULL || dref->kind != (uint8_t)NDRON_REF) {
                return NOMOS_ERR_INVALID_DRON;
            }
            uint32_t    rlen    = 0U;
            const char* rstr    = ndron_sym_lookup(pkg_arena, dref->sym_or_len, &rlen);
            int         dep_idx = (rstr != NULL) ? find_obj_by_prefix(s, rstr) : -1;
            if (dep_idx < 0) {
                return NOMOS_ERR_CAP_INVALID;
            }
            /* Re-verify cryptographic BLAKE3 integrity of pinned dependency slab */
            uint8_t verify_digest[NOMOS_BLAKE3_OUT_LEN];
            nomos_blake3_hash(s->objs[dep_idx].sealed_ro_ptr, s->objs[dep_idx].arena_bytes, verify_digest);
            nomos_oid_t actual_oid;
            st_copy(actual_oid.bytes, verify_digest, NOMOS_BLAKE3_OUT_LEN);
            if (!nomos_oid_equal(&actual_oid, &s->objs[dep_idx].oid)) {
                return NOMOS_ERR_CAP_INVALID;
            }
            dep_count++;
        }
    }

    st = nomos_sys_spawn(s->kernel,
                         launcher_pid,
                         proc_name[0] != '\0' ? proc_name : "pkg-proc",
                         pkg_arena_cap,
                         NOMOS_XFER_SHARE,
                         spawned_pid_out,
                         NULL,
                         NULL);
    (void)nomos_sys_cap_drop(s->kernel, launcher_pid, pkg_arena_cap);
    if (st != NOMOS_OK) {
        return st;
    }
    if (verified_dep_count_out != NULL) {
        *verified_dep_count_out = dep_count;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_store_attach_to_root(nomos_store_t*     s,
                                          uint32_t           caller_pid,
                                          nomos_root_cap_t   rw_root_cap,
                                          const nomos_oid_t* child_oid) {
    if (s == NULL || child_oid == NULL) {
        return NOMOS_ERR_NULL;
    }
    int child_idx = find_obj_by_oid(s, child_oid);
    if (child_idx < 0) {
        return NOMOS_ERR_CAP_INVALID;
    }

    char        refs[NOMOS_STORE_MAX_REFS_PER_OBJ][17];
    uint32_t    ref_cnt = 0U;
    nomos_oid_t old_head;
    bool        had_head = (nomos_store_root_head(s, rw_root_cap, &old_head, NULL) == NOMOS_OK);
    if (had_head) {
        if (nomos_oid_equal(&old_head, child_oid)) {
            return NOMOS_OK;
        }
        int old_idx = find_obj_by_oid(s, &old_head);
        if (old_idx >= 0) {
            const void*        old_arena = s->objs[old_idx].sealed_ro_ptr;
            const ndron_val_t* oroot     = ndron_root(old_arena);
            uint32_t           otlen     = 0U;
            const char*        otag      = (oroot != NULL && oroot->kind == (uint8_t)NDRON_TAGGED)
                                               ? ndron_sym_lookup(old_arena, oroot->sym_or_len, &otlen)
                                               : NULL;
            if (otag != NULL && otlen == 7U && st_streq(otag, "Catalog")) {
                const ndron_val_t* cmap  = ndron_tagged_inner(oroot);
                const ndron_val_t* items = ndron_map_get_kw(old_arena, cmap, ":items");
                if (items != NULL && items->kind == (uint8_t)NDRON_LIST) {
                    for (uint32_t i = 0U; i < items->sym_or_len && ref_cnt + 1U < NOMOS_STORE_MAX_REFS_PER_OBJ; ++i) {
                        const ndron_val_t* el   = ndron_list_get(items, i);
                        uint32_t           rlen = 0U;
                        const char*        rstr = ndron_sym_lookup(old_arena, el->sym_or_len, &rlen);
                        if (rstr != NULL) {
                            st_strlcpy(refs[ref_cnt++], 17U, rstr, rlen);
                        }
                    }
                }
            } else {
                st_strlcpy(refs[ref_cnt++], 17U, s->objs[old_idx].hex_prefix, 16U);
            }
        }
    }

    for (uint32_t i = 0U; i < ref_cnt; ++i) {
        if (st_streq(refs[i], s->objs[child_idx].hex_prefix)) {
            return NOMOS_OK;
        }
    }
    if (ref_cnt >= NOMOS_STORE_MAX_REFS_PER_OBJ) {
        return NOMOS_ERR_NO_MEMORY;
    }
    st_strlcpy(refs[ref_cnt++], 17U, s->objs[child_idx].hex_prefix, 16U);

    nomos_cap_t    cat_cap = NOMOS_CAP_INVALID;
    void*          cat_mem = NULL;
    nomos_status_t st      = nomos_sys_arena_create(s->kernel, caller_pid, &cat_cap, &cat_mem);
    if (st != NOMOS_OK) {
        return st;
    }
    ndron_builder_t b;
    ndron_builder_init(&b, cat_mem, NDRON_ARENA_QUANTUM);
    uint32_t croot  = 0U;
    uint32_t cmap   = 0U;
    uint32_t ckv    = 0U;
    uint32_t lelems = 0U;
    ndron_alloc_slots(&b, 1U, &croot);
    ndron_set_tagged(&b, croot, "Catalog", 7U, &cmap);
    ndron_set_map(&b, cmap, 1U, &ckv);
    ndron_set_sym_kind(&b, ckv + 0U, NDRON_KEYWORD, "items", 5U);
    ndron_set_list(&b, ckv + 16U, ref_cnt, &lelems);
    for (uint32_t i = 0U; i < ref_cnt; ++i) {
        ndron_set_sym_kind(&b, lelems + i * 16U, NDRON_REF, refs[i], (uint32_t)st_strlen(refs[i]));
    }
    if (ndron_builder_finish(&b, croot, NULL, NULL) != NDRON_OK) {
        (void)nomos_sys_cap_drop(s->kernel, caller_pid, cat_cap);
        return NOMOS_ERR_INVALID_DRON;
    }

    nomos_oid_t cat_oid;
    st = nomos_store_put(s, caller_pid, &cat_cap, &cat_oid);
    (void)nomos_sys_cap_drop(s->kernel, caller_pid, cat_cap);
    if (st != NOMOS_OK) {
        return st;
    }
    return nomos_store_root_cas(s, rw_root_cap, had_head ? &old_head : NULL, &cat_oid, NULL);
}
