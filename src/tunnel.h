#pragma once
#include <stdbool.h>
#include "lwip/netif.h"

#define PICO_IP "10.77.0.1"
#define PHONE_IP "10.77.0.2"
#define WG_PORT 51820
bool tunnel_start(struct netif *wifi, const char *private_key, const char *phone_key,
                  const uint8_t target[6]);
void tunnel_poll(void);
bool tunnel_invite(const char *address);
void tunnel_console_byte(unsigned char c);
void tunnel_note_http(void);
void tunnel_report(void);
bool wake_listen(struct netif *lan, struct netif *tunnel, const uint8_t target[6]);
