#include <nomos/net_cap.h>

static void nc_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

static size_t nc_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

static void nc_strlcpy(char* dst, size_t cap, const char* src, size_t len) {
    if (cap == 0U) {
        return;
    }
    size_t n = len < (cap - 1U) ? len : (cap - 1U);
    for (size_t i = 0U; i < n; ++i) {
        dst[i] = src[i];
    }
    dst[n] = '\0';
}

static uint32_t cidr_mask32(uint8_t prefix_len) {
    if (prefix_len == 0U) {
        return 0U;
    }
    if (prefix_len >= 32U) {
        return 0xFFFFFFFFU;
    }
    return 0xFFFFFFFFU << (32U - prefix_len);
}

static bool ipv4_in_cidr(uint32_t ip, uint32_t net_base, uint8_t prefix_len) {
    uint32_t mask = cidr_mask32(prefix_len);
    return (ip & mask) == (net_base & mask);
}

/* Boundary-aware DNS suffix match: `sub.exokomodo.com` matches `exokomodo.com`, `badexokomodo.com` does NOT */
static bool domain_matches_suffix(const char* host, size_t hlen, const char* suffix) {
    size_t slen = nc_strlen(suffix);
    if (slen == 0U) {
        return true;
    }
    if (hlen < slen) {
        return false;
    }
    size_t off = hlen - slen;
    for (size_t i = 0U; i < slen; ++i) {
        if (host[off + i] != suffix[i]) {
            return false;
        }
    }
    return off == 0U || host[off - 1U] == '.';
}

void nomos_netd_init(nomos_netd_t* netd) {
    if (netd != NULL) {
        nc_zero(netd, sizeof(*netd));
    }
}

static nomos_status_t alloc_policy(nomos_netd_t*    netd,
                                   uint32_t         ipv4,
                                   uint8_t          prefix_len,
                                   uint16_t         port_min,
                                   uint16_t         port_max,
                                   uint16_t         proto_mask,
                                   const char*      domain_suffix,
                                   nomos_net_cap_t* cap_out) {
    if (prefix_len > 32U || port_min > port_max || proto_mask == 0U) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    for (uint32_t i = 1U; i < NOMOS_NET_MAX_POLICIES; ++i) {
        if (!netd->policies[i].active) {
            uint32_t            gen = ++netd->policies[i].gen;
            nomos_net_policy_t* p   = &netd->policies[i];
            nc_zero(p, sizeof(*p));
            p->active     = true;
            p->gen        = gen;
            p->cidr_ipv4  = ipv4 & cidr_mask32(prefix_len);
            p->prefix_len = prefix_len;
            p->port_min   = port_min;
            p->port_max   = port_max;
            p->proto_mask = proto_mask;
            if (domain_suffix != NULL) {
                nc_strlcpy(p->domain_suffix, sizeof(p->domain_suffix), domain_suffix, nc_strlen(domain_suffix));
            }
            *cap_out = nomos_cap_make(i, gen, NOMOS_RIGHT_SEND | NOMOS_RIGHT_DERIVE);
            return NOMOS_OK;
        }
    }
    return NOMOS_ERR_NO_MEMORY;
}

nomos_status_t nomos_netd_mint_root(nomos_netd_t*    netd,
                                    uint32_t         cidr_ipv4,
                                    uint8_t          prefix_len,
                                    uint16_t         port_min,
                                    uint16_t         port_max,
                                    uint16_t         proto_mask,
                                    const char*      domain_suffix,
                                    nomos_net_cap_t* cap_out) {
    if (netd == NULL || cap_out == NULL) {
        return NOMOS_ERR_NULL;
    }
    return alloc_policy(netd, cidr_ipv4, prefix_len, port_min, port_max, proto_mask, domain_suffix, cap_out);
}

static const nomos_net_policy_t* lookup_policy(const nomos_netd_t* netd, nomos_net_cap_t cap, uint16_t req_rights) {
    uint32_t slot   = nomos_cap_slot(cap);
    uint32_t gen    = nomos_cap_gen(cap);
    uint16_t rights = nomos_cap_rights(cap);
    if (netd == NULL || slot == 0U || slot >= NOMOS_NET_MAX_POLICIES || !netd->policies[slot].active ||
        netd->policies[slot].gen != gen) {
        return NULL;
    }
    if ((rights & req_rights) != req_rights) {
        return NULL;
    }
    return &netd->policies[slot];
}

