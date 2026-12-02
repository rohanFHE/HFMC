// Serial protocol: framing and commands (spec sections 2-4).

#ifndef HFMC_PROTOCOL_H
#define HFMC_PROTOCOL_H

#include <stdint.h>

// Feed received bytes. Complete lines are handled and replied to at once.
void protocol_rx(const uint8_t *data, uint32_t len);

// Forget any partly received line (port closed).
void protocol_reset(void);

// Build "$<body>*<checksum>\n" into out (at least strlen(body) + 5 bytes).
// Returns its length.
int protocol_frame(char *out, const char *body);

// Provided by main.c.
void app_send_body(const char *body);       // frame and send a reply line
void app_valid_frame(void);                 // a valid frame arrived (feeds the watchdog)
void app_set_stream(uint32_t rate);         // STREAM,<rate>
const char *app_board_id(void);             // 16 hex digits

#endif
