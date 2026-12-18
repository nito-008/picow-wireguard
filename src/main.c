#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"
#include "pico/rand.h"
#include "hardware/watchdog.h"
#include "mbedtls/ctr_drbg.h"
#include "lwip/apps/sntp.h"
#include "lwip/sys.h"
#include "wireguard-platform.h"
#include "tunnel.h"
#include "secrets.h"

static mbedtls_ctr_drbg_context rng;
static uint64_t epoch_offset;

#ifdef ENABLE_WORKER
void worker_poll(const ip6_addr_t *addr);
mbedtls_ms_time_t mbedtls_ms_time(void) { return (mbedtls_ms_time_t)(time_us_64() / 1000); }
time_t worker_time(time_t *out) {
    time_t t = (time_t)((epoch_offset + time_us_64()) / 1000000);
    if (out) *out = t;
    return t;
}
#endif

// Mix fresh Pico entropy with a distinct, per-board provisioning secret.
static int entropy(void *ctx, unsigned char *out, size_t n) {
    (void)ctx;
    for (size_t i=0; i<n; ++i) out[i] = (unsigned char)get_rand_32();
    return 0;
}

void wireguard_random_bytes(void *out, size_t n) {
    if (mbedtls_ctr_drbg_random(&rng, out, n) != 0) panic("Random generation failed");
}

void set_sntp_time(unsigned int seconds) {
    if (seconds >= 1704067200 && !epoch_offset)
        epoch_offset = seconds * 1000000ULL - time_us_64();
}

void wireguard_tai64n_now(uint8_t *out) {
    uint64_t us = epoch_offset + time_us_64();
    uint64_t sec = 0x400000000000000aULL + us / 1000000;
    uint32_t ns = (us % 1000000) * 1000;
    for (int i=7; i>=0; --i,sec>>=8) out[i] = (uint8_t)sec;
    for (int i=11; i>=8; --i,ns>>=8) out[i] = (uint8_t)ns;
}

static const ip6_addr_t *preferred_address(struct netif *wifi) {
    for (int i=1; i<LWIP_IPV6_NUM_ADDRESSES; ++i) {
        const ip6_addr_t *ip = netif_ip6_addr(wifi, i);
        if (ip6_addr_ispreferred(netif_ip6_addr_state(wifi,i)) && ip6_addr_isglobal(ip))
            return ip;
    }
    return NULL;
}

int main(void) {
    stdio_init_all();
    mbedtls_ctr_drbg_init(&rng);
    if (mbedtls_ctr_drbg_seed(&rng, entropy, NULL, board_seed, sizeof board_seed) != 0)
        panic("Random initialization failed");
    if (cyw43_arch_init()) panic("Wi-Fi initialization failed");
    cyw43_arch_enable_sta_mode();
    while (cyw43_arch_wifi_connect_timeout_ms(wifi_ssid, wifi_password,
                                              CYW43_AUTH_WPA2_AES_PSK, 30000)) {
        puts("Waiting for Wi-Fi");
        sleep_ms(5000);
    }
    struct netif *wifi = &cyw43_state.netif[CYW43_ITF_STA];
    sntp_setoperatingmode(SNTP_OPMODE_POLL);
    sntp_setservername(0, "pool.ntp.org");
    sntp_init();
    bool ready = false;
    uint32_t last_link = sys_now(), report = last_link - 30000;
    uint32_t stats = last_link - 5000;
    watchdog_enable(8000, true);
    for (;;) {
        watchdog_update();
        cyw43_arch_poll();
        uint32_t now = sys_now();
        if (cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA) == CYW43_LINK_UP)
            last_link = now;
        if (now - last_link > 30000) {
            watchdog_reboot(0, 0, 1);
            for (;;) tight_loop_contents();
        }
        const ip6_addr_t *addr = preferred_address(wifi);
        if (!ready && epoch_offset && addr) {
            if (!tunnel_start(wifi, pico_private_key, phone_public_key, target_mac))
                panic("Tunnel initialization failed");
            ready = true;
            cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
            report = now - 30000;
        }
        if (ready) {
            tunnel_poll();
            for (int i = 0; i < 64; ++i) {
                int c = getchar_timeout_us(0);
                if (c < 0) break;
                tunnel_console_byte((unsigned char)c);
            }
        }
#ifdef ENABLE_WORKER
        if (ready) worker_poll(addr);
#endif
        if (ready && now - stats >= 5000) {
            tunnel_report();
            stats = now;
        }
        if (now - report >= 30000) {
            printf("IPv6=%s clock=%s tunnel=%s\n", addr ? ip6addr_ntoa(addr) : "waiting",
                epoch_offset ? "ready" : "waiting", ready ? "ready" : "waiting");
            report = now;
        }
        cyw43_arch_wait_for_work_until(make_timeout_time_ms(5));
    }
}
