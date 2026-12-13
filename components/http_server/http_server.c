/* Web interface (HTTP server) for ESP32 Ethernet-WiFi Bridge.
 *
 * Pages:
 *   /          - Bridge status dashboard: ETH link, clients, traffic, login
 *   /config    - Bridge configuration: AP settings, management IP, hostname
 *
 * Password-protected pages use cookie-based sessions (30-min timeout).
 * HTML templates are defined in pages.h as C macro strings.
 */
#include "esp_netif.h"
#include "lwip/ip_addr.h"
#include "lwip/inet.h"

#include <esp_wifi.h>
#include <esp_event.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <sys/param.h>
#include "nvs_flash.h"

#include <esp_http_server.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "lwip/sockets.h"

#include "pages.h"
#include "favicon_png.h"
#include "router_globals.h"
#include "field_ops.h"
#include "esp_eth.h"
#include "remote_console.h"
#include "pcap_capture.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "esp_app_desc.h"

static const char *TAG = "HTTPServer";

/* Stream one HTTP chunk and abort the handler immediately if the send fails.
 *
 * httpd_resp_send_chunk() blocks up to config.send_wait_timeout when the client
 * is gone or its TCP window is full.  The page handlers issue dozens of chunks
 * in sequence; without checking the result, a dead client makes the handler
 * spin through every remaining chunk (one timeout each), wedging the single
 * httpd worker and pinning that connection's buffers/socket.
 *
 * Returning ESP_FAIL on the first failed chunk lets httpd tear the connection
 * down at once.  Handlers that stream with SEND_CHUNK must NOT hold a heap
 * allocation across the chunk loop: a bail-out returns immediately and would
 * leak it.  Render from a stack buffer, or free before streaming begins. */
#define SEND_CHUNK(req, ...) \
    do { \
        if (httpd_resp_send_chunk((req), __VA_ARGS__) != ESP_OK) { \
            return ESP_FAIL; \
        } \
    } while (0)

/* Escape src into a fixed stack buffer (truncating if needed) and free the
 * heap copy from html_escape().  Page handlers use this so they never hold an
 * html_escape() allocation across a chunked SEND_CHUNK render. */
char* html_escape(const char* src);
static void html_escape_to(char *dst, size_t dst_len, const char *src)
{
    char *e = html_escape(src ? src : "");
    strlcpy(dst, e ? e : "", dst_len);
    free(e);
}

/* Get client IP address string from HTTP request */
static const char *get_client_ip(httpd_req_t *req, char *buf, size_t buf_len)
{
    int sockfd = httpd_req_to_sockfd(req);
    struct sockaddr_in6 addr6;
    socklen_t addr_len = sizeof(addr6);
    if (getpeername(sockfd, (struct sockaddr *)&addr6, &addr_len) == 0) {
        /* ESP-IDF httpd uses IPv6 sockets; IPv4 clients appear as
         * ::ffff:x.x.x.x (IPv4-mapped IPv6).  Extract the IPv4 part. */
        if (addr6.sin6_family == AF_INET6) {
            struct in_addr ipv4;
            memcpy(&ipv4, addr6.sin6_addr.s6_addr + 12, 4);
            inet_ntoa_r(ipv4, buf, buf_len);
        } else {
            struct sockaddr_in *addr4 = (struct sockaddr_in *)&addr6;
            inet_ntoa_r(addr4->sin_addr, buf, buf_len);
        }
    } else {
        strncpy(buf, "unknown", buf_len);
    }
    return buf;
}

esp_timer_handle_t restart_timer;

/* Session management for password protection */
#define MAX_SESSION_TOKEN_LEN 32
#define SESSION_TIMEOUT_US (30 * 60 * 1000000LL) // 30 minutes

static char current_session_token[MAX_SESSION_TOKEN_LEN + 1] = {0};
static bool session_active = false;
static int64_t session_expiry_time = 0;

/* Set by the factory reset handler: clear the WiFi driver's stored config
 * just before restarting.  Deferred to here because esp_wifi_restore() stops
 * WiFi, which breaks the bridge TX path and would kill the HTTP reply. */
static volatile bool restart_wifi_restore = false;

static void restart_timer_callback(void* arg)
{
    if (restart_wifi_restore) {
        esp_wifi_restore();
    }
    ESP_LOGI(TAG, "Restarting now...");
    esp_restart();
}

esp_timer_create_args_t restart_timer_args = {
        .callback = &restart_timer_callback,
        /* argument specified here will be passed to timer callback function */
        .arg = (void*) 0,
        .name = "restart_timer"
};

/* Session management helper functions */

/* Generate random session token */
static void generate_session_token(char* token_out, size_t len)
{
    const char hex_chars[] = "0123456789abcdef";
    for (size_t i = 0; i < len - 1; i++) {
        token_out[i] = hex_chars[esp_random() % 16];
    }
    token_out[len - 1] = '\0';
}

/* Clear session state */
static void clear_session(void)
{
    session_active = false;
    current_session_token[0] = '\0';
    session_expiry_time = 0;
}

/* Password checking uses shared functions from web_password.h:
 * is_web_password_set(), verify_web_password(), set_web_password_hashed() */

/* Extract cookie value from request headers */
static bool get_cookie_value(httpd_req_t *req, const char* cookie_name,
                              char* value_out, size_t max_len)
{
    size_t cookie_header_len = httpd_req_get_hdr_value_len(req, "Cookie");
    if (cookie_header_len == 0) {
        return false;
    }

    char* cookie_header = malloc(cookie_header_len + 1);
    if (cookie_header == NULL) {
        return false;
    }

    if (httpd_req_get_hdr_value_str(req, "Cookie", cookie_header, cookie_header_len + 1) != ESP_OK) {
        free(cookie_header);
        return false;
    }

    /* Match the name only at a cookie boundary — a plain strstr() for
     * "session=" also matches a cookie called "xsession", letting a caller
     * supply the value the check is meant to verify. */
    char search_pattern[64];
    snprintf(search_pattern, sizeof(search_pattern), "%s=", cookie_name);
    size_t pattern_len = strlen(search_pattern);

    char* cookie_start = NULL;
    for (char* p = cookie_header; (p = strstr(p, search_pattern)) != NULL; p += pattern_len) {
        bool at_boundary = (p == cookie_header) ||
                           (p[-1] == ';') ||
                           (p[-1] == ' ' && p >= cookie_header + 2 && p[-2] == ';');
        if (at_boundary) {
            cookie_start = p + pattern_len;
            break;
        }
    }

    if (cookie_start == NULL) {
        free(cookie_header);
        return false;
    }

    // Find the end of the cookie value (semicolon or end of string)
    char* cookie_end = strchr(cookie_start, ';');
    size_t cookie_len = cookie_end ? (size_t)(cookie_end - cookie_start) : strlen(cookie_start);

    if (cookie_len >= max_len) {
        cookie_len = max_len - 1;
    }

    strncpy(value_out, cookie_start, cookie_len);
    value_out[cookie_len] = '\0';

    free(cookie_header);
    return true;
}

/* Check if request has valid session cookie */
static bool is_authenticated(httpd_req_t *req)
{
    // If no session is active, not authenticated
    if (!session_active) {
        return false;
    }

    // Check if session has expired
    int64_t current_time = esp_timer_get_time();
    if (current_time > session_expiry_time) {
        clear_session();
        return false;
    }

    // Extract session cookie
    char session_token[MAX_SESSION_TOKEN_LEN + 1];
    if (!get_cookie_value(req, "session", session_token, sizeof(session_token))) {
        return false;
    }

    /* Constant-time compare: strcmp() returns as soon as two bytes differ, so
     * response timing leaks how much of the token a guess got right. */
    size_t expected_len = strlen(current_session_token);
    if (strlen(session_token) != expected_len) {
        return false;
    }
    uint8_t diff = 0;
    for (size_t i = 0; i < expected_len; i++) {
        diff |= (uint8_t)(session_token[i] ^ current_session_token[i]);
    }
    if (diff != 0) {
        return false;
    }

    // Extend session expiry on successful auth
    session_expiry_time = current_time + SESSION_TIMEOUT_US;

    return true;
}

/* Cookie header buffer - must be static because httpd_resp_set_hdr stores pointer, not copy */
static char session_cookie_header[128];

/* Create new session and set cookie */
static esp_err_t create_session(httpd_req_t *req)
{
    // Generate new session token
    generate_session_token(current_session_token, sizeof(current_session_token));

    // Set session active and expiry
    session_active = true;
    session_expiry_time = esp_timer_get_time() + SESSION_TIMEOUT_US;

    // Set cookie in response (using static buffer because httpd stores pointer)
    snprintf(session_cookie_header, sizeof(session_cookie_header),
             "session=%s; Path=/; SameSite=Strict; HttpOnly", current_session_token);
    httpd_resp_set_hdr(req, "Set-Cookie", session_cookie_header);

    ESP_LOGI(TAG, "Session created, expires in 30 minutes");
    return ESP_OK;
}

