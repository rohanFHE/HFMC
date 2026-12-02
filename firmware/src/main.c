// HFMC firmware: 18-channel magnet controller for the motorTester rig.
// Specification: docs/firmware_spec.md.

#include <stdbool.h>
#include <stdio.h>

#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "tusb.h"

#include "config.h"
#include "control.h"
#include "monitor.h"
#include "outputs.h"
#include "protocol.h"

// ------------------------------------------------------------------ USB link state

static bool wd_armed;               // the host is talking to us: watchdog runs
static bool wd_fired;               // already tripped for this silence
static absolute_time_t last_frame;

static uint32_t stream_rate;        // TLM lines per second, 0 = off
static absolute_time_t next_tlm;
static uint16_t tlm_seq;

static void link_lost(void)
{
    // Port closed, USB suspended or unmounted (spec section 5).
    if (wd_armed || control_state() == STATE_ON)
        control_trip(FAULT_DISCONNECT);
    wd_armed = false;
    stream_rate = 0;
    protocol_reset();
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
    (void)itf;
    (void)rts;
    if (dtr) {
        wd_armed = true;
        wd_fired = false;
        last_frame = get_absolute_time();
        protocol_reset();
    } else {
        link_lost();
    }
}

void tud_umount_cb(void)
{
    link_lost();
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    link_lost();
}

// ------------------------------------------------------------------ sending

// Write a whole line, waiting up to 10 ms for buffer space (replies), or
// dropping it at once if there is no space (telemetry). Returns true if sent.
static bool usb_write_line(const char *s, int n, bool may_drop)
{
    if (!tud_mounted() || (may_drop && !tud_cdc_connected()))
        return false;
    if (may_drop && (int)tud_cdc_write_available() < n)
        return false;

    absolute_time_t deadline = make_timeout_time_ms(10);
    while (n > 0) {
        uint32_t w = tud_cdc_write(s, (uint32_t)n);
        s += w;
        n -= (int)w;
        if (n > 0) {
            tud_cdc_write_flush();
            tud_task();
            if (time_reached(deadline))
                return false;
        }
    }
    tud_cdc_write_flush();
    return true;
}

void app_send_body(const char *body)
{
    char buf[MAX_LINE + 8];
    int n = protocol_frame(buf, body);
    usb_write_line(buf, n, false);
}

void app_valid_frame(void)
{
    wd_armed = true;
    wd_fired = false;
    last_frame = get_absolute_time();
}

void app_set_stream(uint32_t rate)
{
    stream_rate = rate;
    if (rate) {
        next_tlm = make_timeout_time_us(1000000 / rate);
        int32_t mv, ma;
        monitor_take_telemetry(&mv, &ma);       // start a fresh average
    }
}

static void telemetry_task(void)
{
    if (!stream_rate || !time_reached(next_tlm))
        return;

    uint32_t period_us = 1000000 / stream_rate;
    next_tlm = delayed_by_us(next_tlm, period_us);
    if (time_reached(next_tlm))                 // fell behind: resynchronise
        next_tlm = make_timeout_time_us(period_us);

    int32_t mv, ma;
    monitor_take_telemetry(&mv, &ma);
    if (mv < 0) mv = 0;
    if (ma < 0) ma = 0;

    char body[48], line[64];
    snprintf(body, sizeof body, "TLM,%u,%ld,%ld", tlm_seq, (long)mv, (long)ma);
    tlm_seq++;                                  // counts even if dropped: the gap shows the loss
    int n = protocol_frame(line, body);
    usb_write_line(line, n, true);
}

// ------------------------------------------------------------------ watchdog, LED

static void watchdog_task(void)
{
    if (wd_armed && !wd_fired &&
        absolute_time_diff_us(last_frame, get_absolute_time()) > (int64_t)WATCHDOG_MS * 1000) {
        control_trip(FAULT_WATCHDOG);
        wd_fired = true;
    }
}

static void led_task(void)
{
    // ON: steady. OFF: short blink every second. TRIPPED/FAULT: 4 Hz flash.
    uint32_t ms = to_ms_since_boot(get_absolute_time());
    bool on;
    switch (control_state()) {
    case STATE_ON:  on = true; break;
    case STATE_OFF: on = (ms % 1000) < 50; break;
    default:        on = (ms % 250) < 125; break;
    }
    gpio_put(PIN_LED, on);
}

// ------------------------------------------------------------------ main

int main(void)
{
    // Outputs off before anything else (spec section 5).
    outputs_init();
    control_init();

    // Supply monitoring, then wait until the first 5 ms averages exist so
    // under-voltage is known before USB starts.
    monitor_init(control_fault_isr);
    absolute_time_t t = make_timeout_time_ms(50);
    while (!monitor_ready() && !time_reached(t))
        tight_loop_contents();

    tusb_init();
    watchdog_enable(HW_WATCHDOG_MS, true);

    for (;;) {
        watchdog_update();
        tud_task();

        if (tud_cdc_available()) {
            uint8_t buf[64];
            uint32_t n = tud_cdc_read(buf, sizeof buf);
            protocol_rx(buf, n);
        }

        watchdog_task();
        telemetry_task();
        led_task();
    }
}
