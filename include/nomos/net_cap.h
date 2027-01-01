#ifndef NOMOS_NET_CAP_H
#define NOMOS_NET_CAP_H

#include <nomos/cap.h>
#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M6 — `netd`: Zero-Ambient-Authority Capability-Scoped Networking.
 *
 * Processes hold zero network access by default. Outbound/inbound connections require
 * an unforgeable `nomos_net_cap_t` bounding:
 *  - IPv4 CIDR subnet (`base_ipv4`, `prefix_len` 0..32)
 *  - Port window (`port_min` .. `port_max`)
 *  - Protocol mask (`TCP`, `TLS13`, `HTTPS`)
 *  - Domain suffix constraint (e.g., `"exokomodo.com"` allows `"exokomodo.com"` and
 *    `"api.exokomodo.com"`, rejecting `"evil-exokomodo.com"`)
 * Derived capabilities can strictly narrow—never widen—any dimension.
 */

#define NOMOS_NET_MAX_POLICIES 32U

#define NOMOS_PROTO_TCP (1U << 0)
#define NOMOS_PROTO_TLS13 (1U << 1)
#define NOMOS_PROTO_HTTPS (1U << 2)

typedef uint64_t nomos_net_cap_t;

typedef struct nomos_net_policy {
    bool     active;
    uint32_t gen;
    uint32_t cidr_ipv4;  /* Host-order 32-bit IPv4 (e.g., 0x0A000000 = 10.0.0.0) */
    uint8_t  prefix_len; /* 0 .. 32 */
    uint16_t port_min;
    uint16_t port_max;
    uint16_t proto_mask;
    char     domain_suffix[48]; /* Empty = any domain matching CIDR */
} nomos_net_policy_t;

typedef struct nomos_netd {
    nomos_net_policy_t policies[NOMOS_NET_MAX_POLICIES];
} nomos_netd_t;

inline static uint32_t nomos_ipv4_pack(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return ((uint32_t)a << 24U) | ((uint32_t)b << 16U) | ((uint32_t)c << 8U) | (uint32_t)d;
}

void nomos_netd_init(nomos_netd_t* netd);

nomos_status_t nomos_netd_mint_root(nomos_netd_t*    netd,
                                    uint32_t         cidr_ipv4,
                                    uint8_t          prefix_len,
                                    uint16_t         port_min,
                                    uint16_t         port_max,
                                    uint16_t         proto_mask,
                                    const char*      domain_suffix,
                                    nomos_net_cap_t* cap_out);

/* Strictly narrows CIDR prefix, port range, protocol mask, and domain suffix */
nomos_status_t nomos_netd_attenuate(nomos_netd_t*    netd,
                                    nomos_net_cap_t  parent_cap,
                                    uint32_t         narrower_ipv4,
                                    uint8_t          narrower_prefix_len,
                                    uint16_t         narrower_port_min,
                                    uint16_t         narrower_port_max,
                                    uint16_t         narrower_proto_mask,
                                    const char*      narrower_domain_suffix,
                                    nomos_net_cap_t* child_cap_out);

/* Authorizes a structured `^NetConnect {:host "..." :ip (a b c d) :port 443 :proto :https}` DRON arena */
nomos_status_t
nomos_netd_authorize_dron(const nomos_netd_t* netd, nomos_net_cap_t net_cap, const void* connect_dron_arena);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_NET_CAP_H */