/* Forward declarations */
char* html_escape(const char* src);

/* Stream the common index page HTML (status table, auth UI, footer).
 * Returns ESP_FAIL via SEND_CHUNK if a send fails (dead client); the caller
 * propagates it so httpd tears the connection down. */
static esp_err_t stream_index_html(httpd_req_t *req, bool authenticated,
                               bool password_protection_enabled, const char *login_message)
{
    char row[512];

    /* --- Begin chunked response --- */
    SEND_CHUNK(req, INDEX_CHUNK_HEAD, HTTPD_RESP_USE_STRLEN);

    /* Stream compact logout button in topbar if authenticated */
    if (authenticated && password_protection_enabled) {
        SEND_CHUNK(req,
            "<a href='/?logout=1' class='pill-btn pill-red' data-i18n='logout'>Logout</a>",
            HTTPD_RESP_USE_STRLEN);
    }

    /* Open status table */
    SEND_CHUNK(req, INDEX_CHUNK_STATUS_OPEN, HTTPD_RESP_USE_STRLEN);

    /* Stream ETH link status (physical RJ45 link) */
    if (eth_link_is_up) {
        SEND_CHUNK(req,
            "<tr><td data-i18n='eth_link'>ETH Link</td><td id='s_eth'><strong style='color:#4caf50;'>Connected</strong></td></tr>",
            HTTPD_RESP_USE_STRLEN);
    } else {
        SEND_CHUNK(req,
            "<tr><td data-i18n='eth_link'>ETH Link</td><td id='s_eth'><strong style='color:#ff5252;'>Disconnected</strong></td></tr>",
            HTTPD_RESP_USE_STRLEN);
    }

    /* Stream Management IP row */
    if (br_netif) {
        esp_netif_ip_info_t ip_info;
        if (esp_netif_get_ip_info(br_netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
            snprintf(row, sizeof(row), "<tr><td data-i18n='mgmt_ip'>Mgmt IP</td><td class='mono'>" IPSTR "</td></tr>",
                     IP2STR(&ip_info.ip));
        } else {
            snprintf(row, sizeof(row), "<tr><td data-i18n='mgmt_ip'>Mgmt IP</td><td>N/A</td></tr>");
        }
    } else {
        esp_ip4_addr_t addr;
        addr.addr = my_ip;
        if (my_ip != 0) {
            snprintf(row, sizeof(row), "<tr><td data-i18n='mgmt_ip'>Mgmt IP</td><td class='mono'>" IPSTR "</td></tr>",
                     IP2STR(&addr));
        } else {
            snprintf(row, sizeof(row), "<tr><td data-i18n='mgmt_ip'>Mgmt IP</td><td>N/A</td></tr>");
        }
    }
    SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);

    /* Stream Work Mode & DHCP Mode rows */
    {
        field_stats_t fst;
        field_ops_get_stats(&fst);
        snprintf(row, sizeof(row),
                 "<tr><td data-i18n='work_mode'>Work Mode</td><td><strong id='s_mode' data-m='%d' style='color:#ffb300;'>%s</strong></td></tr>",
                 op_mode == 1 ? 1 : 0,
                 op_mode == 1 ? "Mode B: Hotspot Share" : "Mode A: L2 Bridge");
        SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);

        if (op_mode == 0) {
            snprintf(row, sizeof(row),
                     "<tr><td data-i18n='dhcp_mode'>DHCP Mode</td><td id='s_dhcp'>%s</td></tr>",
                     fst.fallback_dhcp_active ? "Fallback (10.254.254.x)" : (fst.upstream_dhcp_seen ? "Upstream" : "Idle"));
            SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);
        } else if (br_netif) {
            esp_netif_pair_mac_ip_t pairs[CONFIG_LWIP_DHCPS_MAX_STATION_NUM];
            memset(pairs, 0, sizeof(pairs));
            if (esp_netif_dhcps_get_clients_by_mac(br_netif, CONFIG_LWIP_DHCPS_MAX_STATION_NUM, pairs) == ESP_OK) {
                char clist[384] = "";
                int pos = 0, cnt = 0;
                for (int i = 0; i < CONFIG_LWIP_DHCPS_MAX_STATION_NUM; i++) {
                    if (pairs[i].ip.addr != 0) {
                        int w = snprintf(clist + pos, sizeof(clist) - pos,
                                         "%s" IPSTR " (%02X:%02X:%02X:%02X:%02X:%02X)",
                                         cnt > 0 ? "<br>" : "",
                                         IP2STR(&pairs[i].ip),
                                         pairs[i].mac[0], pairs[i].mac[1], pairs[i].mac[2],
                                         pairs[i].mac[3], pairs[i].mac[4], pairs[i].mac[5]);
                        if (w > 0 && pos + w < (int)sizeof(clist)) pos += w;
                        cnt++;
                    }
                }
                snprintf(row, sizeof(row), "<tr><td data-i18n='eth_clients'>ETH Clients</td><td class='mono'>%s</td></tr>",
                         cnt > 0 ? clist : "None");
                SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);
            }
        }
    }

    /* Stream AP SSID + Clients compact row */
    resync_connect_count();
    if (ap_disabled) {
        SEND_CHUNK(req,
            "<tr><td data-i18n='wifi_ap'>Wi-Fi AP</td><td><strong style='color:#ff5252;'>Disabled</strong></td></tr>",
            HTTPD_RESP_USE_STRLEN);
    } else {
        char safe_ap_ssid[200];
        html_escape_to(safe_ap_ssid, sizeof(safe_ap_ssid), ap_ssid);
        snprintf(row, sizeof(row), "<tr><td data-i18n='wifi_ap'>Wi-Fi AP</td><td><strong>%s</strong> (%d)</td></tr>",
                 safe_ap_ssid, connect_count);
        SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);
    }

    /* Stream Traffic stats row */
    uint64_t bytes_sent = get_sta_bytes_sent();
    uint64_t bytes_received = get_sta_bytes_received();
    char sent_buf[16], recv_buf[16];
    format_bytes_human(bytes_sent, sent_buf, sizeof(sent_buf));
    format_bytes_human(bytes_received, recv_buf, sizeof(recv_buf));
    snprintf(row, sizeof(row), "<tr><td data-i18n='traffic'>Traffic</td><td>&uarr; %s &middot; &darr; %s</td></tr>", sent_buf, recv_buf);
    SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);

    /* Stream Uptime + Free Heap compact rows */
    char uptime_str[32];
    format_uptime(get_uptime_seconds(), uptime_str, sizeof(uptime_str));
    char boot_time_str[32];
    format_boot_time(boot_time_str, sizeof(boot_time_str));
    snprintf(row, sizeof(row), "<tr><td data-i18n='uptime'>Uptime</td><td>%s <span style='color:#888;font-size:0.78rem;'>(%s)</span></td></tr>", uptime_str, boot_time_str);
    SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);

    snprintf(row, sizeof(row), "<tr><td data-i18n='free_heap'>Free Heap</td><td>%lu KB</td></tr>",
             (unsigned long)(esp_get_free_heap_size() / 1024));
    SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);

    /* Close status table */
    SEND_CHUNK(req, INDEX_CHUNK_STATUS_CLOSE, HTTPD_RESP_USE_STRLEN);

    /* Live wired-side diagnostics card (Mode A) */
    if (op_mode == 0) {
        SEND_CHUNK(req, INDEX_CHUNK_FIELD_LIVE, HTTPD_RESP_USE_STRLEN);
    }

    /* Navigation buttons + 1-tap mode switch side-by-side */
    SEND_CHUNK(req, INDEX_CHUNK_BUTTONS_OPEN, HTTPD_RESP_USE_STRLEN);
    if (authenticated || !password_protection_enabled) {
        if (op_mode == 1) {
            SEND_CHUNK(req,
                "<a href='/config?field_save=1&amp;op_mode=0' class='nav-button nav-green' data-i18n='btn_to_a'>Switch to Mode A (Bridge)</a>",
                HTTPD_RESP_USE_STRLEN);
        } else if (sta_ssid && sta_ssid[0] != '\0') {
            SEND_CHUNK(req,
                "<a href='/config?field_save=1&amp;op_mode=1' class='nav-button nav-blue' data-i18n='btn_to_b'>Switch to Mode B (Hotspot)</a>",
                HTTPD_RESP_USE_STRLEN);
        }
    }
    SEND_CHUNK(req, INDEX_CHUNK_BUTTONS_CLOSE, HTTPD_RESP_USE_STRLEN);

    /* --- Auth UI Section --- */
    if (login_message[0] != '\0') {
        const char* msg_style = (strstr(login_message, "ERROR") != NULL)
            ? "background:rgba(211,47,47,0.2);color:#ff8a80;border:1px solid #ef5350"
            : "background:rgba(46,125,50,0.2);color:#81c784;border:1px solid #66bb6a";
        snprintf(row, sizeof(row),
                 "<div style='margin-top:0.6rem;padding:0.55rem 0.75rem;%s;border-radius:8px;font-size:0.84rem;'>%s</div>",
                 msg_style, login_message);
        SEND_CHUNK(req, row, HTTPD_RESP_USE_STRLEN);
    }

    if (password_protection_enabled && !authenticated) {
        SEND_CHUNK(req,
            "<div class='card' style='margin-top:0.7rem;padding:0.75rem;'>"
            "<h2 style='margin-top:0;' data-i18n='pwd_login'>Login Required</h2>"
            "<form action='' method='POST'>"
            "<input type='password' name='login_password' placeholder='Password' style='width:100%;padding:0.5rem 0.65rem;margin-bottom:0.5rem;background:rgba(255,255,255,0.08);border:1px solid rgba(255,179,0,0.3);border-radius:7px;color:#e0e0e0;font-size:0.9rem;'/>"
            "<button type='submit' class='nav-button' style='width:100%;' data-i18n='pwd_btn_login'>Login</button>"
            "</form></div>", HTTPD_RESP_USE_STRLEN);
    }

    if (authenticated || !password_protection_enabled) {
        SEND_CHUNK(req,
            "<details class='adv-box'><summary data-i18n='pwd_box'>Web Password (Optional)</summary>"
            "<form action='' method='POST' style='margin-top:0.55rem;'>"
            "<input type='password' name='new_password' placeholder='New password' style='width:100%;padding:0.48rem 0.6rem;margin-bottom:0.4rem;background:rgba(255,255,255,0.08);border:1px solid rgba(255,179,0,0.25);border-radius:7px;color:#e0e0e0;font-size:0.86rem;'/>"
            "<input type='password' name='confirm_password' placeholder='Confirm password' style='width:100%;padding:0.48rem 0.6rem;margin-bottom:0.45rem;background:rgba(255,255,255,0.08);border:1px solid rgba(255,179,0,0.25);border-radius:7px;color:#e0e0e0;font-size:0.86rem;'/>"
            "<button type='submit' class='nav-button' style='width:100%;background:linear-gradient(135deg,#e65100 0%,#bf360c 100%);color:#fff;' data-i18n='pwd_set'>Save Password</button>"
            "<p style='margin-top:0.35rem;color:#888;font-size:0.76rem;' data-i18n='pwd_hint'>Leave empty to disable password protection.</p>"
            "</form></details>", HTTPD_RESP_USE_STRLEN);
    }

    /* Footer + inline i18n/live script (streamed separately so script is never truncated) */
    {
        const esp_app_desc_t *app_desc = esp_app_get_description();
        char footer[384];
        snprintf(footer, sizeof(footer), INDEX_CHUNK_FOOTER,
                 app_desc ? app_desc->version : "unknown",
                 app_desc ? app_desc->date : "",
                 app_desc ? app_desc->time : "");
        SEND_CHUNK(req, footer, HTTPD_RESP_USE_STRLEN);
        SEND_CHUNK(req, INDEX_CHUNK_SCRIPT, HTTPD_RESP_USE_STRLEN);
    }

    /* End chunked response */
    SEND_CHUNK(req, NULL, 0);

    return ESP_OK;
}

