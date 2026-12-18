// TLS only. The two Worker modes use separate endpoints and credentials.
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
#define RETRY_MS 2000
#else
#include "ddns.h"
#define WORKER_PATH "/update"
#define PERIOD_MS 3600000
#define RETRY_MS 300000
#endif

static struct altcp_tls_config *tls;
static struct altcp_pcb *client;
static enum {IDLE, RESOLVING, RESOLVED, NETWORK, ONLINE, FINISHED} state;
static ip_addr_t source, remote;
static uint32_t started, delay_ms;
static char headers[1536];
static const char *phase;
static unsigned used;
#ifdef ENABLE_CONNECT
#include "websocket.h"
#include "wireguard-platform.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha1.h"

static struct ws_reader reader;
static char expected[29], pending[37], last_id[37], peer[46];
static uint32_t heartbeat;
static bool awaiting_pong;

static bool upgrade(struct altcp_pcb *pcb) {
    uint8_t nonce[16], digest[20];
    char key[25], challenge[61], request[512];
    size_t len;
    wireguard_random_bytes(nonce, sizeof nonce);
    if (mbedtls_base64_encode((unsigned char *)key, sizeof key, &len, nonce, sizeof nonce)) return false;
    snprintf(challenge, sizeof challenge, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    if (mbedtls_sha1((unsigned char *)challenge, strlen(challenge), digest) ||
        mbedtls_base64_encode((unsigned char *)expected, sizeof expected, &len, digest, sizeof digest))
        return false;
    int n = snprintf(request, sizeof request,
        "GET /ws HTTP/1.1\r\nHost: " WORKER_HOST "\r\nUser-Agent: PicoW/1.0\r\n"
        "Authorization: Bearer " WORKER_KEY "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: %s\r\n\r\n", key);
    return n > 0 && (size_t)n < sizeof request &&
        altcp_write(pcb, request, n, TCP_WRITE_FLAG_COPY) == ERR_OK && altcp_output(pcb) == ERR_OK;
}

static bool send_frame(unsigned op, const char *data, unsigned len) {
    if (len > 125) return false;
    uint8_t frame[131] = {0x80 | op, 0x80 | len};
    wireguard_random_bytes(frame + 2, 4);
    for (unsigned i = 0; i < len; i++) frame[i+6] = data[i] ^ frame[2 + i%4];
    return altcp_write(client, frame, 6 + len, TCP_WRITE_FLAG_COPY) == ERR_OK &&
           altcp_output(client) == ERR_OK;
}

static bool message(unsigned op, const char *data, unsigned n) {
    if (op == 8) {
        if (n != 1) send_frame(8, data, n);
        return false;
    }
    if (op == 9) return send_frame(10, data, n);
    if (op == 10) return true;
    if (!strcmp(data, "PONG")) {
        awaiting_pong = false;
        puts("Worker heartbeat");
        return true;
    }
    if (n <= 44 || n - 44 >= sizeof peer || strncmp(data, "INVITE ", 7) ||
        data[43] != ' ' || strspn(data + 7, "0123456789abcdef-") != 36 ||
        strspn(data + 44, "0123456789abcdefABCDEF:") != n - 44) return false;
    memcpy(pending, data + 7, 36);
    memcpy(peer, data + 44, n - 44 + 1);
    return true;
}

static bool maintain(uint32_t now) {
    if (*pending) {
        if (!strcmp(last_id, pending) || tunnel_invite(peer)) {
            strcpy(last_id, pending);
            char ack[41];
            snprintf(ack, sizeof ack, "ACK %s", pending);
            if (!send_frame(1, ack, 40)) return false;
            puts("Worker invitation acknowledged");
        } else puts("WG invitation declined");
        *pending = 0;
        memset(peer, 0, sizeof peer);
    }
    if (awaiting_pong) return now - heartbeat < 10000;
    if (now - heartbeat >= 25000) {
        heartbeat = now;
        awaiting_pong = true;
        return send_frame(1, "PING", 4);
    }
    return true;
}
#else
static unsigned replies;
static bool ok;
#endif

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
    if (err != ERR_OK) state = FINISHED;
    for (struct pbuf *q = p; q && state != FINISHED; q = q->next) {
        const uint8_t *bytes = q->payload;
        for (unsigned i = 0; i < q->len && state != FINISHED; i++) {
#ifdef ENABLE_CONNECT
            if (state == ONLINE) {
                if (!ws_read(&reader, bytes[i], message)) state = FINISHED;
                continue;
            }
#endif
            if (!bytes[i] || used == sizeof headers - 1) {
                state = FINISHED;
                break;
            }
            headers[used++] = bytes[i];
            if (used < 4 || memcmp(headers + used - 4, "\r\n\r\n", 4)) continue;
            headers[used] = 0;
            state = FINISHED;
#ifdef ENABLE_CONNECT
            if (ws_upgrade(headers, expected)) {
                state = ONLINE;
                phase = "websocket";
                heartbeat = sys_now();
                awaiting_pong = false;
                delay_ms = 0;
                puts("Worker WebSocket connected");
            }
#else
            ok = !strncmp(headers, "HTTP/1.1 204 ", 13) || !strncmp(headers, "HTTP/1.0 204 ", 13);
#endif
        }
    }
    altcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static err_t connected(void *arg, struct altcp_pcb *pcb, err_t err) {
    (void)arg;
    phase = "http";
    puts("Worker TLS connected");
    if (err != ERR_OK || mbedtls_ssl_get_verify_result(altcp_tls_context(pcb)) != 0) {
        state = FINISHED;
        return ERR_OK;
    }
#ifdef ENABLE_CONNECT
    if (!upgrade(pcb)) state = FINISHED;
#else
    static const char request[] = "POST " WORKER_PATH " HTTP/1.1\r\nHost: " WORKER_HOST
        "\r\nUser-Agent: PicoW/1.0\r\nAuthorization: Bearer " WORKER_KEY "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    if (altcp_write(pcb, request, sizeof request - 1, TCP_WRITE_FLAG_COPY) != ERR_OK ||
        altcp_output(pcb) != ERR_OK)
        state = FINISHED;
#endif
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
        used = 0;
#ifdef ENABLE_CONNECT
        memset(&reader, 0, sizeof reader);
        *pending = 0;
#else
        ok = false;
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
#ifdef ENABLE_CONNECT
    if (state == ONLINE && (!addr || !ip6_addr_cmp(addr, ip_2_ip6(&source)) || !maintain(now)))
        state = FINISHED;
#endif
    // Release the TLS connection outside lwIP's receive callback.
    if (state == FINISHED) {
        if (client) {
            if (altcp_close(client) != ERR_OK) altcp_abort(client);
            client = NULL;
        }
        started = now;
#ifdef ENABLE_CONNECT
        delay_ms = !delay_ms ? RETRY_MS : delay_ms < 16000 ? 2 * delay_ms : 30000;
        printf("Worker disconnected phase=%s retry=%u\n", phase, (unsigned)delay_ms);
#else
        delay_ms = ok ? PERIOD_MS : RETRY_MS;
        if (ok) printf("Worker ready %u\n", ++replies);
        else printf("Worker failed phase=%s bytes=%u\n", phase, used);
#endif
        state = IDLE;
    }
}
