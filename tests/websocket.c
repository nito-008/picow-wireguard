#include "websocket.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

static int events;
static bool handle(unsigned op, const char *data, unsigned n) {
    if (events++ == 0) assert(op == 9 && n == 0);
    else assert(op == 1 && n == 4 && !strcmp(data, "PONG"));
    return true;
}

int main(void) {
    char response[] = "HTTP/1.1 101 Switching Protocols\r\nupgrade: WebSocket\r\n"
                      "Connection: keep-alive, Upgrade\r\nSec-WebSocket-Accept: test\r\n\r\n";
    char copy[sizeof response];
    assert(!ws_upgrade(strcpy(copy, response), "wrong"));
    assert(ws_upgrade(response, "test"));
    struct ws_reader r = {0};
    uint8_t frames[] = {1,2,'P','O', 0x89,0, 0x80,2,'N','G'};
    for (size_t i = 0; i < sizeof frames; i++) assert(ws_read(&r, frames[i], handle));
    assert(events == 2);
    uint8_t invalid[][2] = {{0x80,0}, {0x81,126}, {0x81,128}, {0x82,0}, {9,0}};
    for (unsigned i = 0; i < sizeof invalid / 2; i++) {
        r = (struct ws_reader){0};
        assert(ws_read(&r, invalid[i][0], handle));
        assert(!ws_read(&r, invalid[i][1], handle));
    }
    puts("PASS WebSocket upgrade, fragmented text, ping, invalid frames");
}
