// Serial protocol, spec sections 2-4.

#include "protocol.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "control.h"
#include "monitor.h"

// ------------------------------------------------------------------ framing

static char line[MAX_LINE + 1];
static uint32_t line_len;
static bool in_frame;           // a '$' has been seen
static bool overflow;           // this line went over MAX_LINE

void protocol_reset(void)
{
    in_frame = false;
    overflow = false;
    line_len = 0;
}

static uint8_t checksum(const char *s, uint32_t n)
{
    uint8_t cs = 0;
    for (uint32_t i = 0; i < n; i++) cs ^= (uint8_t)s[i];
    return cs;
}

int protocol_frame(char *out, const char *body)
{
    size_t n = strlen(body);
    out[0] = '$';
    memcpy(out + 1, body, n);
    static const char hex[] = "0123456789ABCDEF";
    uint8_t cs = checksum(body, (uint32_t)n);
    out[n + 1] = '*';
    out[n + 2] = hex[cs >> 4];
    out[n + 3] = hex[cs & 15];
    out[n + 4] = '\n';
    out[n + 5] = '\0';
    return (int)n + 5;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;      // lowercase is not allowed (spec: uppercase hex)
}

static void handle_body(char *body);

static void handle_line(void)
{
    // line holds everything after '$', without '\n'.
    if (overflow) {
        app_send_body("ERR,FRAME");
        return;
    }
    if (line_len && line[line_len - 1] == '\r')
        line_len--;
    line[line_len] = '\0';

    char *star = strchr(line, '*');
    if (!star || (uint32_t)(star - line) + 3 != line_len) {
        app_send_body("ERR,FRAME");
        return;
    }
    int h = hexval(star[1]), l = hexval(star[2]);
    if (h < 0 || l < 0) {
        app_send_body("ERR,FRAME");
        return;
    }
    uint32_t body_len = (uint32_t)(star - line);
    if (checksum(line, body_len) != (uint8_t)(h * 16 + l)) {
        app_send_body("ERR,CHECKSUM");
        return;
    }

    app_valid_frame();
    *star = '\0';
    handle_body(line);
}

void protocol_rx(const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        char c = (char)data[i];
        if (c == '$') {             // always starts a new message
            in_frame = true;
            overflow = false;
            line_len = 0;
        } else if (c == '\n') {
            if (in_frame) handle_line();
            protocol_reset();       // a line with no '$' is ignored silently
        } else if (in_frame) {
            if (line_len < MAX_LINE) line[line_len++] = c;
            else overflow = true;
        }
    }
}

// ------------------------------------------------------------------ commands

#define MAX_FIELDS  (2 + NUM_MAGNETS)

typedef enum { NUM_OK, NUM_BAD, NUM_BIG } num_t;

// Plain decimal digits only; values over 99999 count as out of range.
static num_t parse_num(const char *s, uint32_t *out)
{
    if (!*s) return NUM_BAD;
    uint32_t v = 0;
    bool big = false;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return NUM_BAD;
        if (v > 99999) big = true;
        else v = v * 10 + (uint32_t)(*s - '0');
    }
    if (big || v > 99999) return NUM_BIG;
    *out = v;
    return NUM_OK;
}

static void reply_refused(ctl_result_t r);

static void fault_names(char *out, size_t size, uint8_t bits)
{
    static const struct { uint8_t bit; const char *name; } names[] = {
        { FAULT_OVERTEMP, "OVERTEMP" }, { FAULT_OVERCURRENT, "OVERCURRENT" },
        { FAULT_UNDERVOLT, "UNDERVOLT" }, { FAULT_WATCHDOG, "WATCHDOG" },
        { FAULT_DISCONNECT, "DISCONNECT" }, { FAULT_OVERVOLT, "OVERVOLT" },
    };
    out[0] = '\0';
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (!(bits & names[i].bit)) continue;
        if (out[0]) strncat(out, " ", size - strlen(out) - 1);
        strncat(out, names[i].name, size - strlen(out) - 1);
    }
}

static void reply_refused(ctl_result_t r)
{
    if (r == CTL_ERR_TRIPPED) {
        app_send_body("ERR,TRIPPED,send CLEAR first");
    } else {
        char names[64], body[96];
        fault_names(names, sizeof names, control_faults() & FAULT_MASK_FAULT);
        snprintf(body, sizeof body, "ERR,FAULT,%s send CLEAR first", names);
        app_send_body(body);
    }
}

static void cmd_id(void)
{
    char body[80];
    snprintf(body, sizeof body, "ID,FHE-MAGNETS,%d,%s,%s,%d",
             PROTOCOL_VERSION, FW_VERSION, app_board_id(), NUM_MAGNETS);
    app_send_body(body);
}

