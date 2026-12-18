#include "tunnel.h"
#include <stdio.h>
#include <string.h>
#include "lwip/ip.h"
#include "lwip/sys.h"
#include "lwip/udp.h"
#include "lwip/tcp.h"

// One paired phone and one physical target. No general LAN forwarding.
static struct netif *lan, *vpn;
static struct udp_pcb *sender;
static uint8_t magic[6 + 16 * 6];
static ip_addr_t phone;
static uint32_t last_wake;
static bool sent;

static bool wake(void) {
    uint32_t now = sys_now();
    if (sent && now - last_wake < 3000) return true; // Coalesce app retries.
    if (!netif_is_link_up(lan) || ip4_addr_isany_val(*netif_ip4_addr(lan))) return false;
    ip_addr_t broadcast;
    ip_addr_set_ip4_u32(&broadcast, netif_ip4_addr(lan)->addr | ~netif_ip4_netmask(lan)->addr);
    if (!ip4_addr_isbroadcast(ip_2_ip4(&broadcast), lan)) return false;
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, sizeof magic, PBUF_RAM);
    if (!p) return false;
    err_t err = pbuf_take(p, magic, sizeof magic);
    if (err == ERR_OK) err = udp_sendto_if(sender, p, &broadcast, 9, lan);
    pbuf_free(p);
    if (err != ERR_OK) return false;
    last_wake = now;
    sent = true;
    puts("WoL packet sent");
    return true;
}

static void receive_magic(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                          const ip_addr_t *addr, u16_t port) {
    (void)arg; (void)pcb; (void)port;
    if (ip_current_input_netif() == vpn && ip_addr_eq(addr, &phone) &&
        p->tot_len == sizeof magic && pbuf_memcmp(p, 0, magic, sizeof magic) == 0)
        wake();
    pbuf_free(p);
}

#define HEADERS "Connection: close\r\nCache-Control: no-store\r\n" \
    "Content-Security-Policy: default-src 'none'; frame-ancestors 'none'; form-action 'self'\r\n" \
    "Content-Type: text/html; charset=utf-8\r\n\r\n"
static const char page[] = "HTTP/1.0 200 OK\r\n" HEADERS
    "<!doctype html><html lang=ja><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Pico W</title><h1>Wake on LAN</h1>"
    "<form method=post action=/wake><button>PCを起動</button></form></html>";
static const char success[] = "HTTP/1.0 200 OK\r\n" HEADERS
    "<!doctype html><html lang=ja><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Pico W</title><p>起動信号を送信しました。</p><a href=/>戻る</a></html>";
static const char failed[] = "HTTP/1.0 503 Unavailable\r\n" HEADERS "LAN unavailable";
static const char denied[] = "HTTP/1.0 403 Forbidden\r\n" HEADERS "Request refused";

struct request {
    size_t used;
    bool busy;
    char data[2048];
};
static struct request requests[2];

static void release(void *arg, err_t err) {
    (void)err;
    ((struct request *)arg)->busy = false;
}
static err_t close_http(struct tcp_pcb *pcb, struct request *req) {
    tcp_arg(pcb, NULL);
    tcp_err(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_poll(pcb, NULL, 0);
    req->busy = false;
    if (tcp_close(pcb) != ERR_OK) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    return ERR_OK;
}
static err_t expire(void *arg, struct tcp_pcb *pcb) {
    return close_http(pcb, arg);
}
static err_t receive_http(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    struct request *req = arg;
    if (!p) return close_http(pcb, req);
    bool accept = err == ERR_OK && p->tot_len < sizeof req->data - req->used &&
                  ip_current_input_netif() == vpn;
    if (accept) {
        req->used += pbuf_copy_partial(p, req->data + req->used, p->tot_len, 0);
        req->data[req->used] = 0;
    }
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    const char *reply = denied;
    const char *s = req->data;
    if (accept) {
        if (!strstr(s, "\r\n\r\n")) return ERR_OK;
        tunnel_note_http();
        // Only accept browser form submissions from the Pico page itself.
        if (!strncmp(s, "GET / HTTP/1.", 13)) reply = page;
        else if (!strncmp(s, "POST /wake HTTP/1.", 18) &&
                 strstr(s, "\r\nHost: " PICO_IP "\r\n") &&
                 strstr(s, "\r\nOrigin: http://" PICO_IP "\r\n") &&
                 strstr(s, "\r\nContent-Length: 0\r\n") &&
                 strstr(s, "\r\n\r\n") + 4 == s + req->used)
            reply = wake() ? success : failed;
    }
    if (tcp_write(pcb, reply, (u16_t)strlen(reply), TCP_WRITE_FLAG_COPY) == ERR_OK)
        tcp_output(pcb);
    return close_http(pcb, req);
}
static err_t accept_http(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (!pcb || err != ERR_OK || ip_current_input_netif() != vpn ||
        !ip_addr_eq(&pcb->remote_ip, &phone)) return ERR_VAL;
    for (size_t i = 0; i < sizeof requests / sizeof requests[0]; i++) {
        struct request *req = &requests[i];
        if (req->busy) continue;
        req->busy = true;
        req->used = 0;
        tcp_arg(pcb, req);
        tcp_err(pcb, release);
        tcp_recv(pcb, receive_http);
        tcp_poll(pcb, expire, 12);
        return ERR_OK;
    }
    return ERR_MEM;
}

bool wake_listen(struct netif *wifi, struct netif *tunnel, const uint8_t target[6]) {
    lan = wifi;
    vpn = tunnel;
    memset(magic, 0xff, 6);
    for (int i = 1; i <= 16; ++i) memcpy(magic + 6*i, target, 6);
    ipaddr_aton(PHONE_IP, &phone);
    sender = udp_new_ip_type(IPADDR_TYPE_V4);
    struct udp_pcb *receiver = udp_new_ip_type(IPADDR_TYPE_V4);
    struct tcp_pcb *listener = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!sender || !receiver || !listener) return false;
    ip_set_option(sender, SOF_BROADCAST);
    udp_bind_netif(sender, lan);
    udp_bind_netif(receiver, vpn);
    if (udp_bind(receiver, netif_ip_addr4(vpn), 9) != ERR_OK) return false;
    udp_recv(receiver, receive_magic, NULL);
    tcp_bind_netif(listener, vpn);
    if (tcp_bind(listener, netif_ip_addr4(vpn), 80) != ERR_OK) return false;
    listener = tcp_listen_with_backlog(listener, 2);
    if (!listener) return false;
    tcp_accept(listener, accept_http);
    return true;
}
