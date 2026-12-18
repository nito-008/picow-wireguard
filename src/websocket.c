#include "websocket.h"
#include <string.h>
#include <strings.h>

bool ws_upgrade(char *headers, const char *expected) {
    if (strncmp(headers, "HTTP/1.1 101 ", 13)) return false;
    bool accept = false, upgrade = false, connection = false;
    char *line = strstr(headers, "\r\n");
    while (line && line[2]) {
        char *name = line + 2;
        line = strstr(name, "\r\n");
        if (!line) return false;
        if (line == name) break;
        *line = 0;
        char *value = strchr(name, ':');
        if (!value) return false;
        *value++ = 0;
        value += strspn(value, " \t");
        char *end = line;
        while (end > value && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        if (!strcasecmp(name, "Sec-WebSocket-Accept")) {
            if (accept || strcmp(value, expected)) return false;
            accept = true;
        } else if (!strcasecmp(name, "Upgrade")) {
            upgrade = !strcasecmp(value, "websocket");
        } else if (!strcasecmp(name, "Connection")) {
            while (*value) {
                value += strspn(value, ", \t");
                size_t n = strcspn(value, ", \t");
                if (n == 7 && !strncasecmp(value, "upgrade", n)) connection = true;
                value += n;
            }
        } else if (!strcasecmp(name, "Sec-WebSocket-Extensions") ||
                   !strcasecmp(name, "Sec-WebSocket-Protocol")) return false;
    }
    return upgrade && connection && accept;
}

bool ws_read(struct ws_reader *r, uint8_t byte,
             bool (*handle)(unsigned, const char *, unsigned)) {
    r->frame[r->used++] = byte;
    if (r->used == 1) return !(byte & 0x70);
    if (r->used == 2) {
        if (byte > 125) return false; // Masked or extended length
        r->length = 2 + byte;
    }
    if (r->used < r->length) return true;
    r->used = 0;
    unsigned op = r->frame[0] & 15, n = r->frame[1];
    bool fin = r->frame[0] & 0x80;
    const char *data = (const char *)r->frame + 2;
    if (op >= 8) return fin && op <= 10 && handle(op, data, n);
    if (op != (r->fragmented ? 0 : 1) || r->text_len + n > 125 ||
        memchr(data, 0, n)) return false;
    memcpy(r->text + r->text_len, data, n);
    r->text_len += n;
    r->fragmented = !fin;
    if (!fin) return true;
    r->text[r->text_len] = 0;
    n = r->text_len;
    r->text_len = 0;
    return handle(1, r->text, n);
}