nomos_status_t nomos_netd_attenuate(nomos_netd_t*    netd,
                                    nomos_net_cap_t  parent_cap,
                                    uint32_t         narrower_ipv4,
                                    uint8_t          narrower_prefix_len,
                                    uint16_t         narrower_port_min,
                                    uint16_t         narrower_port_max,
                                    uint16_t         narrower_proto_mask,
                                    const char*      narrower_domain_suffix,
                                    nomos_net_cap_t* child_cap_out) {
    if (netd == NULL || child_cap_out == NULL) {
        return NOMOS_ERR_NULL;
    }
    const nomos_net_policy_t* parent = lookup_policy(netd, parent_cap, NOMOS_RIGHT_DERIVE);
    if (parent == NULL) {
        return NOMOS_ERR_CAP_INVALID;
    }

    /* 1. CIDR subnet can only narrow (prefix_len >= parent->prefix_len and inside parent subnet) */
    if (narrower_prefix_len < parent->prefix_len || narrower_prefix_len > 32U ||
        !ipv4_in_cidr(narrower_ipv4, parent->cidr_ipv4, parent->prefix_len)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    /* 2. Port window can only shrink */
    if (narrower_port_min < parent->port_min || narrower_port_max > parent->port_max ||
        narrower_port_min > narrower_port_max) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    /* 3. Protocol bits must be a subset of parent */
    if (narrower_proto_mask == 0U || (narrower_proto_mask & ~parent->proto_mask) != 0U) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    /* 4. Domain suffix must satisfy parent's domain suffix */
    const char* dom = narrower_domain_suffix != NULL ? narrower_domain_suffix : "";
    if (!domain_matches_suffix(dom, nc_strlen(dom), parent->domain_suffix)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }

    return alloc_policy(netd,
                        narrower_ipv4,
                        narrower_prefix_len,
                        narrower_port_min,
                        narrower_port_max,
                        narrower_proto_mask,
                        dom,
                        child_cap_out);
}

static uint16_t parse_proto_sym(const char* s, uint32_t len) {
    if (len == 3U && s[0] == 't' && s[1] == 'c' && s[2] == 'p') {
        return NOMOS_PROTO_TCP;
    }
    if (len == 5U && s[0] == 't' && s[1] == 'l' && s[2] == 's' && s[3] == '1' && s[4] == '3') {
        return NOMOS_PROTO_TLS13;
    }
    if (len == 5U && s[0] == 'h' && s[1] == 't' && s[2] == 't' && s[3] == 'p' && s[4] == 's') {
        return NOMOS_PROTO_HTTPS;
    }
    return 0U;
}

nomos_status_t
nomos_netd_authorize_dron(const nomos_netd_t* netd, nomos_net_cap_t net_cap, const void* connect_dron_arena) {
    const nomos_net_policy_t* pol = lookup_policy(netd, net_cap, NOMOS_RIGHT_SEND);
    if (pol == NULL) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    if (ndron_validate(connect_dron_arena, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    const ndron_val_t* root = ndron_root(connect_dron_arena);
    const ndron_val_t* cmap = (root != NULL && root->kind == (uint8_t)NDRON_TAGGED) ? ndron_tagged_inner(root) : root;

    const ndron_val_t* host_v  = ndron_map_get_kw(connect_dron_arena, cmap, ":host");
    const ndron_val_t* ip_v    = ndron_map_get_kw(connect_dron_arena, cmap, ":ip");
    const ndron_val_t* port_v  = ndron_map_get_kw(connect_dron_arena, cmap, ":port");
    const ndron_val_t* proto_v = ndron_map_get_kw(connect_dron_arena, cmap, ":proto");

    if (ip_v == NULL || ip_v->kind != (uint8_t)NDRON_LIST || ip_v->sym_or_len != 4U || port_v == NULL ||
        port_v->kind != (uint8_t)NDRON_INT64 || proto_v == NULL) {
        return NOMOS_ERR_INVALID_DRON;
    }

    uint32_t ip   = nomos_ipv4_pack((uint8_t)ndron_list_get(ip_v, 0U)->as.i64,
                                    (uint8_t)ndron_list_get(ip_v, 1U)->as.i64,
                                    (uint8_t)ndron_list_get(ip_v, 2U)->as.i64,
                                    (uint8_t)ndron_list_get(ip_v, 3U)->as.i64);
    int64_t  port = port_v->as.i64;

    uint32_t    plen      = 0U;
    const char* pstr      = ndron_sym_lookup(connect_dron_arena, proto_v->sym_or_len, &plen);
    uint16_t    req_proto = pstr != NULL ? parse_proto_sym(pstr, plen) : 0U;

    uint32_t       hlen   = 0U;
    const uint8_t* hbytes = host_v != NULL ? ndron_bytes_ptr(host_v, &hlen) : NULL;

    if (!ipv4_in_cidr(ip, pol->cidr_ipv4, pol->prefix_len)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    if (port < pol->port_min || port > pol->port_max) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    if (req_proto == 0U || (pol->proto_mask & req_proto) == 0U) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    if (!domain_matches_suffix(hbytes != NULL ? (const char*)hbytes : "", hlen, pol->domain_suffix)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    return NOMOS_OK;
}
