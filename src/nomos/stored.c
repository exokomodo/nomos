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
