/* Field-ops extensions for WT32-ETH01 (GeekOps companion):
 * 1. Wi-Fi-only delayed fallback DHCP responder (zero ETH TX leakage, no fake gateway).
 * 2. Wired-side (ETH RX) broadcast / multicast / ARP / top-talker pps counters.
 * 3. Shared dual-mode state (Mode A: L2 Bridge, Mode B: Phone Hotspot -> ETH NAT).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lwip/netif.h"
#include "lwip/pbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

// Operating mode persisted in NVS ("op_mode"): 0 = L2 Bridge, 1 = Phone Hotspot Share (STA->ETH NAT)
extern int  op_mode;
extern bool auto_dhcp_enabled;
extern char *sta_ssid;
extern char *sta_passwd;
extern bool eth_link_is_up;

typedef struct {
    uint32_t bcast_pps;
    uint32_t mcast_pps;
    uint32_t arp_pps;
    uint32_t rx_pps;
    uint8_t  top_mac[6];
    uint32_t top_pps;
    bool     upstream_dhcp_seen;
    bool     fallback_dhcp_active;
    bool     fallback_br_ip_active;
} field_stats_t;

// Called from netif_hooks.c when AP netif hook is installed
void field_ops_set_ap_tx(struct netif *netif, netif_linkoutput_fn orig_linkoutput);

// Called from netif_hooks.c on every ETH RX frame (wired side from switch)
void field_ops_on_eth_rx(struct pbuf *p);

// Called from netif_hooks.c on every AP RX frame (from Wi-Fi phone).
// Returns true if the frame was consumed locally by the fallback DHCP responder.
bool field_ops_on_ap_rx(struct pbuf *p);

// Notify link/IP state changes from esp32_nat_router.c
void field_ops_on_eth_link(bool up);
void field_ops_on_bridge_got_upstream_ip(void);

// Start background 1-second stats & fallback DHCP task (Mode A)
void field_ops_start(void);

// Snapshot latest 1-second wired-side statistics for /api/field
void field_ops_get_stats(field_stats_t *out);

#ifdef __cplusplus
}
#endif