/* --- OTA Firmware Upload handler --- */

static esp_err_t ota_upload_handler(httpd_req_t *req)
{
    bool password_protection_enabled = is_web_password_set();
    if (password_protection_enabled && !is_authenticated(req)) {
        { char _ip[16]; ESP_LOGW(TAG, "Unauthenticated access to /api/ota-upload from %s", get_client_ip(req, _ip, sizeof(_ip))); }
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Not authenticated");
        return ESP_FAIL;
    }

    const esp_partition_t *update_partition = esp_ota_get_next_update_partition(NULL);
    if (update_partition == NULL) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"msg\":\"No OTA partition found\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    if (req->content_len == 0) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"msg\":\"Empty request\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    if (req->content_len > update_partition->size) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"msg\":\"Firmware too large for partition\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    ESP_LOGI(TAG, "OTA upload: %d bytes -> partition '%s' at 0x%lx",
             req->content_len, update_partition->label, (unsigned long)update_partition->address);

    esp_ota_handle_t ota_handle;
    esp_err_t err = esp_ota_begin(update_partition, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"msg\":\"OTA begin failed\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    char *buf = malloc(4096);
    if (buf == NULL) {
        esp_ota_abort(ota_handle);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    int remaining = req->content_len;
    bool header_checked = false;

    while (remaining > 0) {
        int recv_len = httpd_req_recv(req, buf, MIN(remaining, 4096));
        if (recv_len <= 0) {
            free(buf);
            esp_ota_abort(ota_handle);
            if (recv_len == HTTPD_SOCK_ERR_TIMEOUT) {
                httpd_resp_send_408(req);
            }
            return ESP_FAIL;
        }

        /* Validate firmware header on first chunk */
        if (!header_checked) {
            if (recv_len < (int)sizeof(esp_image_header_t)) {
                free(buf);
                esp_ota_abort(ota_handle);
                httpd_resp_set_type(req, "application/json");
                httpd_resp_send(req, "{\"ok\":false,\"msg\":\"File too small to be firmware\"}", HTTPD_RESP_USE_STRLEN);
                return ESP_OK;
            }
            esp_image_header_t *hdr = (esp_image_header_t *)buf;
            if (hdr->magic != ESP_IMAGE_HEADER_MAGIC) {
                free(buf);
                esp_ota_abort(ota_handle);
                httpd_resp_set_type(req, "application/json");
                httpd_resp_send(req, "{\"ok\":false,\"msg\":\"Invalid firmware file (bad magic)\"}", HTTPD_RESP_USE_STRLEN);
                return ESP_OK;
            }
            if (hdr->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) {
                char msg[128];
                snprintf(msg, sizeof(msg),
                    "{\"ok\":false,\"msg\":\"Wrong chip type (firmware: 0x%04X, this device: 0x%04X)\"}",
                    hdr->chip_id, CONFIG_IDF_FIRMWARE_CHIP_ID);
                free(buf);
                esp_ota_abort(ota_handle);
                httpd_resp_set_type(req, "application/json");
                httpd_resp_send(req, msg, HTTPD_RESP_USE_STRLEN);
                return ESP_OK;
            }
            header_checked = true;
        }

        err = esp_ota_write(ota_handle, buf, recv_len);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(err));
            free(buf);
            esp_ota_abort(ota_handle);
            httpd_resp_set_type(req, "application/json");
            httpd_resp_send(req, "{\"ok\":false,\"msg\":\"OTA write failed\"}", HTTPD_RESP_USE_STRLEN);
            return ESP_OK;
        }

        remaining -= recv_len;
    }

    free(buf);

    err = esp_ota_end(ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end failed: %s", esp_err_to_name(err));
        char msg[128];
        snprintf(msg, sizeof(msg),
            "{\"ok\":false,\"msg\":\"Firmware validation failed: %s\"}",
            esp_err_to_name(err));
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, msg, HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    err = esp_ota_set_boot_partition(update_partition);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(err));
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"msg\":\"Failed to set boot partition\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    ESP_LOGI(TAG, "OTA update successful, rebooting in 3 seconds...");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"ok\":true,\"msg\":\"Firmware updated! Rebooting...\"}", HTTPD_RESP_USE_STRLEN);

    esp_timer_start_once(restart_timer, 3000000);
    return ESP_OK;
}

static httpd_uri_t ota_uploadp = {
    .uri       = "/api/ota-upload",
    .method    = HTTP_POST,
    .handler   = ota_upload_handler,
};

/* --- Factory reset handler ---
 * POST-only so a prefetch, reload or history entry can never trigger it; the
 * SameSite=Strict session cookie keeps cross-site POSTs unauthenticated. */