static void cmd_status(void)
{
    char body[160];
    uint16_t v[NUM_MAGNETS];
    control_values(v);
    int32_t mv = monitor_supply_mV(), ma = monitor_current_mA();
    if (mv < 0) mv = 0;
    if (ma < 0) ma = 0;
    int n = snprintf(body, sizeof body, "STATUS,%s,%02X,%ld,%ld",
                     control_state_name(control_state()), control_faults(),
                     (long)mv, (long)ma);
    for (int i = 0; i < NUM_MAGNETS; i++)
        n += snprintf(body + n, sizeof body - (size_t)n, ",%u", v[i]);
    app_send_body(body);
}

static void cmd_clear(void)
{
    uint8_t blocking;
    if (control_clear(&blocking) == CTL_OK) {
        app_send_body("OK");
        return;
    }
    char body[80];
    int32_t mv = monitor_supply_mV(), ma = monitor_current_mA();
    if (mv < 0) mv = 0;
    if (ma < 0) ma = 0;
    // Report the first condition still present (spec section 4, CLEAR).
    if (blocking & FAULT_UNDERVOLT)
        snprintf(body, sizeof body, "ERR,FAULT,UNDERVOLT supply %ld.%ld V", (long)(mv / 1000), (long)(mv % 1000 / 100));
    else if (blocking & FAULT_OVERVOLT)
        snprintf(body, sizeof body, "ERR,FAULT,OVERVOLT supply %ld.%ld V", (long)(mv / 1000), (long)(mv % 1000 / 100));
    else
        snprintf(body, sizeof body, "ERR,FAULT,OVERCURRENT current %ld.%02ld A", (long)(ma / 1000), (long)(ma % 1000 / 10));
    app_send_body(body);
}

static void handle_body(char *body)
{
    // Split into fields.
    char *field[MAX_FIELDS + 1];
    int nf = 0;
    char *p = body;
    field[nf++] = p;
    for (; *p; p++) {
        if (*p == ',') {
            *p = '\0';
            if (nf > MAX_FIELDS) { app_send_body("ERR,ARGS"); return; }
            field[nf++] = p + 1;
        }
    }
    const char *cmd = field[0];
    int nargs = nf - 1;

    if (!strcmp(cmd, "ID?") || !strcmp(cmd, "PING") || !strcmp(cmd, "OFF") ||
        !strcmp(cmd, "STATUS?") || !strcmp(cmd, "CLEAR")) {
        if (nargs != 0) { app_send_body("ERR,ARGS"); return; }
        if (cmd[0] == 'I') {
            cmd_id();
        } else if (cmd[0] == 'P') {
            char r[24];
            snprintf(r, sizeof r, "PONG,%s", control_state_name(control_state()));
            app_send_body(r);
        } else if (cmd[0] == 'O') {
            control_off();
            app_send_body("OK");
        } else if (cmd[1] == 'T') {
            cmd_status();
        } else {
            cmd_clear();
        }
        return;
    }

    if (!strcmp(cmd, "SET")) {
        uint32_t m = 0, v = 0;
        if (nargs != 2) { app_send_body("ERR,ARGS"); return; }
        num_t a = parse_num(field[1], &m), b = parse_num(field[2], &v);
        if (a == NUM_BAD || b == NUM_BAD) { app_send_body("ERR,ARGS"); return; }
        if (a == NUM_BIG || m < 1 || m > NUM_MAGNETS) { app_send_body("ERR,RANGE,magnet must be 1-18"); return; }
        if (b == NUM_BIG || v > PWM_MAX) { app_send_body("ERR,RANGE,pwm must be 0-4095"); return; }
        ctl_result_t r = control_set((int)m, (uint16_t)v);
        if (r == CTL_OK) app_send_body("OK"); else reply_refused(r);
        return;
    }

    if (!strcmp(cmd, "SETALL")) {
        uint16_t vals[NUM_MAGNETS];
        if (nargs != NUM_MAGNETS) { app_send_body("ERR,ARGS"); return; }
        bool range = false;
        for (int i = 0; i < NUM_MAGNETS; i++) {
            uint32_t v;
            num_t a = parse_num(field[i + 1], &v);
            if (a == NUM_BAD) { app_send_body("ERR,ARGS"); return; }
            if (a == NUM_BIG || v > PWM_MAX) range = true;
            else vals[i] = (uint16_t)v;
        }
        if (range) { app_send_body("ERR,RANGE,pwm must be 0-4095"); return; }
        ctl_result_t r = control_setall(vals);
        if (r == CTL_OK) app_send_body("OK"); else reply_refused(r);
        return;
    }

    if (!strcmp(cmd, "STREAM")) {
        uint32_t rate;
        if (nargs != 1) { app_send_body("ERR,ARGS"); return; }
        num_t a = parse_num(field[1], &rate);
        if (a == NUM_BAD) { app_send_body("ERR,ARGS"); return; }
        if (a == NUM_BIG || rate > STREAM_MAX_RATE) { app_send_body("ERR,RANGE,rate must be 0-100"); return; }
        app_send_body("OK");        // reply before the first TLM line
        app_set_stream(rate);
        return;
    }

    app_send_body("ERR,UNKNOWN");
}
