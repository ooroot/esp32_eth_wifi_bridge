/* Field-ops extensions for WT32-ETH01 (GeekOps companion):
 * - Wi-Fi-only delayed fallback DHCP responder (RFC 2131, Option 3 omitted -> no fake gateway)
 * - Wired-side (ETH RX) broadcast / multicast / ARP / top-talker pps monitoring
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/pbuf.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "lwip/ip_addr.h"
#include "field_ops.h"
#include "router_config.h"
#include "wifi_config.h"
#include "mdns_responder.h"

static const char *TAG = "field_ops";
extern bool has_static_ip;

// Global dual-mode & auto-DHCP state
int  op_mode = 0;
bool auto_dhcp_enabled = true;
char *sta_ssid = NULL;
char *sta_passwd = NULL;
bool eth_link_is_up = false;

// Fallback DHCP constants: server 10.254.254.254, client pool 10.254.254.240..253 (primary .253)
static const uint8_t FB_SRV_IP[4]  = {10, 254, 254, 254};
static const uint8_t FB_MASK[4]    = {255, 255, 255, 0};
static const uint32_t FB_LEASE_SEC = 1800; // 30-min lease (T1=15m); upstream DHCP still overrides on reconnect

static struct netif *s_ap_netif = NULL;
static netif_linkoutput_fn s_ap_orig_tx = NULL;
static uint8_t s_ap_mac[6] = {0x02, 0x00, 0x5E, 0x32, 0x01, 0xFE};

static struct netif *s_eth_netif = NULL;
static netif_linkoutput_fn s_eth_orig_tx = NULL;
static uint8_t s_eth_mac[6] = {0x02, 0x47, 0x4F, 0x32, 0x01, 0x01};

/* --- Active Wired-Side Probe State (Loop / DHCP / ARP) --- */
#define PROBE_MAX_TALKERS 16
typedef struct {
    uint8_t mac[6];
    uint8_t ip[4];
    int     count;
} probe_talker_t;

static volatile bool s_lp_active = false;
static uint8_t s_lp_probe_mac[6];
static uint8_t s_lp_nonce[8];
static int64_t s_lp_t0_us = 0;
static volatile int s_lp_echo = 0;
static volatile int s_lp_echo_lat_ms = -1;
static volatile int s_lp_total = 0, s_lp_bcast = 0, s_lp_mcast = 0;
static volatile int s_lp_arp = 0, s_lp_udp = 0, s_lp_dhcp = 0, s_lp_stp = 0;
static probe_talker_t s_lp_talkers[PROBE_MAX_TALKERS];
static volatile int s_lp_ntalkers = 0;

static volatile bool s_dp_active = false;
static uint32_t s_dp_xid = 0;
static field_dhcp_server_t s_dp_srvs[8];
static volatile int s_dp_nsrvs = 0;

static volatile bool s_ap_active = false;
static uint8_t s_ap_target_ip[4];
static uint8_t s_ap_macs[8][6];
static volatile int s_ap_nmacs = 0;

typedef struct {
    uint16_t len;
    uint8_t  data[360];
} eth_raw_tx_t;

static void send_eth_raw_cb(void *arg) {
    eth_raw_tx_t *req = (eth_raw_tx_t *)arg;
    if (!req) return;
    if (s_eth_netif != NULL && s_eth_orig_tx != NULL && req->len >= 14 && req->len <= sizeof(req->data)) {
        struct pbuf *p = pbuf_alloc(PBUF_RAW, req->len, PBUF_RAM);
        if (p) {
            memcpy(p->payload, req->data, req->len);
            s_eth_orig_tx(s_eth_netif, p);
            pbuf_free(p);
        }
    }
    free(req);
}

static bool queue_eth_raw_tx(const uint8_t *frame, uint16_t len) {
    if (s_eth_netif == NULL || s_eth_orig_tx == NULL || !frame || len < 14 || len > 360) return false;
    eth_raw_tx_t *req = (eth_raw_tx_t *)malloc(sizeof(eth_raw_tx_t));
    if (!req) return false;
    req->len = len;
    memcpy(req->data, frame, len);
    if (tcpip_callback(send_eth_raw_cb, req) != ERR_OK) {
        free(req);
        return false;
    }
    return true;
}

void field_ops_set_eth_tx(struct netif *netif, netif_linkoutput_fn orig_linkoutput) {
    s_eth_netif = netif;
    s_eth_orig_tx = orig_linkoutput;
    if (netif && netif->hwaddr_len == 6) {
        memcpy(s_eth_mac, netif->hwaddr, 6);
    }
}


// Upstream DHCP & bridge state
static volatile int64_t s_upstream_dhcp_us = 0;
static volatile int64_t s_eth_up_us = 0;
static volatile bool s_br_has_upstream_ip = false;
static volatile bool s_fallback_dhcp_active = false;
static volatile bool s_fallback_br_ip_active = false;
static volatile bool s_need_revert_dhcpc = false;
static volatile bool s_had_fallback_lease = false;
static volatile bool s_had_upstream_ip = false;
static volatile bool s_need_deauth_sta = false;

// Pending Wi-Fi DHCPDISCOVER table (max 4 concurrent clients)
#define MAX_PENDING_DHCP 4
typedef struct {
    bool     active;
    bool     offered;
    uint32_t xid;
    uint16_t flags;
    uint8_t  chaddr[6];
    uint8_t  offer_ip[4];
    int64_t  discover_us;
} pending_dhcp_t;

static pending_dhcp_t s_pending[MAX_PENDING_DHCP];

// Wired-side 1-second rolling counters
#define MAX_TALKERS 8
typedef struct {
    uint8_t  mac[6];
    uint32_t cnt;
} talker_slot_t;

static volatile uint32_t s_cur_bcast = 0, s_cur_mcast = 0, s_cur_arp = 0, s_cur_rx = 0;
static talker_slot_t s_cur_talkers[MAX_TALKERS];
static field_stats_t s_last_stats;

// Passive wired-side discovery caches (cleared on ETH link change)
typedef struct {
    bool     used;
    uint8_t  prefix[3];
    uint8_t  sample_ip[4];
    uint32_t host_bits[8]; // 256-bit deduplicated host set (.0..255)
    int64_t  last_us;
} subnet_entry_t;

typedef struct {
    bool     used;
    uint16_t vid;
    int64_t  last_us;
} vlan_entry_t;

typedef struct {
    bool     valid;
    char     proto[8];
    char     sys_name[48];
    char     port_id[48];
    char     mgmt_ip[16];
    int64_t  last_us;
} neighbor_cache_t;

static subnet_entry_t   s_subnets[FIELD_MAX_SUBNETS];
static vlan_entry_t     s_vlans[FIELD_MAX_VLANS];
static neighbor_cache_t s_neighbor;

static uint8_t s_storm_streak = 0;

static void clear_passive_caches(void) {
    s_storm_streak = 0;
    memset(s_subnets, 0, sizeof(s_subnets));
    memset(s_vlans, 0, sizeof(s_vlans));
    memset(&s_neighbor, 0, sizeof(s_neighbor));
}

static void copy_sanitized_ascii(char *dst, size_t dst_sz, const uint8_t *src, size_t len) {
    if (!dst || dst_sz == 0) return;
    size_t out = 0;
    for (size_t i = 0; i < len && out + 1 < dst_sz; i++) {
        uint8_t c = src[i];
        if (c == 0) break;
        if (c >= 0x20 && c <= 0x7E) {
            if (c == '"' || c == '\\') c = '_';
            dst[out++] = (char)c;
        }
    }
    dst[out] = '\0';
}