static esp_err_t factory_reset_handler(httpd_req_t *req)
{
    char _ip[16];
    get_client_ip(req, _ip, sizeof(_ip));

    if (is_web_password_set() && !is_authenticated(req)) {
        ESP_LOGW(TAG, "Unauthenticated access to /api/factory-reset from %s", _ip);
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Not authenticated");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    esp_err_t err = factory_reset_settings();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Factory reset failed: %s", esp_err_to_name(err));
        httpd_resp_send(req, "{\"ok\":false,\"msg\":\"Failed to erase settings\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "Factory reset requested via web UI from %s, restarting...", _ip);
    clear_session();
    httpd_resp_send(req, "{\"ok\":true,\"msg\":\"Settings erased. Rebooting...\"}", HTTPD_RESP_USE_STRLEN);
    restart_wifi_restore = true;
    esp_timer_start_once(restart_timer, 1000000);
    return ESP_OK;
}

static httpd_uri_t factory_resetp = {
    .uri       = "/api/factory-reset",
    .method    = HTTP_POST,
    .handler   = factory_reset_handler,
};

esp_err_t http_404_error_handler(httpd_req_t *req, httpd_err_code_t err)
{
    httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Page not found");
    return ESP_FAIL;
}

char* html_escape(const char* src) {
    //HTML escape for both attribute and element-content contexts.
    //Encodes < > & " ' \ # ; as numeric entities (&#NNN;), so attacker-controlled
    //strings (e.g. scanned SSIDs) cannot inject markup or break out of attributes.
    int len = strlen(src);
    //Every char in the string + a null, plus worst-case 5-char entity per special char
    int esc_len = len + 1;

    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\\' || c == '\'' || c == '\"' || c == '&' || c == '#' || c == ';' || c == '<' || c == '>') {
            //Entity "&#NNN;" is at most 6 chars, source char is 1 -> +5 worst case
            esc_len += 5;
        }
    }

    char* res = malloc(sizeof(char) * esc_len);
    if (res == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for HTML escaping");
        return NULL;
    }

    int j = 0;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\\' || c == '\'' || c == '\"' || c == '&' || c == '#' || c == ';' || c == '<' || c == '>') {
            char entity[8];
            int elen = snprintf(entity, sizeof(entity), "&#%d;", c);
            memcpy(res + j, entity, elen);
            j += elen;
        } else {
            res[j++] = src[i];
        }
    }
    res[j] = '\0';

    return res;
}

static esp_err_t favicon_get_handler(httpd_req_t *req) {
    httpd_resp_set_type(req, "image/png");
    httpd_resp_send(req, (const char*)favicon_png, favicon_png_len);
    return ESP_OK;
}

static const httpd_uri_t favicon_uri = {
    .uri       = "/favicon.png",
    .method    = HTTP_GET,
    .handler   = favicon_get_handler,
    .user_ctx  = NULL
};

/* Index page GET handler - Bridge Status with navigation (no password ops) */
static esp_err_t index_get_handler(httpd_req_t *req)
{
    char param[16];
    char login_message[256] = "";
    bool authenticated;
    bool password_protection_enabled = is_web_password_set();

    /* Parse query string for non-sensitive actions only: logout, auth_required */
    {
        size_t buf_len = httpd_req_get_url_query_len(req) + 1;
        if (buf_len > 1) {
            char* buf = malloc(buf_len);
            if (buf && httpd_req_get_url_query_str(req, buf, buf_len) == ESP_OK) {
                if (httpd_query_key_value(buf, "logout", param, sizeof(param)) == ESP_OK) {
                    clear_session();
                    strcpy(login_message, "Logged out successfully.");
                } else if (httpd_query_key_value(buf, "auth_required", param, sizeof(param)) == ESP_OK) {
                    strcpy(login_message, "Please log in to access that page.");
                }
            }
            free(buf);
        }
    }

    authenticated = is_authenticated(req);
    return stream_index_html(req, authenticated, password_protection_enabled, login_message);
}

/* Index page POST handler - Login and password change (secrets in body, not URL) */
static esp_err_t index_post_handler(httpd_req_t *req)
{
    char login_message[256] = "";
    bool authenticated;
    bool password_protection_enabled = is_web_password_set();

    /* Read POST body */
    size_t content_len = req->content_len;
    if (content_len == 0 || content_len >= 512) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request");
        return ESP_FAIL;
    }

    char body[512];
    int rcv = httpd_req_recv(req, body, sizeof(body));
    if (rcv <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to read body");
        return ESP_FAIL;
    }
    body[rcv] = '\0';

    char param[256];
    char param2[256];

    /* Handle login */
    if (httpd_query_key_value(body, "login_password", param, sizeof(param)) == ESP_OK) {
        preprocess_string(param);
        /* Shared backoff with SSH: while it runs, no password is
         * checked. Refusing instead of sleeping keeps the (single)
         * httpd task responsive for everyone else. */
        uint32_t wait_ms = password_protection_enabled ? router_login_wait_ms() : 0;
        if (wait_ms > 0) {
            char _ip[16];
            ESP_LOGW(TAG, "Web UI login from %s refused: backoff %lu ms",
                     get_client_ip(req, _ip, sizeof(_ip)), (unsigned long)wait_ms);
            snprintf(login_message, sizeof(login_message),
                     "ERROR: Too many failed logins. Try again in %lu s.",
                     (unsigned long)((wait_ms + 999) / 1000));
        } else if (password_protection_enabled && verify_web_password(param)) {
            router_login_result(true);
            create_session(req);
            { char _ip[16]; ESP_LOGI(TAG, "Web UI login successful from %s", get_client_ip(req, _ip, sizeof(_ip))); }
            /* Redirect to reload page with session cookie */
            httpd_resp_set_status(req, "303 See Other");
            httpd_resp_set_hdr(req, "Location", "/");
            httpd_resp_send(req, NULL, 0);
            return ESP_OK;
        } else {
            char _ip[16];
            uint32_t next_ms = password_protection_enabled ? router_login_result(false) : 0;
            ESP_LOGW(TAG, "Web UI login failed: incorrect password from %s (next check in %lu ms)",
                     get_client_ip(req, _ip, sizeof(_ip)), (unsigned long)next_ms);
            strcpy(login_message, "ERROR: Incorrect password.");
        }

    /* Handle password change */
    } else if (httpd_query_key_value(body, "new_password", param, sizeof(param)) == ESP_OK &&
               httpd_query_key_value(body, "confirm_password", param2, sizeof(param2)) == ESP_OK) {
        preprocess_string(param);
        preprocess_string(param2);

        authenticated = is_authenticated(req);
        if (authenticated || !password_protection_enabled) {
            if (strcmp(param, param2) == 0) {
                esp_err_t err = set_web_password_hashed(param);
                if (err == ESP_OK) {
                    clear_session();
                    /* Redirect to reload page */
                    httpd_resp_set_status(req, "303 See Other");
                    httpd_resp_set_hdr(req, "Location", "/");
                    httpd_resp_send(req, NULL, 0);
                    return ESP_OK;
                } else {
                    strcpy(login_message, "ERROR: Failed to save password.");
                }
            } else {
                strcpy(login_message, "ERROR: Passwords do not match.");
            }
        } else {
            char _ip[16];
            ESP_LOGW(TAG, "Unauthorized attempt to change web password from %s", get_client_ip(req, _ip, sizeof(_ip)));
            strcpy(login_message, "ERROR: Not authorized to change password.");
        }
    }

    authenticated = is_authenticated(req);
    return stream_index_html(req, authenticated, password_protection_enabled, login_message);
}


extern esp_eth_handle_t eth_handle;

