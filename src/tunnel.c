#include "tunnel.h"
#include <stdio.h>
#include <string.h>
#include "lwip/ip.h"
#include "lwip/sys.h"
#include "wireguard.h"
#include "wireguardif.h"
#include "wireguard-platform.h"

static struct netif tunnel;
#define QUEUE_SIZE 4
static struct pbuf *pending[QUEUE_SIZE];
static unsigned count;
static u8_t phone_index;
static struct wireguardif_peer peer;
static bool testing, mobile;
static uint32_t started, last_attempt;
#define TEST_PORT 51821
#define TEST_MS 30000u

// USB diagnostics count only traffic to this service. Never retain remote addresses or payloads.
static udp_recv_fn process_packet;
static unsigned received, authenticated, decrypted, web_requests;

static void count_packet(void *arg, struct udp_pcb *pcb, struct pbuf *p,
                         const ip_addr_t *source, u16_t port) {
    ++received;
    process_packet(arg, pcb, p, source, port);
}

static void accepted(struct netif *n, u8_t peer) {
    (void)n; (void)peer;
    ++authenticated;
}

void tunnel_note_http(void) { ++web_requests; }

void tunnel_report(void) {
    printf("WG udp=%u auth=%u inner=%u http=%u\n",
           received, authenticated, decrypted, web_requests);
}

// Decryption runs in an IPv6 UDP callback. Let lwIP finish that input before
// entering the IPv4 stack, which shares the same global ip_current_* state.
static err_t enqueue(struct pbuf *p, struct netif *n) {
    (void)n;
    ++decrypted;
    if (count == QUEUE_SIZE) pbuf_free(p);
    else pending[count++] = p;
    return ERR_OK;
}

// Replace only the ephemeral session. Preserve the anti-replay timestamp,
// original public key and the single allowed IP across USB tests.
static bool reset_peer(void) {
    if (wireguardif_peer_greatest_timestamp(&tunnel, phone_index, peer.greatest_timestamp,
                                          sizeof peer.greatest_timestamp) != ERR_OK ||
        wireguardif_remove_peer(&tunnel, phone_index) != ERR_OK) return false;
    netif_set_link_down(&tunnel);
    return wireguardif_add_peer(&tunnel, &peer, &phone_index) == ERR_OK &&
           phone_index != WIREGUARDIF_INVALID_INDEX;
}

static void stop_test(void) {
    if (!testing) return;
    testing = false;
    puts(reset_peer() ? "WG passive" : "WG reset failed");
}

static void command(const char *line) {
    if (!strcmp(line, "STOP")) {
        stop_test();
        return;
    }
    if (!strcmp(line, "STATS")) {
        tunnel_report();
        return;
    }
    if (strncmp(line, "DIAL ", 5) || !tunnel_invite(line + 5)) {
        puts("WG invalid command");
        return;
    }
    mobile = false;
}

bool tunnel_invite(const char *address) {
    ip_addr_t ip;
    if (!ipaddr_aton(address, &ip) || !IP_IS_V6(&ip) || !ip6_addr_isglobal(ip_2_ip6(&ip)))
        return false;
    if (testing && !mobile) return false;
    if (!reset_peer() || wireguardif_update_endpoint(&tunnel, phone_index, &ip, TEST_PORT) != ERR_OK ||
        wireguardif_connect(&tunnel, phone_index) != ERR_OK) {
        puts("WG dial failed");
        return false;
    }
    started = sys_now();
    last_attempt = 0;
    testing = true;
    mobile = true;
    puts("WG dial started");
    return true;
}

// Read only complete ASCII lines from the USB CDC port. Discard malformed
// or oversized lines in full, including any suffix resembling a command.
void tunnel_console_byte(unsigned char c) {
    static char line[52];
    static size_t used;
    static bool discard;
    if (c == '\n' || c == '\r') {
        if (!discard && used) {
            line[used] = 0;
            command(line);
        }
        used = 0;
        discard = false;
    } else if (c < 32 || c > 126 || used >= sizeof line - 1) {
        discard = true;
    } else if (!discard) {
        line[used++] = (char)c;
    }
}

void tunnel_poll(void) {
    if (testing) {
        struct wireguard_device *device = tunnel.state;
        uint32_t tx = device->peers[phone_index].last_initiation_tx;
        if (tx != last_attempt) {
            puts("WG initiation attempted");
            last_attempt = tx;
        }
        if (mobile && wireguardif_peer_is_up(&tunnel, phone_index, NULL, NULL) == ERR_OK) {
            // Stop automatic retries while preserving the negotiated session.
            device->peers[phone_index].active = false;
            wireguardif_update_endpoint(&tunnel, phone_index, IP6_ADDR_ANY, 0);
            testing = false;
        } else if ((uint32_t)(sys_now() - started) >= TEST_MS) stop_test();
    }
    static bool was_up;
    bool up = wireguardif_peer_is_up(&tunnel, phone_index, NULL, NULL) == ERR_OK;
    if (up != was_up) {
        puts(up ? "WireGuard peer connected" : "WireGuard peer expired");
        was_up = up;
    }
    for (unsigned i = 0; i < count; ++i)
        ip4_input(pending[i], &tunnel);
    count = 0;
}

uint32_t wireguard_sys_now(void) { return sys_now(); }

bool wireguard_is_under_load(void) {
    // Ask for a WireGuard cookie during a burst of handshake requests.
    static uint32_t start;
    static unsigned requests;
    uint32_t now = sys_now();
    if (now - start >= 1000) {
        start = now;
        requests = 0;
    }
    return ++requests > 2;
}

bool tunnel_start(struct netif *wifi, const char *private_key, const char *phone_key,
                  const uint8_t target[6]) {
    ip4_addr_t ip, mask, gateway = {0};
    ip4addr_aton(PICO_IP, &ip);
    ip4addr_aton("255.255.255.0", &mask);
    struct wireguardif_init_data init = {
        .private_key = private_key, .listen_port = WG_PORT, .bind_netif = wifi,
    };
    if (!netif_add(&tunnel, &ip, &mask, &gateway, &init, wireguardif_init, enqueue))
        return false;
    struct wireguard_device *device = tunnel.state;
    struct udp_pcb *listener = device->udp_pcb;
    process_packet = listener->recv;
    udp_recv(listener, count_packet, listener->recv_arg);
    wireguardif_peer_init(&peer);
    peer.public_key = phone_key;
    peer.remote_initiation_accepted = accepted;
    peer.keep_alive = 0; // The phone initiates the connection.
    ipaddr_aton(PHONE_IP, &peer.allowed_ip);
    ipaddr_aton("255.255.255.255", &peer.allowed_mask);
    if (wireguardif_add_peer(&tunnel, &peer, &phone_index) != ERR_OK ||
        phone_index == WIREGUARDIF_INVALID_INDEX) return false;
    netif_set_up(&tunnel);
    return wake_listen(wifi, &tunnel, target);
}
