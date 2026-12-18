// Linux TUN stands in for the Pico's Wi-Fi interface. Run inside a netns.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/random.h>
#include <poll.h>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <sys/ioctl.h>
#include "lwip/init.h"
#include "lwip/ip.h"
#include "lwip/timeouts.h"
#include "tunnel.h"

static int fd;
uint32_t sys_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
void wireguard_random_bytes(void *buf, size_t n) {
    if (getrandom(buf, n, 0) != (ssize_t)n) abort();
}
unsigned int lwip_port_rand(void) {
    unsigned int x;
    wireguard_random_bytes(&x, sizeof x);
    return x;
}
void wireguard_tai64n_now(uint8_t *t) {
    uint64_t sec = (uint64_t)time(NULL) + 0x400000000000000aULL;
    for (int i=7;i>=0;i--,sec>>=8) t[i]=(uint8_t)sec;
    memset(t+8,0,4);
}
static err_t output6(struct netif *n, struct pbuf *p, const ip6_addr_t *dest) {
    unsigned char frame[1600];
    if (p->tot_len > sizeof frame) return ERR_BUF;
    size_t count = pbuf_copy_partial(p, frame, p->tot_len, 0);
    return write(fd, frame, count) == (ssize_t)count ? ERR_OK : ERR_IF;
}
static err_t output4(struct netif *n, struct pbuf *p, const ip4_addr_t *dest) {
    // The harness never puts a magic packet on the real LAN.
    if (ip4_addr_isbroadcast(dest,n) && p->tot_len == 130) {
        uint8_t msg[130];
        pbuf_copy_partial(p, msg, sizeof msg, 0);
        printf("OUT ");
        for (unsigned i=0;i<sizeof msg;i++) printf("%02x",msg[i]);
        puts("");
    }
    return ERR_OK;
}
static err_t init(struct netif *n) {
    n->mtu = 1500;
    n->name[0]='w'; n->name[1]='l';
    n->flags = NETIF_FLAG_BROADCAST;
    n->output_ip6 = output6;
    n->output = output4;
    return ERR_OK;
}
int main(void) {
    setbuf(stdout, NULL);
    fd = open("/dev/net/tun", O_RDWR);
    struct ifreq ifr = {.ifr_name="picotest", .ifr_flags=IFF_TUN|IFF_NO_PI};
    if (fd < 0 || ioctl(fd, TUNSETIFF, &ifr)) { perror("tun"); return 1; }
    lwip_init();
    struct netif lan = {0};
    ip4_addr_t ip,mask,gw={0};
    ip4addr_aton("192.0.2.7",&ip);
    ip4addr_aton("255.255.255.0",&mask);
    if (!netif_add(&lan,&ip,&mask,&gw,NULL,init,ip_input)) return 2;
    ip6_addr_t v6;
    ip6addr_aton("2001:db8:77::2",&v6);
    netif_ip6_addr_set(&lan,1,&v6);
    netif_ip6_addr_set_state(&lan,1,IP6_ADDR_PREFERRED);
    netif_set_default(&lan);
    netif_set_link_up(&lan);
    netif_set_up(&lan);
    const uint8_t mac[] = {2,0,0,0,0,1};
    if (!tunnel_start(&lan,getenv("TEST_PRIVATE"),getenv("TEST_PEER"),mac)) return 3;
    puts("ready");
    struct pollfd fds[] = {{.fd=fd, .events=POLLIN}, {.fd=STDIN_FILENO, .events=POLLIN}};
    for (;;) {
        if (poll(fds, 2, 10) < 0) return 5;
        if (fds[1].revents & POLLIN) {
            unsigned char buf[128];
            ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
            for (ssize_t i=0; i<n; ++i) tunnel_console_byte(buf[i]);
        }
        if (fds[0].revents & POLLIN) {
            uint8_t frame[1600];
            ssize_t size = read(fd,frame,sizeof frame);
            if (size <= 0) return 4;
            struct pbuf *p = pbuf_alloc(PBUF_RAW,(u16_t)size,PBUF_RAM);
            if (!p) continue;
            pbuf_take(p,frame,(u16_t)size);
            ip_input(p,&lan);
        }
        tunnel_poll();
        if (fds[0].revents & POLLIN) tunnel_report();
        sys_check_timeouts();
    }
}