static esp_err_t api_field_get_handler(httpd_req_t *req)
{
    field_stats_t st;
    field_ops_get_stats(&st);

    int eth_speed = 0;
    const char *eth_duplex = "unknown";
    if (eth_handle && eth_link_is_up) {
        eth_speed_t sp = ETH_SPEED_10M;
        eth_duplex_t dp = ETH_DUPLEX_HALF;
        if (esp_eth_ioctl(eth_handle, ETH_CMD_G_SPEED, &sp) == ESP_OK) {
            eth_speed = (sp == ETH_SPEED_100M) ? 100 : 10;
        }
        if (esp_eth_ioctl(eth_handle, ETH_CMD_G_DUPLEX_MODE, &dp) == ESP_OK) {
            eth_duplex = (dp == ETH_DUPLEX_FULL) ? "full" : "half";
        }
    }

    char ip_str[16] = "";
    if (my_ip != 0) {
        esp_ip4_addr_t addr = { .addr = my_ip };
        snprintf(ip_str, sizeof(ip_str), IPSTR, IP2STR(&addr));
    }

    char top_mac_str[18] = "";
    if (st.top_pps > 0) {
        snprintf(top_mac_str, sizeof(top_mac_str), "%02X:%02X:%02X:%02X:%02X:%02X",
                 st.top_mac[0], st.top_mac[1], st.top_mac[2],
                 st.top_mac[3], st.top_mac[4], st.top_mac[5]);
    }

    const esp_app_desc_t *app_desc = esp_app_get_description();
    const char *dhcp_mode = (op_mode == 1) ? "share_nat"
                          : ((st.fallback_dhcp_active || st.fallback_br_ip_active) ? "fallback"
                          : (st.upstream_dhcp_seen ? "upstream" : "idle"));

    const size_t json_cap = 1536;
    char *json = malloc(json_cap);
    if (!json) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
        return ESP_ERR_NO_MEM;
    }

    int pos = snprintf(json, json_cap,
        "{\"ver\":\"%s\",\"mode\":\"%s\",\"eth_up\":%s,\"eth_speed\":%d,"
        "\"eth_duplex\":\"%s\",\"dhcp_mode\":\"%s\",\"fallback_active\":%s,"
        "\"ip\":\"%s\",\"bcast_pps\":%lu,\"mcast_pps\":%lu,\"arp_pps\":%lu,"
        "\"rx_pps\":%lu,\"storm\":%s,\"top_mac\":\"%s\",\"top_pps\":%lu,"
        "\"sta_count\":%u,\"uptime\":%lu,\"pcap_on\":%s,\"pcap_client\":%s,"
        "\"subnets\":[",
        app_desc ? app_desc->version : "3.2.9-geekops",
        op_mode == 1 ? "share" : "bridge",
        eth_link_is_up ? "true" : "false",
        eth_speed, eth_duplex, dhcp_mode,
        st.fallback_dhcp_active ? "true" : "false",
        ip_str,
        (unsigned long)st.bcast_pps, (unsigned long)st.mcast_pps,
        (unsigned long)st.arp_pps, (unsigned long)st.rx_pps,
        st.storm_alert ? "true" : "false",
        top_mac_str, (unsigned long)st.top_pps,
        (unsigned)connect_count, (unsigned long)get_uptime_seconds(),
        pcap_capture_enabled() ? "true" : "false",
        pcap_client_connected() ? "true" : "false");

    for (uint8_t i = 0; i < st.subnet_count && pos < (int)json_cap - 96; i++) {
        pos += snprintf(json + pos, json_cap - pos,
            "%s{\"cidr\":\"%u.%u.%u.0/24\",\"hosts\":%u,\"sample\":\"%u.%u.%u.%u\"}",
            i > 0 ? "," : "",
            st.subnets[i].prefix[0], st.subnets[i].prefix[1], st.subnets[i].prefix[2],
            (unsigned)st.subnets[i].host_count,
            st.subnets[i].sample_ip[0], st.subnets[i].sample_ip[1],
            st.subnets[i].sample_ip[2], st.subnets[i].sample_ip[3]);
    }

    pos += snprintf(json + pos, json_cap - pos, "],\"vlans\":[");
    for (uint8_t i = 0; i < st.vlan_count && pos < (int)json_cap - 32; i++) {
        pos += snprintf(json + pos, json_cap - pos, "%s%u", i > 0 ? "," : "", (unsigned)st.vlans[i]);
    }

    if (st.neighbor.valid) {
        pos += snprintf(json + pos, json_cap - pos,
            "],\"neighbor\":{\"proto\":\"%s\",\"sys\":\"%s\",\"port\":\"%s\",\"ip\":\"%s\",\"age\":%lu}}",
            st.neighbor.proto, st.neighbor.sys_name, st.neighbor.port_id,
            st.neighbor.mgmt_ip, (unsigned long)st.neighbor.age_sec);
    } else {
        pos += snprintf(json + pos, json_cap - pos, "],\"neighbor\":null}");
    }

    if (pos >= (int)json_cap) pos = (int)json_cap - 1;

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, json, pos);
    free(json);
    return ESP_OK;
}

static httpd_uri_t api_fieldp = {
    .uri       = "/api/field",
    .method    = HTTP_GET,
    .handler   = api_field_get_handler,
};

static esp_err_t api_probe_loop_handler(httpd_req_t *req) {
    int ms = 1000;
    char qbuf[64], val[16];
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK) {
        if (httpd_query_key_value(qbuf, "ms", val, sizeof(val)) == ESP_OK) ms = atoi(val);
    }
    field_loop_result_t r;
    if (!field_ops_probe_loop(ms, &r)) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"error\":\"eth not ready\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    char mac_s[20] = "", ip_s[20] = "";
    if (r.top_count > 0) {
        snprintf(mac_s, sizeof(mac_s), "%02X:%02X:%02X:%02X:%02X:%02X",
                 r.top_mac[0], r.top_mac[1], r.top_mac[2], r.top_mac[3], r.top_mac[4], r.top_mac[5]);
        if ((r.top_ip[0] | r.top_ip[1] | r.top_ip[2] | r.top_ip[3]) != 0) {
            snprintf(ip_s, sizeof(ip_s), "%u.%u.%u.%u", r.top_ip[0], r.top_ip[1], r.top_ip[2], r.top_ip[3]);
        }
    }
    char json[384];
    int n = snprintf(json, sizeof(json),
        "{\"ok\":true,\"iface\":\"eth0\",\"ms\":%d,\"sent\":%d,\"echo\":%d,\"echoLatencyMs\":%d,"
        "\"totalFrames\":%d,\"bcast\":%d,\"mcast\":%d,\"arp\":%d,\"udp\":%d,\"dhcp\":%d,\"stp\":%d,"
        "\"pps\":%d,\"topMac\":\"%s\",\"topIp\":\"%s\",\"topCount\":%d}",
        r.ms, r.sent, r.echo, r.echo_latency_ms,
        r.total_frames, r.bcast, r.mcast, r.arp, r.udp, r.dhcp, r.stp,
        r.pps, mac_s, ip_s, r.top_count);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, json, n);
    return ESP_OK;
}

static esp_err_t api_probe_dhcp_handler(httpd_req_t *req) {
    int ms = 2500;
    char qbuf[64], val[16];
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK) {
        if (httpd_query_key_value(qbuf, "ms", val, sizeof(val)) == ESP_OK) ms = atoi(val);
    }
    field_dhcp_result_t r;
    if (!field_ops_probe_dhcp(ms, &r)) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"error\":\"eth not ready\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    char *json = (char *)malloc(2048);
    if (!json) {
        httpd_resp_send_500(req);
        return ESP_OK;
    }
    int pos = snprintf(json, 2048, "{\"ok\":true,\"iface\":\"eth0\",\"ms\":%d,\"servers\":[", r.ms);
    for (int i = 0; i < r.count && i < 8 && pos < 1750; i++) {
        const field_dhcp_server_t *sv = &r.servers[i];
        char sip[20], oip[20], gw[20] = "", mk[20] = "", dns[20] = "", mac[20];
        snprintf(sip, sizeof(sip), "%u.%u.%u.%u", sv->server_ip[0], sv->server_ip[1], sv->server_ip[2], sv->server_ip[3]);
        snprintf(oip, sizeof(oip), "%u.%u.%u.%u", sv->offered_ip[0], sv->offered_ip[1], sv->offered_ip[2], sv->offered_ip[3]);
        if (sv->router[0] | sv->router[1] | sv->router[2] | sv->router[3])
            snprintf(gw, sizeof(gw), "%u.%u.%u.%u", sv->router[0], sv->router[1], sv->router[2], sv->router[3]);
        if (sv->mask[0] | sv->mask[1] | sv->mask[2] | sv->mask[3])
            snprintf(mk, sizeof(mk), "%u.%u.%u.%u", sv->mask[0], sv->mask[1], sv->mask[2], sv->mask[3]);
        if (sv->dns[0] | sv->dns[1] | sv->dns[2] | sv->dns[3])
            snprintf(dns, sizeof(dns), "%u.%u.%u.%u", sv->dns[0], sv->dns[1], sv->dns[2], sv->dns[3]);
        snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                 sv->mac[0], sv->mac[1], sv->mac[2], sv->mac[3], sv->mac[4], sv->mac[5]);
        pos += snprintf(json + pos, 2048 - pos,
            "%s{\"serverIp\":\"%s\",\"mac\":\"%s\",\"offeredIp\":\"%s\",\"router\":\"%s\",\"subnetMask\":\"%s\",\"dns\":\"%s\",\"leaseSec\":%lu}",
            i > 0 ? "," : "", sip, mac, oip, gw, mk, dns, (unsigned long)sv->lease_sec);
    }
    pos += snprintf(json + pos, 2048 - pos, "]}");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, json, pos);
    free(json);
    return ESP_OK;
}