static void record_vlan_id(uint16_t vid, int64_t now) {
    if (vid == 0 || vid >= 4095) return;
    int empty = -1;
    for (int i = 0; i < FIELD_MAX_VLANS; i++) {
        if (s_vlans[i].used && s_vlans[i].vid == vid) {
            s_vlans[i].last_us = now;
            return;
        }
        if (empty < 0 && !s_vlans[i].used) empty = i;
    }
    if (empty >= 0) {
        s_vlans[empty].used = true;
        s_vlans[empty].vid = vid;
        s_vlans[empty].last_us = now;
    }
}

static void record_wired_ip(const uint8_t ip[4], int64_t now) {
    bool is_priv = (ip[0] == 10)
                || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31)
                || (ip[0] == 192 && ip[1] == 168);
    if (!is_priv) return; // ignore public WAN return traffic / multicast / loopback
    if (ip[0] == 10 && ip[1] == 254 && ip[2] == 254) return; // our fallback subnet

    int slot = -1;
    int oldest = 0;
    for (int i = 0; i < FIELD_MAX_SUBNETS; i++) {
        if (s_subnets[i].used &&
            s_subnets[i].prefix[0] == ip[0] &&
            s_subnets[i].prefix[1] == ip[1] &&
            s_subnets[i].prefix[2] == ip[2]) {
            slot = i;
            break;
        }
        if (slot < 0 && !s_subnets[i].used) slot = i;
        if (s_subnets[i].last_us < s_subnets[oldest].last_us) oldest = i;
    }
    if (slot < 0) {
        slot = oldest;
        memset(&s_subnets[slot], 0, sizeof(s_subnets[slot]));
    }
    if (!s_subnets[slot].used) {
        s_subnets[slot].used = true;
        s_subnets[slot].prefix[0] = ip[0];
        s_subnets[slot].prefix[1] = ip[1];
        s_subnets[slot].prefix[2] = ip[2];
        memset(s_subnets[slot].host_bits, 0, sizeof(s_subnets[slot].host_bits));
    }
    s_subnets[slot].host_bits[ip[3] >> 5] |= (1U << (ip[3] & 31));
    memcpy(s_subnets[slot].sample_ip, ip, 4);
    s_subnets[slot].last_us = now;
}

static uint16_t count_subnet_hosts(const uint32_t bits[8]) {
    uint16_t total = 0;
    for (int i = 0; i < 8; i++) {
        total += (uint16_t)__builtin_popcount(bits[i]);
    }
    return total;
}

static void parse_lldp_frame(const uint8_t *buf, uint16_t len, uint16_t off, int64_t now) {
    char sys_name[48] = "";
    char port_id[48] = "";
    char port_desc[48] = "";
    char mgmt_ip[16] = "";

    uint16_t pos = off;
    while (pos + 2 <= len) {
        uint16_t tl = (uint16_t)((buf[pos] << 8) | buf[pos + 1]);
        uint8_t tlv_type = (uint8_t)(tl >> 9);
        uint16_t tlv_len = (uint16_t)(tl & 0x01FF);
        pos += 2;
        if (tlv_type == 0) break; // End of LLDPDU
        if (pos + tlv_len > len) break;

        const uint8_t *v = buf + pos;
        if (tlv_type == 2 && tlv_len >= 2) { // Port ID
            uint8_t sub = v[0];
            if (sub == 3 && tlv_len == 7) {
                snprintf(port_id, sizeof(port_id), "%02X:%02X:%02X:%02X:%02X:%02X",
                         v[1], v[2], v[3], v[4], v[5], v[6]);
            } else {
                copy_sanitized_ascii(port_id, sizeof(port_id), v + 1, tlv_len - 1);
            }
        } else if (tlv_type == 4 && tlv_len >= 1) { // Port Description
            copy_sanitized_ascii(port_desc, sizeof(port_desc), v, tlv_len);
        } else if (tlv_type == 5 && tlv_len >= 1) { // System Name
            copy_sanitized_ascii(sys_name, sizeof(sys_name), v, tlv_len);
        } else if (tlv_type == 8 && tlv_len >= 6) { // Management Address
            uint8_t addr_len = v[0];
            uint8_t addr_sub = v[1];
            if (addr_sub == 1 && addr_len == 5 && tlv_len >= 6 && mgmt_ip[0] == '\0') {
                snprintf(mgmt_ip, sizeof(mgmt_ip), "%u.%u.%u.%u", v[2], v[3], v[4], v[5]);
            }
        }
        pos += tlv_len;
    }

    if (sys_name[0] || port_id[0] || port_desc[0]) {
        strlcpy(s_neighbor.proto, "LLDP", sizeof(s_neighbor.proto));
        strlcpy(s_neighbor.sys_name, sys_name[0] ? sys_name : "Switch", sizeof(s_neighbor.sys_name));
        strlcpy(s_neighbor.port_id, port_id[0] ? port_id : port_desc, sizeof(s_neighbor.port_id));
        strlcpy(s_neighbor.mgmt_ip, mgmt_ip, sizeof(s_neighbor.mgmt_ip));
        s_neighbor.last_us = now;
        s_neighbor.valid = true;
    }
}

static void parse_cdp_frame(const uint8_t *buf, uint16_t len, uint16_t off, int64_t now) {
    // LLC/SNAP (8B): AA AA 03 00 00 0C 20 00 + CDP hdr (4B)
    if (len < off + 12) return;
    static const uint8_t cdp_snap[8] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x0C, 0x20, 0x00};
    if (memcmp(buf + off, cdp_snap, 8) != 0) return;

    char sys_name[48] = "";
    char port_id[48] = "";
    char mgmt_ip[16] = "";

    uint16_t pos = off + 12;
    while (pos + 4 <= len) {
        uint16_t tlv_type = (uint16_t)((buf[pos] << 8) | buf[pos + 1]);
        uint16_t tlv_len  = (uint16_t)((buf[pos + 2] << 8) | buf[pos + 3]);
        if (tlv_len < 4 || pos + tlv_len > len) break;
        const uint8_t *v = buf + pos + 4;
        uint16_t vlen = tlv_len - 4;

        if (tlv_type == 0x0001 && vlen > 0) { // Device ID
            copy_sanitized_ascii(sys_name, sizeof(sys_name), v, vlen);
        } else if (tlv_type == 0x0003 && vlen > 0) { // Port ID
            copy_sanitized_ascii(port_id, sizeof(port_id), v, vlen);
        } else if (tlv_type == 0x0002 && vlen >= 13 && mgmt_ip[0] == '\0') { // Addresses
            // num_addrs(4) + proto_type(1)=1 + proto_len(1)=1 + proto(1)=0xCC + addr_len(2)=4 + ipv4(4)
            if (v[4] == 1 && v[5] == 1 && v[6] == 0xCC && v[7] == 0 && v[8] == 4) {
                snprintf(mgmt_ip, sizeof(mgmt_ip), "%u.%u.%u.%u", v[9], v[10], v[11], v[12]);
            }
        }
        pos += tlv_len;
    }

    if (sys_name[0] || port_id[0]) {
        strlcpy(s_neighbor.proto, "CDP", sizeof(s_neighbor.proto));
        strlcpy(s_neighbor.sys_name, sys_name[0] ? sys_name : "Switch", sizeof(s_neighbor.sys_name));
        strlcpy(s_neighbor.port_id, port_id, sizeof(s_neighbor.port_id));
        strlcpy(s_neighbor.mgmt_ip, mgmt_ip, sizeof(s_neighbor.mgmt_ip));
        s_neighbor.last_us = now;
        s_neighbor.valid = true;
    }
}

