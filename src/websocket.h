#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Private protocol: one short ASCII message, possibly split over several frames.
struct ws_reader {
    unsigned used, length;
    uint8_t frame[127];
    bool fragmented;
    unsigned text_len;
    char text[126];
};

bool ws_upgrade(char *headers, const char *expected);
bool ws_read(struct ws_reader *r, uint8_t byte,
             bool (*handle)(unsigned opcode, const char *data, unsigned len));
