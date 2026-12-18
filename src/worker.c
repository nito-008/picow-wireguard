// HTTPS only. The two Worker modes use separate endpoints and credentials.
// No Cloudflare API credentials or WireGuard keys are sent by the Pico.
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "lwip/altcp_tls.h"
#include "lwip/dns.h"
#include "lwip/sys.h"
#include "mbedtls/ssl.h"
#ifdef ENABLE_CONNECT
#include "connect.h"
#include "tunnel.h"
#define WORKER_PATH "/poll"
#define PERIOD_MS 10000
#define RETRY_MS 15000
#else
#include "ddns.h"
#define WORKER_PATH "/update"
#define PERIOD_MS 3600000
#define RETRY_MS 300000
#endif

static struct altcp_tls_config *tls;
static struct altcp_pcb *client;
static enum {IDLE, RESOLVING, RESOLVED, NETWORK, FINISHED} state;
static ip_addr_t source, remote;
static uint32_t started, delay_ms;
static char headers[1536];
static unsigned replies;
static const char *phase;
#ifdef ENABLE_CONNECT
static char peer_address[46];
#endif
static unsigned used;
static bool ok;

static void resolved(const char *name, const ip_addr_t *addr, void *arg) {
    (void)name; (void)arg;
    if (state != RESOLVING) return;
    if (!addr || !IP_IS_V6(addr) || !ip6_addr_isglobal(ip_2_ip6(addr))) {
        state = FINISHED;
        return;
    }
    phase = "setup";
    remote = *addr;
    state = RESOLVED;
}

static void disconnected(void *arg, err_t err) {
    (void)arg; (void)err;
    client = NULL;
    state = FINISHED;
}

static err_t receive(void *arg, struct altcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg;
    if (!p) {
        state = FINISHED;
        return ERR_OK;
    }
    if (state != FINISHED) {
        unsigned room = sizeof headers - 1 - used;
        unsigned take = p->tot_len < room ? p->tot_len : room;
        used += pbuf_copy_partial(p, headers + used, take, 0);
        headers[used] = 0;
        char *end = strstr(headers, "\r\n\r\n");
        if (err != ERR_OK || end || used == sizeof headers - 1) {
            state = FINISHED;
            if (err == ERR_OK && end && used >= 13 &&
                (!memcmp(headers, "HTTP/1.1 ", 9) || !memcmp(headers, "HTTP/1.0 ", 9))) {
                ok = !memcmp(headers + 9, "204 ", 4);
#ifdef ENABLE_CONNECT
                if (!memcmp(headers + 9, "200 ", 4)) {
                    *end = 0;
                    const char *prefix = "X-Pico-Peer:";
                    for (char *h = strstr(headers, "\r\n"); h; h = strstr(h, "\r\n")) {
                        h += 2;
                        if (lwip_strnicmp(h, prefix, strlen(prefix))) continue;
                        h += strlen(prefix);
                        while (*h == ' ' || *h == '\t') ++h;
                        size_t n = strcspn(h, "\r\n");
                        if (n && n < sizeof peer_address &&
                            n == strspn(h, "0123456789abcdefABCDEF:")) {
                            memcpy(peer_address, h, n);
                            peer_address[n] = 0;
                            ok = true;
                        }
                        break;
                    }
                }
#endif
            }
        }
    }
    altcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static err_t connected(void *arg, struct altcp_pcb *pcb, err_t err) {
    (void)arg;
    phase = "http";
    static const char request[] = "POST " WORKER_PATH " HTTP/1.1\r\nHost: " WORKER_HOST
        "\r\nUser-Agent: PicoW/1.0\r\nAuthorization: Bearer " WORKER_KEY "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    if (err != ERR_OK || mbedtls_ssl_get_verify_result(altcp_tls_context(pcb)) != 0 ||
        altcp_write(pcb, request, sizeof request - 1, TCP_WRITE_FLAG_COPY) != ERR_OK ||
        altcp_output(pcb) != ERR_OK)
        state = FINISHED;
    return ERR_OK;
}

static bool start_tls(void) {
    if (!tls) tls = altcp_tls_create_config_client(roots, sizeof roots);
    if (!tls) return false;
    client = altcp_tls_new(tls, IPADDR_TYPE_V6);
    if (!client) return false;
    phase = "tls";
    altcp_err(client, disconnected);
    altcp_recv(client, receive);
    return mbedtls_ssl_set_hostname(altcp_tls_context(client), WORKER_HOST) == 0 &&
           altcp_bind(client, &source, 0) == ERR_OK &&
           altcp_connect(client, &remote, 443, connected) == ERR_OK;
}

void worker_poll(const ip6_addr_t *addr) {
    uint32_t now = sys_now();
    if (state == IDLE) {
        if (!addr || (delay_ms && (now - started < delay_ms) &&
                      ip6_addr_cmp(addr, ip_2_ip6(&source)))) return;
        started = now;
        ok = false;
        used = 0;
#ifdef ENABLE_CONNECT
        peer_address[0] = 0;
#endif
        ip_addr_copy_from_ip6(source, *addr);
        phase = "dns";
        state = RESOLVING;
        ip_addr_t ip;
        err_t result = dns_gethostbyname_addrtype(WORKER_HOST, &ip, resolved, NULL, LWIP_DNS_ADDRTYPE_IPV6);
        if (result == ERR_OK) resolved(NULL, &ip, NULL);
        else if (result != ERR_INPROGRESS) state = FINISHED;
    }
    // lwIP completes or times out its asynchronous DNS request via resolved().
    if (state == RESOLVED) {
        state = NETWORK;
        if (!start_tls()) state = FINISHED;
    }
    if (state == NETWORK && (now - started > 30000 || !addr)) state = FINISHED;
    // Release the TLS connection outside lwIP's receive callback.
    if (state == FINISHED) {
        if (client) {
            if (altcp_close(client) != ERR_OK) altcp_abort(client);
            client = NULL;
        }
        delay_ms = ok ? PERIOD_MS : RETRY_MS;
        started = now;
        if (ok) {
            ++replies;
            printf("Worker ready %u\n", replies);
#ifdef ENABLE_CONNECT
            if (*peer_address && !tunnel_invite(peer_address)) puts("WG invitation declined");
            memset(peer_address, 0, sizeof peer_address);
#endif
        } else {
            printf("Worker failed phase=%s bytes=%u\n", phase, used);
        }
        state = IDLE;
    }
}