static esp_err_t api_probe_arp_handler(httpd_req_t *req) {
    char qbuf[96], ip_str[32] = "";
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK) {
        httpd_query_key_value(qbuf, "ip", ip_str, sizeof(ip_str));
    }
    unsigned int a = 0, b = 0, c = 0, d = 0;
    if (sscanf(ip_str, "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || a > 255 || b > 255 || c > 255 || d > 255) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"error\":\"invalid ip\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    uint8_t tip[4] = {(uint8_t)a, (uint8_t)b, (uint8_t)c, (uint8_t)d};
    field_arp_result_t r;
    if (!field_ops_probe_arp(tip, 600, &r)) {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"error\":\"eth not ready\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    char json[512];
    int pos = snprintf(json, sizeof(json), "{\"ok\":true,\"iface\":\"eth0\",\"ip\":\"%u.%u.%u.%u\",\"count\":%d,\"conflict\":%s,\"replies\":[",
                       a, b, c, d, r.count, r.conflict ? "true" : "false");
    for (int i = 0; i < r.count && i < 8 && pos < 460; i++) {
        pos += snprintf(json + pos, sizeof(json) - pos, "%s{\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\",\"ip\":\"%u.%u.%u.%u\"}",
                        i > 0 ? "," : "",
                        r.macs[i][0], r.macs[i][1], r.macs[i][2], r.macs[i][3], r.macs[i][4], r.macs[i][5],
                        a, b, c, d);
    }
    pos += snprintf(json + pos, sizeof(json) - pos, "]}");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, json, pos);
    return ESP_OK;
}

static esp_err_t api_box_mode_handler(httpd_req_t *req) {
    char qbuf[64], mode[16] = "";
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK) {
        httpd_query_key_value(qbuf, "mode", mode, sizeof(mode));
    }
    int om = -1;
    if (strcmp(mode, "l2") == 0 || strcmp(mode, "bridge") == 0) om = 0;
    else if (strcmp(mode, "nat") == 0 || strcmp(mode, "share") == 0) om = 1;
    if (om < 0) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"error\":\"invalid mode\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    if (om == 1 && (!sta_ssid || sta_ssid[0] == '\0')) {
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"ok\":false,\"error\":\"hotspot SSID not configured\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }
    set_config_param_int("op_mode", om);
    op_mode = om;
    char resp[96];
    int n = snprintf(resp, sizeof(resp), "{\"ok\":true,\"mode\":\"%s\",\"applying\":true}", om == 1 ? "nat" : "l2");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, resp, n);
    esp_timer_start_once(restart_timer, 500000);
    return ESP_OK;
}

static httpd_uri_t api_probe_loopp = { .uri = "/api/probe/loop", .method = HTTP_GET, .handler = api_probe_loop_handler };
static httpd_uri_t api_probe_dhcpp = { .uri = "/api/probe/dhcp", .method = HTTP_GET, .handler = api_probe_dhcp_handler };
static httpd_uri_t api_probe_arpp  = { .uri = "/api/probe/arp",  .method = HTTP_GET, .handler = api_probe_arp_handler  };
static httpd_uri_t api_box_modep   = { .uri = "/api/box/mode",   .method = HTTP_GET, .handler = api_box_mode_handler   };

static httpd_uri_t indexp = {
    .uri       = "/",
    .method    = HTTP_GET,
    .handler   = index_get_handler,
};

static httpd_uri_t index_post = {
    .uri       = "/",
    .method    = HTTP_POST,
    .handler   = index_post_handler,
};