static inline uint16_t rd16(const uint8_t *b) {
    return (uint16_t)((b[0] << 8) | b[1]);
}

static inline uint32_t rd32(const uint8_t *b) {
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

static uint16_t ipv4_checksum(const uint8_t *hdr, int len) {
    uint32_t sum = 0;
    for (int i = 0; i < len; i += 2) {
        sum += (uint32_t)((hdr[i] << 8) | hdr[i + 1]);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return (uint16_t)(~sum);
}

static uint16_t udp_ipv4_checksum(const uint8_t src_ip[4], const uint8_t dst_ip[4],
                                  const uint8_t *udp, uint16_t udp_len) {
    uint32_t sum = 0;
    sum += (uint32_t)((src_ip[0] << 8) | src_ip[1]) + (uint32_t)((src_ip[2] << 8) | src_ip[3]);
    sum += (uint32_t)((dst_ip[0] << 8) | dst_ip[1]) + (uint32_t)((dst_ip[2] << 8) | dst_ip[3]);
    sum += 17; // UDP protocol
    sum += udp_len;
    for (int i = 0; i + 1 < udp_len; i += 2) {
        sum += (uint32_t)((udp[i] << 8) | udp[i + 1]);
    }
    if (udp_len & 1) {
        sum += (uint32_t)(udp[udp_len - 1] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    uint16_t res = (uint16_t)(~sum);
    return res == 0 ? 0xFFFF : res;
}

static void pick_client_ip(const uint8_t mac[6], uint8_t out_ip[4]) {
    out_ip[0] = 10;
    out_ip[1] = 254;
    out_ip[2] = 254;
    // Prefer .253 for first client, else hash into .240..252
    int slot = 0;
    for (int i = 0; i < MAX_PENDING_DHCP; i++) {
        if (s_pending[i].active && memcmp(s_pending[i].chaddr, mac, 6) == 0) {
            slot = i;
            break;
        }
    }
    if (slot == 0) {
        out_ip[3] = 253;
    } else {
        out_ip[3] = (uint8_t)(240 + (mac[5] % 13));
    }
}

typedef struct {
    uint8_t  msg_type; // 2 = OFFER, 5 = ACK
    uint32_t xid;
    uint16_t flags;
    uint8_t  chaddr[6];
    uint8_t  ciaddr[4];
    uint8_t  yiaddr[4];
} dhcp_tx_req_t;

// Runs strictly on lwIP tcpip_thread — injects directly to Wi-Fi AP TX, NEVER to ETH!
static void send_wifi_dhcp_cb(void *arg) {
    dhcp_tx_req_t *req = (dhcp_tx_req_t *)arg;
    if (!req) return;
    if (s_ap_netif == NULL || s_ap_orig_tx == NULL) {
        free(req);
        return;
    }

    // Ethernet(14) + IPv4(20) + UDP(8) + BOOTP(240) + Options(32) = 314 bytes
    const uint16_t dhcp_payload_len = 240 + 32;
    const uint16_t udp_len = 8 + dhcp_payload_len;
    const uint16_t ip_len = 20 + udp_len;
    const uint16_t total_len = 14 + ip_len;

    struct pbuf *p = pbuf_alloc(PBUF_RAW, total_len, PBUF_RAM);
    if (!p) {
        free(req);
        return;
    }
    uint8_t *pkt = (uint8_t *)p->payload;
    memset(pkt, 0, total_len);

    // 1. Ethernet header (14B)
    bool bcast = (req->flags & 0x8000) != 0;
    if (bcast) {
        memset(pkt, 0xFF, 6);
    } else {
        memcpy(pkt, req->chaddr, 6);
    }
    memcpy(pkt + 6, s_ap_mac, 6);
    pkt[12] = 0x08;
    pkt[13] = 0x00; // IPv4

    // 2. IPv4 header (20B)
    uint8_t *ip = pkt + 14;
    ip[0] = 0x45;
    ip[2] = (uint8_t)(ip_len >> 8);
    ip[3] = (uint8_t)(ip_len & 0xFF);
    ip[4] = (uint8_t)(req->xid >> 8);
    ip[5] = (uint8_t)(req->xid & 0xFF);
    ip[8] = 64;   // TTL
    ip[9] = 17;   // UDP
    memcpy(ip + 12, FB_SRV_IP, 4);
    if (bcast) {
        memset(ip + 16, 0xFF, 4);
    } else {
        memcpy(ip + 16, req->yiaddr, 4);
    }
    uint16_t csum = ipv4_checksum(ip, 20);
    ip[10] = (uint8_t)(csum >> 8);
    ip[11] = (uint8_t)(csum & 0xFF);

    // 3. UDP header (8B): src=67, dst=68, checksum=0 (valid in IPv4)
    uint8_t *udp = ip + 20;
    udp[0] = 0; udp[1] = 67;
    udp[2] = 0; udp[3] = 68;
    udp[4] = (uint8_t)(udp_len >> 8);
    udp[5] = (uint8_t)(udp_len & 0xFF);
    udp[6] = 0; udp[7] = 0;

    // 4. BOOTP / DHCP payload (240B + options)
    uint8_t *d = udp + 8;
    d[0] = 2; // BOOTREPLY
    d[1] = 1; // Ethernet
    d[2] = 6; // MAC len
    d[4] = (uint8_t)(req->xid >> 24);
    d[5] = (uint8_t)(req->xid >> 16);
    d[6] = (uint8_t)(req->xid >> 8);
    d[7] = (uint8_t)(req->xid & 0xFF);
    d[10] = (uint8_t)(req->flags >> 8);
    d[11] = (uint8_t)(req->flags & 0xFF);
    memcpy(d + 12, req->ciaddr, 4);  // ciaddr (RFC 2131 Table 3)
    memcpy(d + 16, req->yiaddr, 4);  // yiaddr
    memcpy(d + 20, FB_SRV_IP, 4);    // siaddr
    memcpy(d + 28, req->chaddr, 6);  // chaddr

    // Magic cookie
    d[236] = 99; d[237] = 130; d[238] = 83; d[239] = 99;

    // Options — intentionally OMIT Option 3 (Router/Gateway) so phone has NO fake gateway!
    uint8_t *opt = d + 240;
    int pos = 0;
    // Option 53: DHCP Message Type
    opt[pos++] = 53; opt[pos++] = 1; opt[pos++] = req->msg_type;
    // Option 54: Server Identifier
    opt[pos++] = 54; opt[pos++] = 4;
    memcpy(opt + pos, FB_SRV_IP, 4); pos += 4;
    // Option 51: IP Address Lease Time (FB_LEASE_SEC)
    opt[pos++] = 51; opt[pos++] = 4;
    opt[pos++] = (uint8_t)(FB_LEASE_SEC >> 24);
    opt[pos++] = (uint8_t)(FB_LEASE_SEC >> 16);
    opt[pos++] = (uint8_t)(FB_LEASE_SEC >> 8);
    opt[pos++] = (uint8_t)(FB_LEASE_SEC & 0xFF);
    // Option 1: Subnet Mask
    opt[pos++] = 1; opt[pos++] = 4;
    memcpy(opt + pos, FB_MASK, 4); pos += 4;
    // End
    opt[pos++] = 255;

    // Compute valid RFC 768 UDP checksum (required by strict DHCP clients)
    uint16_t ucsum = udp_ipv4_checksum(ip + 12, ip + 16, udp, udp_len);
    udp[6] = (uint8_t)(ucsum >> 8);
    udp[7] = (uint8_t)(ucsum & 0xFF);

    // Send ONLY out Wi-Fi AP interface — physically cannot leak to ETH!
    s_ap_orig_tx(s_ap_netif, p);
    pbuf_free(p);

    ESP_LOGI(TAG, "Wi-Fi fallback DHCP %s -> %u.%u.%u.%u (no gateway, lease %lus)",
             req->msg_type == 2 ? "OFFER" : "ACK",
             req->yiaddr[0], req->yiaddr[1], req->yiaddr[2], req->yiaddr[3],
             (unsigned long)FB_LEASE_SEC);
    free(req);
}

static void queue_wifi_dhcp_reply(uint8_t msg_type, uint32_t xid, uint16_t flags,
                                  const uint8_t chaddr[6], const uint8_t ciaddr[4],
                                  const uint8_t yiaddr[4]) {
    dhcp_tx_req_t *req = (dhcp_tx_req_t *)malloc(sizeof(dhcp_tx_req_t));
    if (!req) return;
    req->msg_type = msg_type;
    req->xid = xid;
    req->flags = flags;
    memcpy(req->chaddr, chaddr, 6);
    if (ciaddr) memcpy(req->ciaddr, ciaddr, 4);
    else memset(req->ciaddr, 0, 4);
    memcpy(req->yiaddr, yiaddr, 4);
    if (tcpip_callback(send_wifi_dhcp_cb, req) != ERR_OK) {
        free(req);
    }
}

void field_ops_set_ap_tx(struct netif *netif, netif_linkoutput_fn orig_linkoutput) {
    s_ap_netif = netif;
    s_ap_orig_tx = orig_linkoutput;
    if (netif && netif->hwaddr_len == 6) {
        memcpy(s_ap_mac, netif->hwaddr, 6);
    }
}

void field_ops_on_eth_link(bool up) {
    eth_link_is_up = up;
    clear_passive_caches();
    if (up) {
        s_eth_up_us = esp_timer_get_time();
        s_upstream_dhcp_us = 0;
        if (s_fallback_br_ip_active) {
            s_need_revert_dhcpc = true;
        }
    } else {
        s_br_has_upstream_ip = false;
        s_upstream_dhcp_us = 0;
    }
}

void field_ops_on_bridge_got_upstream_ip(void) {
    if (!s_fallback_br_ip_active) {
        s_br_has_upstream_ip = true;
        s_had_upstream_ip = true;
        s_upstream_dhcp_us = esp_timer_get_time();
        s_fallback_dhcp_active = false;
        if (s_had_fallback_lease) {
            s_had_fallback_lease = false;
            s_need_deauth_sta = true;
        }
    }
}

// Fast ETH RX hook (runs on lwIP/ETH RX path)
void field_ops_on_eth_rx(struct pbuf *p) {
    if (!p || p->tot_len < 14) return;
    s_cur_rx++;

    uint8_t hdr_buf[64];
    const uint8_t *hdr;
    uint16_t avail = p->len;
    if (avail >= 50) {
        hdr = (const uint8_t *)p->payload;
    } else {
        uint16_t cp = p->tot_len < sizeof(hdr_buf) ? p->tot_len : sizeof(hdr_buf);
        pbuf_copy_partial(p, hdr_buf, cp, 0);
        hdr = hdr_buf;
        avail = cp;
    }

    const uint8_t *dst = hdr;
    const uint8_t *src = hdr + 6;
    uint16_t off = 12;
    uint16_t ethertype = rd16(hdr + off);
    off += 2;

    int64_t now = 0;

    // Strip 802.1Q / QinQ VLAN tags and record VLAN IDs
    while ((ethertype == 0x8100 || ethertype == 0x88A8) && avail >= off + 4) {
        if (now == 0) now = esp_timer_get_time();
        uint16_t vid = rd16(hdr + off) & 0x0FFF;
        record_vlan_id(vid, now);
        ethertype = rd16(hdr + off + 2);
        off += 4;
    }

    /* Active Loopback Probe Hook */
    if (s_lp_active) {
        if (ethertype == 0x9000 && avail >= off + 20 &&
            memcmp(hdr + off, "GEEKOPS_LOOP", 12) == 0 &&
            memcmp(hdr + off + 12, s_lp_nonce, 8) == 0) {
            s_lp_echo++;
            if (s_lp_echo_lat_ms < 0) {
                s_lp_echo_lat_ms = (int)((esp_timer_get_time() - s_lp_t0_us) / 1000LL);
            }
            return;
        }
        if (memcmp(src, s_lp_probe_mac, 6) != 0) {
            bool lp_bcast = (dst[0] == 0xFF && dst[1] == 0xFF && dst[2] == 0xFF &&
                             dst[3] == 0xFF && dst[4] == 0xFF && dst[5] == 0xFF);
            bool lp_mcast = (!lp_bcast && (dst[0] & 1));
            if (lp_bcast || lp_mcast) {
                s_lp_total++;
                if (lp_bcast) s_lp_bcast++; else s_lp_mcast++;
                uint8_t sip[4] = {0, 0, 0, 0};
                if (ethertype == 0x0806 && avail >= off + 28) {
                    s_lp_arp++;
                    memcpy(sip, hdr + off + 14, 4);
                } else if (ethertype == 0x0800 && avail >= off + 20) {
                    uint8_t ihl = (uint8_t)((hdr[off] & 0x0F) * 4);
                    memcpy(sip, hdr + off + 12, 4);
                    if (ihl >= 20 && hdr[off + 9] == 17 && avail >= off + ihl + 8) {
                        s_lp_udp++;
                        uint16_t sp = rd16(hdr + off + ihl);
                        uint16_t dp = rd16(hdr + off + ihl + 2);
                        if (sp == 67 || sp == 68 || dp == 67 || dp == 68) s_lp_dhcp++;
                    }
                } else if (dst[0] == 0x01 && dst[1] == 0x80 && dst[2] == 0xC2 &&
                           dst[3] == 0x00 && dst[4] == 0x00 && dst[5] == 0x00) {
                    s_lp_stp++;
                }
                int found = -1;
                int nt = s_lp_ntalkers;
                for (int i = 0; i < nt; i++) {
                    if (memcmp(s_lp_talkers[i].mac, src, 6) == 0) { found = i; break; }
                }
                if (found >= 0) {
                    s_lp_talkers[found].count++;
                    if ((sip[0] | sip[1] | sip[2] | sip[3]) != 0 &&
                        (s_lp_talkers[found].ip[0] | s_lp_talkers[found].ip[1] |
                         s_lp_talkers[found].ip[2] | s_lp_talkers[found].ip[3]) == 0) {
                        memcpy(s_lp_talkers[found].ip, sip, 4);
                    }
                } else if (nt < PROBE_MAX_TALKERS) {
                    memcpy(s_lp_talkers[nt].mac, src, 6);
                    memcpy(s_lp_talkers[nt].ip, sip, 4);
                    s_lp_talkers[nt].count = 1;
                    s_lp_ntalkers = nt + 1;
                }
            }
        }
    }

    /* Active ARP Probe Hook */
    if (s_ap_active && ethertype == 0x0806 && avail >= off + 28) {
        if (rd16(hdr + off + 6) == 2 && memcmp(hdr + off + 14, s_ap_target_ip, 4) == 0) {
            const uint8_t *smac = hdr + off + 8;
            bool dup = false;
            int nm = s_ap_nmacs;
            for (int i = 0; i < nm; i++) {
                if (memcmp(s_ap_macs[i], smac, 6) == 0) { dup = true; break; }
            }
            if (!dup && nm < 8) {
                memcpy(s_ap_macs[nm], smac, 6);
                s_ap_nmacs = nm + 1;
            }
        }
    }

    /* Active DHCP Probe Hook */
    if (s_dp_active && ethertype == 0x0800 && p->tot_len >= off + 20 + 8 + 244) {
        uint8_t ihl = (uint8_t)((hdr[off] & 0x0F) * 4);
        if (ihl >= 20 && hdr[off + 9] == 17 && p->tot_len >= off + ihl + 8 + 244) {
            uint16_t sp = rd16(hdr + off + ihl);
            uint16_t dp = rd16(hdr + off + ihl + 2);
            if (sp == 67 && dp == 68 && memcmp(src, s_eth_mac, 6) != 0) {
                uint8_t dbuf[576];
                uint16_t bo_off = off + ihl + 8;
                uint16_t dlen = p->tot_len - bo_off;
                if (dlen > sizeof(dbuf)) dlen = sizeof(dbuf);
                pbuf_copy_partial(p, dbuf, dlen, bo_off);
                if (dlen >= 244 && dbuf[0] == 2 && rd32(dbuf + 4) == s_dp_xid &&
                    dbuf[236] == 99 && dbuf[237] == 130 && dbuf[238] == 83 && dbuf[239] == 99) {
                    field_dhcp_server_t rec;
                    memset(&rec, 0, sizeof(rec));
                    memcpy(rec.server_ip, hdr + off + 12, 4);
                    memcpy(rec.mac, src, 6);
                    memcpy(rec.offered_ip, dbuf + 16, 4);
                    int mtype = 0;
                    uint16_t pos = 240;
                    while (pos < dlen) {
                        uint8_t opt = dbuf[pos++];
                        if (opt == 0) continue;
                        if (opt == 255 || pos >= dlen) break;
                        uint8_t olen = dbuf[pos++];
                        if (pos + olen > dlen) break;
                        if (opt == 53 && olen >= 1) mtype = dbuf[pos];
                        else if (opt == 54 && olen == 4) memcpy(rec.server_ip, dbuf + pos, 4);
                        else if (opt == 1 && olen == 4) memcpy(rec.mask, dbuf + pos, 4);
                        else if (opt == 3 && olen >= 4) memcpy(rec.router, dbuf + pos, 4);
                        else if (opt == 6 && olen >= 4) memcpy(rec.dns, dbuf + pos, 4);
                        else if (opt == 51 && olen == 4) rec.lease_sec = rd32(dbuf + pos);
                        pos += olen;
                    }
                    if (mtype == 0 || mtype == 2) {
                        bool dup = false;
                        int ns = s_dp_nsrvs;
                        for (int i = 0; i < ns; i++) {
                            if (memcmp(s_dp_srvs[i].server_ip, rec.server_ip, 4) == 0 &&
                                memcmp(s_dp_srvs[i].mac, rec.mac, 6) == 0) {
                                dup = true; break;
                            }
                        }
                        if (!dup && ns < 8) {
                            s_dp_srvs[ns] = rec;
                            s_dp_nsrvs = ns + 1;
                        }
                    }
                }
            }
        }
    }



    bool is_bcast = (dst[0] == 0xFF && dst[1] == 0xFF && dst[2] == 0xFF &&
                     dst[3] == 0xFF && dst[4] == 0xFF && dst[5] == 0xFF);
    if (is_bcast) {
        s_cur_bcast++;
        if (ethertype == 0x0806) s_cur_arp++;
        // Track top broadcast talker MAC (8-slot table)
        int empty = -1;
        for (int i = 0; i < MAX_TALKERS; i++) {
            if (s_cur_talkers[i].cnt > 0 && memcmp(s_cur_talkers[i].mac, src, 6) == 0) {
                s_cur_talkers[i].cnt++;
                empty = -2;
                break;
            }
            if (empty == -1 && s_cur_talkers[i].cnt == 0) empty = i;
        }
        if (empty >= 0) {
            memcpy(s_cur_talkers[empty].mac, src, 6);
            s_cur_talkers[empty].cnt = 1;
        }
    } else if (dst[0] & 1) {
        s_cur_mcast++;
    }

    // Passive ARP sender IP sniffing (zero TX)
    if (ethertype == 0x0806 && avail >= off + 28) {
        if (now == 0) now = esp_timer_get_time();
        record_wired_ip(hdr + off + 14, now);
        return;
    }

    // Passive IPv4 source IP sniffing + upstream DHCP detection
    if (ethertype == 0x0800 && avail >= off + 20) {
        if (now == 0) now = esp_timer_get_time();
        record_wired_ip(hdr + off + 12, now);
        uint8_t ihl = (hdr[off] & 0x0F) * 4;
        if (ihl >= 20 && hdr[off + 9] == 17 && avail >= off + ihl + 8) {
            uint16_t sport = rd16(hdr + off + ihl);
            uint16_t dport = rd16(hdr + off + ihl + 2);
            if (sport == 67 && dport == 68) {
                s_upstream_dhcp_us = now;
                if (s_fallback_br_ip_active) {
                    s_need_revert_dhcpc = true;
                }
            }
        }
        return;
    }

    // Passive LLDP (0x88CC) & CDP (01:00:0C:CC:CC:CC) switch neighbor discovery
    bool is_cdp_dst = (dst[0] == 0x01 && dst[1] == 0x00 && dst[2] == 0x0C &&
                       dst[3] == 0xCC && dst[4] == 0xCC && dst[5] == 0xCC);
    if (ethertype == 0x88CC || (is_cdp_dst && ethertype <= 1500)) {
        uint8_t frame_buf[512];
        uint16_t cp = p->tot_len < sizeof(frame_buf) ? p->tot_len : sizeof(frame_buf);
        pbuf_copy_partial(p, frame_buf, cp, 0);
        if (now == 0) now = esp_timer_get_time();
        if (ethertype == 0x88CC) {
            parse_lldp_frame(frame_buf, cp, off, now);
        } else {
            parse_cdp_frame(frame_buf, cp, off, now);
        }
    }
}

// AP RX hook: sniff Wi-Fi phone DHCPDISCOVER / DHCPREQUEST
bool field_ops_on_ap_rx(struct pbuf *p) {
    if (op_mode != 0 || !auto_dhcp_enabled || dhcps_enabled) return false;
    if (!p || p->tot_len < 14 + 20 + 8 + 244) return false;

    uint8_t buf[360];
    uint16_t cp = p->tot_len < sizeof(buf) ? p->tot_len : sizeof(buf);
    pbuf_copy_partial(p, buf, cp, 0);

    if (rd16(buf + 12) != 0x0800) return false;
    uint8_t ihl = (buf[14] & 0x0F) * 4;
    if (ihl < 20 || buf[14 + 9] != 17) return false;
    int udp_off = 14 + ihl;
    if (cp < udp_off + 8 + 244) return false;
    uint16_t sport = rd16(buf + udp_off);
    uint16_t dport = rd16(buf + udp_off + 2);
    if (sport != 68 || dport != 67) return false;

    const uint8_t *d = buf + udp_off + 8;
    if (d[0] != 1) return false; // BOOTREQUEST only
    if (d[236] != 99 || d[237] != 130 || d[238] != 83 || d[239] != 99) return false;

    uint32_t xid = rd32(d + 4);
    uint16_t flags = rd16(d + 10);
    const uint8_t *ciaddr = d + 12;
    const uint8_t *chaddr = d + 28;

    // Parse DHCP options
    uint8_t msg_type = 0;
    uint8_t req_ip[4] = {0};
    uint8_t srv_id[4] = {0};
    bool has_req_ip = false, has_srv_id = false;
    int opt_end = cp - (udp_off + 8);
    int pos = 240;
    while (pos < opt_end) {
        uint8_t code = d[pos++];
        if (code == 0) continue;
        if (code == 255) break;
        if (pos >= opt_end) break;
        uint8_t olen = d[pos++];
        if (pos + olen > opt_end) break;
        if (code == 53 && olen >= 1) msg_type = d[pos];
        else if (code == 50 && olen == 4) { memcpy(req_ip, d + pos, 4); has_req_ip = true; }
        else if (code == 54 && olen == 4) { memcpy(srv_id, d + pos, 4); has_srv_id = true; }
        pos += olen;
    }

    int64_t now = esp_timer_get_time();
    bool upstream_fresh = (s_upstream_dhcp_us > 0 && (now - s_upstream_dhcp_us) < 15000000LL) || s_br_has_upstream_ip;

    if (msg_type == 1) { // DHCPDISCOVER
        int slot = -1;
        bool existing = false;
        for (int i = 0; i < MAX_PENDING_DHCP; i++) {
            if (s_pending[i].active && memcmp(s_pending[i].chaddr, chaddr, 6) == 0) {
                slot = i;
                existing = true;
                break;
            }
            if (slot == -1 && !s_pending[i].active) slot = i;
        }
        if (slot < 0) slot = 0;
        if (!existing || (now - s_pending[slot].discover_us) > 15000000LL) {
            s_pending[slot].discover_us = now;
            s_pending[slot].offered = false;
        }
        s_pending[slot].active = true;
        s_pending[slot].xid = xid;
        s_pending[slot].flags = flags;
        memcpy(s_pending[slot].chaddr, chaddr, 6);
        pick_client_ip(chaddr, s_pending[slot].offer_ip);
        // If this is a retry (>= 1.0s after first DISCOVER) and still no upstream DHCP, reply immediately
        if (!upstream_fresh && (now - s_pending[slot].discover_us) >= 1000000LL) {
            s_pending[slot].offered = true;
            s_fallback_dhcp_active = true;
            s_had_fallback_lease = true;
            queue_wifi_dhcp_reply(2, xid, flags, chaddr, NULL, s_pending[slot].offer_ip);
        }
        return false; // Always forward DISCOVER to ETH first so real router can reply
    }

    if (msg_type == 3) { // DHCPREQUEST
        bool ciaddr_ours = (ciaddr[0] == 10 && ciaddr[1] == 254 && ciaddr[2] == 254 &&
                            ciaddr[3] >= 240 && ciaddr[3] <= 253);
        bool req_ip_ours = (has_req_ip &&
                            req_ip[0] == 10 && req_ip[1] == 254 && req_ip[2] == 254 &&
                            req_ip[3] >= 240 && req_ip[3] <= 253);
        bool targets_us = (has_srv_id && memcmp(srv_id, FB_SRV_IP, 4) == 0);
        // RFC 2131 §4.3.2: INIT-REBOOT uses Option 50 (req_ip); RENEWING/REBINDING uses header ciaddr
        bool renew_our_ip = (!has_srv_id && !upstream_fresh && (req_ip_ours || ciaddr_ours));
        if (targets_us || renew_our_ip) {
            uint8_t ip_out[4];
            if (req_ip_ours) memcpy(ip_out, req_ip, 4);
            else if (ciaddr_ours) memcpy(ip_out, ciaddr, 4);
            else if (has_req_ip) memcpy(ip_out, req_ip, 4);
            else pick_client_ip(chaddr, ip_out);
            s_fallback_dhcp_active = true;
            s_had_fallback_lease = true;
            queue_wifi_dhcp_reply(5, xid, flags, chaddr, ciaddr, ip_out);
            return true; // Consume locally; do not spam ETH with request for virtual server
        }
    }

    return false;
}

static void field_ops_task(void *arg) {
    int sub_tick = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(250));
        int64_t now = esp_timer_get_time();
        sub_tick++;

        // 1. Snapshot 1-second wired-side stats every 4 ticks (1000ms)
        if (sub_tick >= 4) {
        sub_tick = 0;
        uint32_t b = s_cur_bcast; s_cur_bcast = 0;
        uint32_t m = s_cur_mcast; s_cur_mcast = 0;
        uint32_t a = s_cur_arp;   s_cur_arp = 0;
        uint32_t r = s_cur_rx;    s_cur_rx = 0;

        uint32_t best_cnt = 0;
        uint8_t best_mac[6] = {0};
        for (int i = 0; i < MAX_TALKERS; i++) {
            if (s_cur_talkers[i].cnt > best_cnt) {
                best_cnt = s_cur_talkers[i].cnt;
                memcpy(best_mac, s_cur_talkers[i].mac, 6);
            }
            s_cur_talkers[i].cnt = 0;
        }

        s_last_stats.bcast_pps = b;
        s_last_stats.mcast_pps = m;
        s_last_stats.arp_pps = a;
        s_last_stats.rx_pps = r;
        memcpy(s_last_stats.top_mac, best_mac, 6);
        s_last_stats.top_pps = best_cnt;
        if (b >= 400 || a >= 250) {
            if (s_storm_streak < 10) s_storm_streak++;
        } else {
            s_storm_streak = 0;
        }
        s_last_stats.storm_alert = (s_storm_streak >= 3);
        s_last_stats.upstream_dhcp_seen = (s_upstream_dhcp_us > 0 && (now - s_upstream_dhcp_us) < 60000000LL) || s_br_has_upstream_ip;
        s_last_stats.fallback_dhcp_active = s_fallback_dhcp_active;
        s_last_stats.fallback_br_ip_active = s_fallback_br_ip_active;

        // Snapshot active subnets (180s TTL)
        uint8_t scnt = 0;
        for (int i = 0; i < FIELD_MAX_SUBNETS; i++) {
            if (!s_subnets[i].used) continue;
            if ((now - s_subnets[i].last_us) > 180000000LL) {
                s_subnets[i].used = false;
                continue;
            }
            memcpy(s_last_stats.subnets[scnt].prefix, s_subnets[i].prefix, 3);
            memcpy(s_last_stats.subnets[scnt].sample_ip, s_subnets[i].sample_ip, 4);
            s_last_stats.subnets[scnt].host_count = count_subnet_hosts(s_subnets[i].host_bits);
            scnt++;
        }
        s_last_stats.subnet_count = scnt;

        // Snapshot VLAN IDs (180s TTL)
        uint8_t vcnt = 0;
        for (int i = 0; i < FIELD_MAX_VLANS; i++) {
            if (!s_vlans[i].used) continue;
            if ((now - s_vlans[i].last_us) > 180000000LL) {
                s_vlans[i].used = false;
                continue;
            }
            s_last_stats.vlans[vcnt++] = s_vlans[i].vid;
        }
        s_last_stats.vlan_count = vcnt;

        // Snapshot LLDP/CDP neighbor (300s TTL)
        if (s_neighbor.valid && (now - s_neighbor.last_us) <= 300000000LL) {
            s_last_stats.neighbor.valid = true;
            strlcpy(s_last_stats.neighbor.proto, s_neighbor.proto, sizeof(s_last_stats.neighbor.proto));
            strlcpy(s_last_stats.neighbor.sys_name, s_neighbor.sys_name, sizeof(s_last_stats.neighbor.sys_name));
            strlcpy(s_last_stats.neighbor.port_id, s_neighbor.port_id, sizeof(s_last_stats.neighbor.port_id));
            strlcpy(s_last_stats.neighbor.mgmt_ip, s_neighbor.mgmt_ip, sizeof(s_last_stats.neighbor.mgmt_ip));
            s_last_stats.neighbor.age_sec = (uint32_t)((now - s_neighbor.last_us) / 1000000LL);
        } else {
            s_last_stats.neighbor.valid = false;
        }
        }

        if (op_mode != 0 || !auto_dhcp_enabled || dhcps_enabled) continue;

        bool upstream_fresh = (s_upstream_dhcp_us > 0 && (now - s_upstream_dhcp_us) < 15000000LL) || s_br_has_upstream_ip;

        // 1b. Kick stale Wi-Fi STA leases once after subnet transition (fallback <-> upstream)
        if (s_need_deauth_sta) {
            s_need_deauth_sta = false;
            ESP_LOGI(TAG, "Subnet changed; deauthing Wi-Fi STAs so phone auto-reacquires new IP");
            esp_wifi_deauth_sta(0);
        }

        // 2. Revert fallback bridge IP to DHCP client if upstream DHCP appeared or ETH re-linked
        if (s_need_revert_dhcpc && br_netif) {
            s_need_revert_dhcpc = false;
            if (s_fallback_br_ip_active) {
                ESP_LOGI(TAG, "Reverting bridge management IP to DHCP client");
                s_fallback_br_ip_active = false;
                s_fallback_dhcp_active = false;
                esp_netif_ip_info_t zero = {0};
                esp_netif_set_ip_info(br_netif, &zero);
                esp_netif_dhcpc_start(br_netif);
            }
        }

        // 3. Process delayed Wi-Fi-only fallback DHCP offers (after 1.6s with no upstream DHCP)
        for (int i = 0; i < MAX_PENDING_DHCP; i++) {
            if (!s_pending[i].active) continue;
            if (upstream_fresh) {
                s_pending[i].active = false;
                continue;
            }
            int64_t age = now - s_pending[i].discover_us;
            if (!s_pending[i].offered && age >= 1200000LL) {
                s_pending[i].offered = true;
                s_fallback_dhcp_active = true;
                s_had_fallback_lease = true;
                queue_wifi_dhcp_reply(2, s_pending[i].xid, s_pending[i].flags,
                                      s_pending[i].chaddr, NULL, s_pending[i].offer_ip);
            } else if (age > 15000000LL) {
                s_pending[i].active = false;
            }
        }

        // 4. Assign fallback management IP 192.168.1.254/24 (gw 0.0.0.0) on isolated switch so Web UI + /api/field stay reachable
        if (!has_static_ip && !s_br_has_upstream_ip && !s_fallback_br_ip_active && br_netif) {
            bool eth_waited = (eth_link_is_up && s_eth_up_us > 0 && (now - s_eth_up_us) >= 4000000LL);
            if (!upstream_fresh && (s_fallback_dhcp_active || eth_waited || (!eth_link_is_up && get_uptime_seconds() >= 5))) {
                esp_netif_dhcpc_stop(br_netif);
                esp_netif_ip_info_t ipInfo = {0};
                ipInfo.ip.addr = esp_ip4addr_aton("10.254.254.254");
                ipInfo.netmask.addr = esp_ip4addr_aton("255.255.255.0");
                ipInfo.gw.addr = 0; // No fake gateway
                s_fallback_br_ip_active = true;
                if (esp_netif_set_ip_info(br_netif, &ipInfo) == ESP_OK) {
                    my_ip = ipInfo.ip.addr;
                    mdns_responder_set_ip(my_ip);
                    ESP_LOGI(TAG, "No upstream DHCP; bridge fallback management IP active at 10.254.254.254 (no gateway)");
                    if (s_had_upstream_ip) {
                        s_had_upstream_ip = false;
                        esp_wifi_deauth_sta(0);
                    }
                } else {
                    s_fallback_br_ip_active = false;
                }
            }
        }
    }
}

static void wt32_beacon_task(void *arg) {
    (void)arg;
    while (true) {
        int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        int opt = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        struct sockaddr_in bind_addr;
        memset(&bind_addr, 0, sizeof(bind_addr));
        bind_addr.sin_family = AF_INET;
        bind_addr.sin_port = htons(19001);
        bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
            close(fd);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        char buf[64];
        while (true) {
            struct sockaddr_in from;
            socklen_t flen = sizeof(from);
            int n = recvfrom(fd, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &flen);
            if (n < 0) break;
            buf[n] = '\0';
            if (strncmp(buf, "WT32_DISCOVER", 13) == 0 || strncmp(buf, "GEEKOPS_WT32", 12) == 0) {
                const char *reply = "WT32_GEEKOPS";
                sendto(fd, reply, strlen(reply), 0, (struct sockaddr *)&from, flen);
            }
        }
        close(fd);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void field_ops_start(void) {
    xTaskCreate(field_ops_task, "field_ops", 3072, NULL, 4, NULL);
    xTaskCreate(wt32_beacon_task, "wt32_beacon", 2560, NULL, 3, NULL);
}

void field_ops_get_stats(field_stats_t *out) {
    if (!out) return;
    *out = s_last_stats;
}

bool field_ops_probe_loop(int ms, field_loop_result_t *out) {
    if (!out || s_eth_netif == NULL || s_eth_orig_tx == NULL) return false;
    if (ms < 400) ms = 400;
    if (ms > 4000) ms = 4000;
    memset(out, 0, sizeof(*out));
    out->echo_latency_ms = -1;

    s_lp_probe_mac[0] = 0x02;
    s_lp_probe_mac[1] = 0x47;
    s_lp_probe_mac[2] = 0x4F;
    s_lp_probe_mac[3] = s_eth_mac[3];
    s_lp_probe_mac[4] = s_eth_mac[4];
    s_lp_probe_mac[5] = s_eth_mac[5];

    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < 8; i++) {
        s_lp_nonce[i] = (uint8_t)(((uint64_t)t0 >> (i * 7)) ^ (i * 0x5A) ^ s_eth_mac[i % 6]);
    }
    s_lp_t0_us = t0;
    s_lp_echo = 0;
    s_lp_echo_lat_ms = -1;
    s_lp_total = s_lp_bcast = s_lp_mcast = 0;
    s_lp_arp = s_lp_udp = s_lp_dhcp = s_lp_stp = 0;
    s_lp_ntalkers = 0;
    memset(s_lp_talkers, 0, sizeof(s_lp_talkers));

    uint8_t frame[60];
    memset(frame, 0, sizeof(frame));
    memset(frame, 0xFF, 6);
    memcpy(frame + 6, s_lp_probe_mac, 6);
    frame[12] = 0x90;
    frame[13] = 0x00;
    memcpy(frame + 14, "GEEKOPS_LOOP", 12);
    memcpy(frame + 26, s_lp_nonce, 8);

    s_lp_active = true;
    int sent = 0;
    int interval = ms / 10;
    if (interval < 60) interval = 60;
    if (interval > 160) interval = 160;
    int elapsed = 0;
    for (int i = 0; i < 5; i++) {
        frame[34] = (uint8_t)i;
        if (queue_eth_raw_tx(frame, sizeof(frame))) sent++;
        vTaskDelay(pdMS_TO_TICKS(interval));
        elapsed += interval;
    }
    if (ms > elapsed) {
        vTaskDelay(pdMS_TO_TICKS(ms - elapsed));
    }
    s_lp_active = false;

    int real_ms = (int)((esp_timer_get_time() - t0) / 1000LL);
    if (real_ms < 1) real_ms = 1;
    out->ms = real_ms;
    out->sent = sent;
    out->echo = s_lp_echo;
    out->echo_latency_ms = s_lp_echo_lat_ms;
    out->total_frames = s_lp_total;
    out->bcast = s_lp_bcast;
    out->mcast = s_lp_mcast;
    out->arp = s_lp_arp;
    out->udp = s_lp_udp;
    out->dhcp = s_lp_dhcp;
    out->stp = s_lp_stp;
    out->pps = (int)(((int64_t)s_lp_total * 1000LL + real_ms / 2) / real_ms);

    int nt = s_lp_ntalkers;
    for (int i = 0; i < nt; i++) {
        if (s_lp_talkers[i].count > out->top_count) {
            out->top_count = s_lp_talkers[i].count;
            memcpy(out->top_mac, s_lp_talkers[i].mac, 6);
            memcpy(out->top_ip, s_lp_talkers[i].ip, 4);
        }
    }
    return true;
}

bool field_ops_probe_dhcp(int ms, field_dhcp_result_t *out) {
    if (!out || s_eth_netif == NULL || s_eth_orig_tx == NULL) return false;
    if (ms < 600) ms = 600;
    if (ms > 5000) ms = 5000;
    memset(out, 0, sizeof(*out));

    int64_t t0 = esp_timer_get_time();
    uint32_t xid = (uint32_t)(t0 ^ 0x474F5054UL);
    s_dp_xid = xid;
    s_dp_nsrvs = 0;
    memset(s_dp_srvs, 0, sizeof(s_dp_srvs));

    uint8_t pkt[342];
    memset(pkt, 0, sizeof(pkt));
    memset(pkt, 0xFF, 6);
    memcpy(pkt + 6, s_eth_mac, 6);
    pkt[12] = 0x08; pkt[13] = 0x00;
    uint8_t *ip = pkt + 14;
    ip[0] = 0x45;
    uint16_t ip_len = 20 + 8 + 300;
    ip[2] = (uint8_t)(ip_len >> 8); ip[3] = (uint8_t)(ip_len & 0xFF);
    ip[4] = (uint8_t)((xid >> 8) & 0xFF); ip[5] = (uint8_t)(xid & 0xFF);
    ip[8] = 64; ip[9] = 17;
    memset(ip + 16, 0xFF, 4);
    uint16_t ics = ipv4_checksum(ip, 20);
    ip[10] = (uint8_t)(ics >> 8); ip[11] = (uint8_t)(ics & 0xFF);
    uint8_t *udp = pkt + 34;
    udp[0] = 0; udp[1] = 68;
    udp[2] = 0; udp[3] = 67;
    uint16_t udp_len = 8 + 300;
    udp[4] = (uint8_t)(udp_len >> 8); udp[5] = (uint8_t)(udp_len & 0xFF);
    uint8_t *bo = pkt + 42;
    bo[0] = 1; bo[1] = 1; bo[2] = 6; bo[3] = 0;
    bo[4] = (uint8_t)(xid >> 24); bo[5] = (uint8_t)(xid >> 16);
    bo[6] = (uint8_t)(xid >> 8);  bo[7] = (uint8_t)(xid & 0xFF);
    bo[10] = 0x80; bo[11] = 0x00;
    memcpy(bo + 28, s_eth_mac, 6);
    bo[236] = 99; bo[237] = 130; bo[238] = 83; bo[239] = 99;
    bo[240] = 53; bo[241] = 1; bo[242] = 1;
    bo[243] = 55; bo[244] = 4; bo[245] = 1; bo[246] = 3; bo[247] = 6; bo[248] = 51;
    bo[249] = 255;

    s_dp_active = true;
    queue_eth_raw_tx(pkt, sizeof(pkt));
    int first_wait = ms > 700 ? 700 : ms;
    vTaskDelay(pdMS_TO_TICKS(first_wait));
    if (ms > 700) {
        queue_eth_raw_tx(pkt, sizeof(pkt));
        vTaskDelay(pdMS_TO_TICKS(ms - first_wait));
    }
    s_dp_active = false;

    out->ms = (int)((esp_timer_get_time() - t0) / 1000LL);
    out->count = s_dp_nsrvs;
    for (int i = 0; i < out->count && i < 8; i++) {
        out->servers[i] = s_dp_srvs[i];
    }
    return true;
}

bool field_ops_probe_arp(const uint8_t target_ip[4], int ms, field_arp_result_t *out) {
    if (!target_ip || !out || s_eth_netif == NULL || s_eth_orig_tx == NULL) return false;
    if (ms < 300) ms = 300;
    if (ms > 2000) ms = 2000;
    memset(out, 0, sizeof(*out));

    memcpy(s_ap_target_ip, target_ip, 4);
    s_ap_nmacs = 0;
    memset(s_ap_macs, 0, sizeof(s_ap_macs));

    uint8_t pkt[42];
    memset(pkt, 0, sizeof(pkt));
    memset(pkt, 0xFF, 6);
    memcpy(pkt + 6, s_eth_mac, 6);
    pkt[12] = 0x08; pkt[13] = 0x06;
    uint8_t *arp = pkt + 14;
    arp[0] = 0x00; arp[1] = 0x01; // Ethernet
    arp[2] = 0x08; arp[3] = 0x00; // IPv4
    arp[4] = 6; arp[5] = 4;
    arp[6] = 0x00; arp[7] = 0x01; // Request
    memcpy(arp + 8, s_eth_mac, 6);
    // Sender IP = 0.0.0.0 (ARP probe RFC 5227 — zero ARP cache pollution!)
    memcpy(arp + 24, target_ip, 4);

    s_ap_active = true;
    for (int i = 0; i < 3; i++) {
        queue_eth_raw_tx(pkt, sizeof(pkt));
        vTaskDelay(pdMS_TO_TICKS(ms / 3));
    }
    s_ap_active = false;

    out->count = s_ap_nmacs;
    out->conflict = (s_ap_nmacs > 1);
    for (int i = 0; i < out->count && i < 8; i++) {
        memcpy(out->macs[i], s_ap_macs[i], 6);
    }
    return true;
}