/* Bridge Config page GET handler */
static esp_err_t config_get_handler(httpd_req_t *req)
{
    /* Check authentication if password protection is enabled */
    bool password_protection_enabled = is_web_password_set();

    if (password_protection_enabled && !is_authenticated(req)) {
        { char _ip[16]; ESP_LOGW(TAG, "Unauthenticated access to /config from %s", get_client_ip(req, _ip, sizeof(_ip))); }
        /* Redirect to index page with auth_required flag */
        httpd_resp_set_status(req, "303 See Other");
        httpd_resp_set_hdr(req, "Location", "/?auth_required=1");
        httpd_resp_send(req, NULL, 0);
        return ESP_OK;
    }

    char*  buf;
    size_t buf_len;

    /* Read URL query string length and allocate memory for length + 1 */
    buf_len = httpd_req_get_url_query_len(req) + 1;
    if (buf_len > 1) {
        buf = malloc(buf_len);
        if (buf == NULL) {
            ESP_LOGE(TAG, "Failed to allocate memory for query string");
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
            return ESP_ERR_NO_MEM;
        }
        if (httpd_req_get_url_query_str(req, buf, buf_len) == ESP_OK) {
            ESP_LOGI(TAG, "Found URL query => %s", buf);
            char param1[64];
            char param2[64];
            char param5[64];
            char reset_param[16];

            if (httpd_query_key_value(buf, "reset", reset_param, sizeof(reset_param)) == ESP_OK) {
                esp_timer_start_once(restart_timer, 500000);
            }

            /* Handle disable interface button */
            if (strstr(buf, "disable_interface=") != NULL) {
                ESP_LOGI(TAG, "Disabling web interface");
                if (set_config_param_str("web_disabled", "1") == ESP_OK) {
                    ESP_LOGI(TAG, "Web interface disabled. Use 'web_ui enable' command via serial to re-enable.");
                }
                esp_timer_start_once(restart_timer, 500000);
            }

            /* Handle AP settings */
            if (httpd_query_key_value(buf, "ap_ssid", param1, sizeof(param1)) == ESP_OK) {
                ESP_LOGI(TAG, "Found URL query parameter => ap_ssid=%s", param1);
                preprocess_string(param1);
                if (httpd_query_key_value(buf, "ap_password", param2, sizeof(param2)) == ESP_OK) {
                    preprocess_string(param2);

                    // "Open network" checkbox overrides password to empty
                    {
                        char open_val[4] = "";
                        if (httpd_query_key_value(buf, "ap_open", open_val, sizeof(open_val)) == ESP_OK) {
                            param2[0] = '\0';
                        } else if (strlen(param2) == 0) {
                            // Keep existing password if field was left empty
                            strlcpy(param2, ap_passwd, sizeof(param2));
                        }
                    }

                    // Set SSID and password
                    int argc = 3;
                    char* argv[3];
                    argv[0] = "set_ap";
                    argv[1] = param1;
                    argv[2] = param2;
                    set_ap(argc, argv);

                    // Handle AP hidden SSID setting
                    {
                        int hidden_val = 0;
                        if (httpd_query_key_value(buf, "ap_hidden", param5, sizeof(param5)) == ESP_OK) {
                            hidden_val = 1;
                        }
                        set_config_param_int("ap_hidden", hidden_val);
                        ap_ssid_hidden = (uint8_t)hidden_val;
                    }

                    // Handle AP auth mode setting
                    if (httpd_query_key_value(buf, "ap_auth", param5, sizeof(param5)) == ESP_OK) {
                        int auth_val = atoi(param5);
                        if (auth_val >= 0 && auth_val <= 2) {
                            set_config_param_int("ap_authmode", auth_val);
                            ap_authmode = (uint8_t)auth_val;
                        }
                    }

                    // Handle AP channel setting
                    if (httpd_query_key_value(buf, "ap_channel", param5, sizeof(param5)) == ESP_OK) {
                        int channel_val = atoi(param5);
                        wifi_country_t _ci2;
                        int max_ch = 13;
                        if (esp_wifi_get_country(&_ci2) == ESP_OK) {
                            max_ch = _ci2.schan + _ci2.nchan - 1;
                        }
                        if (channel_val >= 0 && channel_val <= max_ch) {
                            set_config_param_int("ap_channel", channel_val);
                            ap_channel = (uint8_t)channel_val;
                        }
                    }

                    // Handle WiFi country code setting
                    if (httpd_query_key_value(buf, "wifi_cc", param5, sizeof(param5)) == ESP_OK) {
                        if (strlen(param5) == 2) {
                            char upper[3];
                            upper[0] = toupper((unsigned char)param5[0]);
                            upper[1] = toupper((unsigned char)param5[1]);
                            upper[2] = '\0';
                            set_config_param_str("wifi_cc", upper);
                            wifi_country_code[0] = upper[0];
                            wifi_country_code[1] = upper[1];
                            wifi_country_code[2] = '\0';
                            esp_wifi_set_country_code(wifi_country_code, true);
                        }
                    }

                    // Handle AP enabled checkbox (unchecked = absent = disabled)
                    {
                        char ap_en_val[4] = "";
                        int ap_enabled = (httpd_query_key_value(buf, "ap_enable", ap_en_val, sizeof(ap_en_val)) == ESP_OK) ? 1 : 0;
                        ap_disabled = !ap_enabled;
                        set_config_param_int("ap_disabled", ap_disabled ? 1 : 0);
                    }

                    esp_timer_start_once(restart_timer, 500000);
                }
            }

            /* Handle hostname setting */
            if (httpd_query_key_value(buf, "hostname", param1, sizeof(param1)) == ESP_OK) {
                preprocess_string(param1);
                if (strlen(param1) > 0) {
                    set_config_param_str("hostname", param1);
                    free(hostname);
                    hostname = strdup(param1);
                    ESP_LOGI(TAG, "Hostname set to: %s", param1);
                }
                esp_timer_start_once(restart_timer, 500000);
            }

            /* Handle PCAP settings */
            if (httpd_query_key_value(buf, "pcap_save", param1, sizeof(param1)) == ESP_OK) {
                if (httpd_query_key_value(buf, "pcap_enabled", param1, sizeof(param1)) == ESP_OK) {
                    int enabled = atoi(param1);
                    pcap_set_mode(enabled ? PCAP_MODE_PROMISCUOUS : PCAP_MODE_OFF);
                }
                if (httpd_query_key_value(buf, "pcap_snaplen", param1, sizeof(param1)) == ESP_OK) {
                    int snaplen = atoi(param1);
                    if (snaplen >= 64 && snaplen <= 1600) pcap_set_snaplen((uint16_t)snaplen);
                }
                ESP_LOGI(TAG, "PCAP settings saved via web");
                free(buf);
                httpd_resp_set_status(req, "303 See Other");
                httpd_resp_set_hdr(req, "Location", "/config");
                httpd_resp_send(req, NULL, 0);
                return ESP_OK;
            }

            /* Handle Remote Console settings (single form) */
            if (httpd_query_key_value(buf, "rc_save", param1, sizeof(param1)) == ESP_OK) {
                /* Enable/disable */
                if (httpd_query_key_value(buf, "rc_enabled", param1, sizeof(param1)) == ESP_OK) {
                    preprocess_string(param1);
                    if (strcmp(param1, "1") == 0) {
                        if (remote_console_enable() == ESP_ERR_INVALID_STATE) {
                            ESP_LOGW(TAG, "Remote console not enabled: no password set");
                        }
                    } else {
                        remote_console_disable();
                    }
                }
                /* Port */
                if (httpd_query_key_value(buf, "rc_port", param1, sizeof(param1)) == ESP_OK) {
                    preprocess_string(param1);
                    int port = atoi(param1);
                    if (port >= 1 && port <= 65535) {
                        remote_console_set_port((uint16_t)port);
                    }
                }
                /* Bind interfaces (checkboxes: absent = unchecked) */
                uint8_t bind = 0;
                if (httpd_query_key_value(buf, "rc_bind_ap", param1, sizeof(param1)) == ESP_OK) bind |= RC_BIND_AP;
                if (httpd_query_key_value(buf, "rc_bind_eth", param1, sizeof(param1)) == ESP_OK) bind |= RC_BIND_ETH;
                if (bind == 0) bind = RC_BIND_AP;
                remote_console_set_bind(bind);
                /* Timeout */
                if (httpd_query_key_value(buf, "rc_timeout", param1, sizeof(param1)) == ESP_OK) {
                    preprocess_string(param1);
                    int timeout = atoi(param1);
                    if (timeout >= 0) {
                        remote_console_set_timeout((uint32_t)timeout);
                    }
                }
                ESP_LOGI(TAG, "Remote console settings saved via web");
                free(buf);
                httpd_resp_set_status(req, "303 See Other");
                httpd_resp_set_hdr(req, "Location", "/config");
                httpd_resp_send(req, NULL, 0);
                return ESP_OK;
            }

            /* Handle Remote Console kick */
            if (httpd_query_key_value(buf, "rc_kick", param1, sizeof(param1)) == ESP_OK) {
                remote_console_kick();
                ESP_LOGI(TAG, "Remote console session kicked via web");
                free(buf);
                httpd_resp_set_status(req, "303 See Other");
                httpd_resp_set_hdr(req, "Location", "/config");
                httpd_resp_send(req, NULL, 0);
                return ESP_OK;
            }

            /* Handle Field-Ops Dual Mode & Auto Fallback DHCP settings */
            if (httpd_query_key_value(buf, "field_save", param1, sizeof(param1)) == ESP_OK) {
                if (httpd_query_key_value(buf, "auto_dhcp", param1, sizeof(param1)) == ESP_OK) {
                    int ad = atoi(param1) != 0 ? 1 : 0;
                    set_config_param_int("auto_dhcp", ad);
                    auto_dhcp_enabled = (ad != 0);
                }
                if (httpd_query_key_value(buf, "sta_ssid", param1, sizeof(param1)) == ESP_OK) {
                    preprocess_string(param1);
                    set_config_param_str("sta_ssid", param1);
                    free(sta_ssid);
                    sta_ssid = strdup(param1);
                }
                if (httpd_query_key_value(buf, "sta_passwd", param1, sizeof(param1)) == ESP_OK) {
                    preprocess_string(param1);
                    if (param1[0] != '\0') {
                        set_config_param_str("sta_passwd", param1);
                        free(sta_passwd);
                        sta_passwd = strdup(param1);
                    }
                }
                if (httpd_query_key_value(buf, "op_mode", param1, sizeof(param1)) == ESP_OK) {
                    int om = atoi(param1) == 1 ? 1 : 0;
                    if (om == 1 && (!sta_ssid || sta_ssid[0] == '\0')) {
                        om = 0;
                        ESP_LOGW(TAG, "Hotspot Share mode requires Hotspot SSID; keeping Bridge mode");
                    }
                    set_config_param_int("op_mode", om);
                    op_mode = om;
                }
                ESP_LOGI(TAG, "Field Ops settings saved via web (mode=%d, auto_dhcp=%d)", op_mode, auto_dhcp_enabled ? 1 : 0);
                esp_timer_start_once(restart_timer, 500000);
                free(buf);
                httpd_resp_set_status(req, "303 See Other");
                httpd_resp_set_hdr(req, "Location", "/config");
                httpd_resp_send(req, NULL, 0);
                return ESP_OK;
            }

        }
        free(buf);
    }

    /* Escape into a stack buffer and release the heap copy immediately.
     * Holding an html_escape() allocation across the chunked render below would
     * leak it whenever a SEND_CHUNK bails out on a dead client. */
    char safe_ap_ssid[200];
    html_escape_to(safe_ap_ssid, sizeof(safe_ap_ssid), ap_ssid);

    // Remote Console state
    remote_console_config_t rc_config;
    remote_console_status_t rc_status;
    remote_console_get_config(&rc_config);
    remote_console_get_status(&rc_status);

    const char* rc_enabled_checked = rc_config.enabled ? "checked" : "";
    const char* rc_disabled_checked = rc_config.enabled ? "" : "checked";

    const char* rc_status_color;
    const char* rc_status_text;
    const char* rc_kick_section = "";
    char rc_kick_buf[200] = "";

    switch (rc_status.state) {
        case RC_STATE_DISABLED:
            rc_status_color = "#888";
            rc_status_text = "Disabled";
            break;
        case RC_STATE_LISTENING:
            rc_status_color = "#4caf50";
            rc_status_text = "Listening";
            break;
        case RC_STATE_AUTH_WAIT:
            rc_status_color = "#ffc107";
            rc_status_text = "Authenticating...";
            break;
        case RC_STATE_ACTIVE:
            rc_status_color = "#ffb300";
            rc_status_text = rc_status.client_ip;
            snprintf(rc_kick_buf, sizeof(rc_kick_buf),
                " <a href='/config?rc_kick=1' style='margin-left: 0.5rem; padding: 0.2rem 0.6rem; background: #f44336; color: #fff; border-radius: 4px; text-decoration: none; font-size: 0.8rem;'>Kick</a>");
            rc_kick_section = rc_kick_buf;
            break;
        default:
            rc_status_color = "#888";
            rc_status_text = "Unknown";
            break;
    }

    const char* rc_ap_chk = (rc_config.bind & RC_BIND_AP) ? "checked" : "";
    const char* rc_eth_chk = (rc_config.bind & RC_BIND_ETH) ? "checked" : "";

    const char* ap_en_checked = !ap_disabled ? "checked" : "";
    const char* ap_open_checked = (strlen(ap_passwd) == 0) ? "checked" : "";
    const char* ap_hidden_checked = ap_ssid_hidden ? "checked" : "";

    /* Reusable buffer for building sections */
    char section[2048];

    /* --- Begin chunked response --- */

    /* Chunk 1: Page header (styles) */
    SEND_CHUNK(req, CONFIG_CHUNK_HEAD, HTTPD_RESP_USE_STRLEN);

    /* Chunk 2: Logout button (if authenticated) */
    if (session_active && password_protection_enabled) {
        SEND_CHUNK(req,
            "<a href='/?logout=1' class='pill-btn pill-red' data-i18n='logout'>Logout</a>",
            HTTPD_RESP_USE_STRLEN);
    }

    /* Chunk 3: JavaScript */
    SEND_CHUNK(req, CONFIG_CHUNK_SCRIPT, HTTPD_RESP_USE_STRLEN);

    /* Chunk 4: Field Ops Dual Mode & Auto Fallback DHCP (Top / Primary) */
    {
        char safe_sta_ssid[128] = "";
        if (sta_ssid && sta_ssid[0]) html_escape_to(safe_sta_ssid, sizeof(safe_sta_ssid), sta_ssid);
        snprintf(section, sizeof(section), CONFIG_CHUNK_FIELD_OPS,
            op_mode == 0 ? "checked" : "",
            op_mode == 1 ? "checked" : "",
            auto_dhcp_enabled ? "checked" : "",
            auto_dhcp_enabled ? "" : "checked",
            safe_sta_ssid);
        SEND_CHUNK(req, section, HTTPD_RESP_USE_STRLEN);
    }

    /* Chunk 5: AP Settings */
    wifi_country_t _ci;
    int max_channel = 13;
    if (esp_wifi_get_country(&_ci) == ESP_OK) {
        max_channel = _ci.schan + _ci.nchan - 1;
    }
    const char* auth_sel0 = (ap_authmode == 0) ? "selected" : "";
    const char* auth_sel1 = (ap_authmode == 1) ? "selected" : "";
    const char* auth_sel2 = (ap_authmode == 2) ? "selected" : "";
    snprintf(section, sizeof(section), CONFIG_CHUNK_AP,
        safe_ap_ssid, max_channel, (int)ap_channel, wifi_country_code,
        auth_sel0, auth_sel1, auth_sel2,
        ap_en_checked, ap_open_checked, ap_hidden_checked);
    SEND_CHUNK(req, section, HTTPD_RESP_USE_STRLEN);

    /* Chunk 6: Device management (OTA + Reboot) */
    SEND_CHUNK(req, CONFIG_CHUNK_TAIL, HTTPD_RESP_USE_STRLEN);

    {
        const esp_partition_t *running = esp_ota_get_running_partition();
        const esp_app_desc_t *app_desc = esp_app_get_description();
        snprintf(section, sizeof(section),
            "<table>"
            "<tr><td>Running</td><td>%s</td></tr>"
            "<tr><td>Version</td><td>%s</td></tr>"
            "<tr><td>Built</td><td>%s %s</td></tr>"
            "</table>",
            running ? running->label : "unknown",
            app_desc ? app_desc->version : "unknown",
            app_desc ? app_desc->date : "", app_desc ? app_desc->time : "");
        SEND_CHUNK(req, section, HTTPD_RESP_USE_STRLEN);
    }

    SEND_CHUNK(req, CONFIG_CHUNK_TAIL2, HTTPD_RESP_USE_STRLEN);

    /* Chunk 7: Collapsible Advanced & Diagnostics (PCAP, SSH, Hostname, Danger Zone) */
    SEND_CHUNK(req, CONFIG_CHUNK_ADV_START, HTTPD_RESP_USE_STRLEN);

    {
        pcap_capture_mode_t pcap_mode = pcap_get_mode();
        const char *pcap_on_chk = (pcap_mode != PCAP_MODE_OFF) ? "checked" : "";
        const char *pcap_off_chk = (pcap_mode == PCAP_MODE_OFF) ? "checked" : "";

        /* Get current bridge IP for the hint text */
        char bridge_ip_str[16] = "bridge-ip";
        if (br_netif) {
            esp_netif_ip_info_t ip_info;
            if (esp_netif_get_ip_info(br_netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
                snprintf(bridge_ip_str, sizeof(bridge_ip_str), IPSTR, IP2STR(&ip_info.ip));
            }
        } else if (my_ip != 0) {
            esp_ip4_addr_t addr;
            addr.addr = my_ip;
            snprintf(bridge_ip_str, sizeof(bridge_ip_str), IPSTR, IP2STR(&addr));
        }

        snprintf(section, sizeof(section), CONFIG_CHUNK_PCAP,
            pcap_on_chk, pcap_off_chk, (int)pcap_get_snaplen(),
            bridge_ip_str);
        SEND_CHUNK(req, section, HTTPD_RESP_USE_STRLEN);
    }

    char rc_fp[64];
    remote_console_get_hostkey_fingerprint(rc_fp, sizeof(rc_fp));
    snprintf(section, sizeof(section), CONFIG_CHUNK_RC,
        rc_enabled_checked, rc_disabled_checked,
        rc_status_color, rc_status_text, rc_kick_section,
        rc_config.port,
        rc_ap_chk, rc_eth_chk,
        (unsigned long)rc_config.idle_timeout_sec, rc_fp);
    SEND_CHUNK(req, section, HTTPD_RESP_USE_STRLEN);

    snprintf(section, sizeof(section), CONFIG_CHUNK_HOSTNAME,
        hostname, hostname);
    SEND_CHUNK(req, section, HTTPD_RESP_USE_STRLEN);

    SEND_CHUNK(req, CONFIG_CHUNK_DANGER, HTTPD_RESP_USE_STRLEN);
    SEND_CHUNK(req, CONFIG_CHUNK_ADV_END, HTTPD_RESP_USE_STRLEN);

    /* Chunk 8: Footer */
    SEND_CHUNK(req, CONFIG_CHUNK_FOOTER, HTTPD_RESP_USE_STRLEN);

    /* End chunked response */
    SEND_CHUNK(req, NULL, 0);

    /* No cleanup needed: safe_ap_ssid lives in a stack buffer (the heap copy
     * was freed before streaming began). */
    return ESP_OK;
}

static httpd_uri_t configp = {
    .uri       = "/config",
    .method    = HTTP_GET,
    .handler   = config_get_handler,
};

/* Called by httpd for every accepted connection. */
static esp_err_t http_open_fn(httpd_handle_t hd, int sockfd)
{
    /* Enable TCP keepalive on every accepted connection.  A client that leaves
     * WiFi without closing leaves the socket in ESTABLISHED forever; without
     * probes lwIP never notices and the socket (and its few KB of buffers) leaks
     * until the table fills.  With keepalive the dead peer is detected and the
     * socket torn down automatically.  ~30 s idle, then 3 probes 5 s apart. */
    int ka = 1, ka_idle = 30, ka_intvl = 5, ka_cnt = 3;
    setsockopt(sockfd, SOL_SOCKET, SO_KEEPALIVE, &ka, sizeof(ka));
    setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPIDLE, &ka_idle, sizeof(ka_idle));
    setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPINTVL, &ka_intvl, sizeof(ka_intvl));
    setsockopt(sockfd, IPPROTO_TCP, TCP_KEEPCNT, &ka_cnt, sizeof(ka_cnt));
    return ESP_OK;
}

httpd_handle_t start_webserver(uint16_t port)
{
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = port;
    config.stack_size = 16384;
    config.max_uri_handlers = 16;
    config.max_uri_len = 1024;
    config.open_fn = http_open_fn;
    /* Fail a stalled send/recv fast (default 5s) so an abandoned connection
     * frees its socket and buffers quickly instead of pinning them; paired
     * with the SEND_CHUNK bail-out, a dead client costs ~one timeout total. */
    config.send_wait_timeout = 5;
    config.recv_wait_timeout = 5;
    /* A WiFi client that just walks out of range never sends a TCP FIN, so its
     * connections sit in httpd's socket table forever, each pinning a netconn +
     * PCB + pbufs (the few-KB-per-disconnect leak).  After a few rounds the table
     * fills and accept() fails with ENFILE (errno 23).  lru_purge_enable lets
     * httpd close the least-recently-used connection to admit a new one, so the
     * server always recovers; the keepalive probes set in http_open_fn reap the
     * dead sockets proactively before it ever comes to that. */
    config.lru_purge_enable = true;

    esp_timer_create(&restart_timer_args, &restart_timer);

    // Start the httpd server
    ESP_LOGI(TAG, "Starting server on port: '%d'", config.server_port);
    if (httpd_start(&server, &config) == ESP_OK) {
        // Set URI handlers
        ESP_LOGI(TAG, "Registering URI handlers");
        httpd_register_uri_handler(server, &indexp);
        httpd_register_uri_handler(server, &index_post);
        httpd_register_uri_handler(server, &configp);
        httpd_register_uri_handler(server, &favicon_uri);
        httpd_register_uri_handler(server, &ota_uploadp);
        httpd_register_uri_handler(server, &factory_resetp);
        httpd_register_uri_handler(server, &api_fieldp);
        httpd_register_uri_handler(server, &api_probe_loopp);
        httpd_register_uri_handler(server, &api_probe_dhcpp);
        httpd_register_uri_handler(server, &api_probe_arpp);
        httpd_register_uri_handler(server, &api_box_modep);

        return server;
    }

    ESP_LOGI(TAG, "Error starting server!");
    return NULL;
}

static void stop_webserver(httpd_handle_t server)
{
    // Stop the httpd server
    httpd_stop(server);
}
