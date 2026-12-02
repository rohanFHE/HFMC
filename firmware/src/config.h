// HFMC firmware configuration: board pins, PWM timing and protection limits.
// Source of truth: docs/firmware_spec.md (sections 8 and 12). Change the spec
// first, then these values.

#ifndef HFMC_CONFIG_H
#define HFMC_CONFIG_H

#include <stdint.h>

// ------------------------------------------------------------------ identity
#define FW_VERSION          "0.1.0"
#define PROTOCOL_VERSION    1
#define NUM_MAGNETS         18
#define PWM_MAX             4095        // protocol value for full on

#define USB_VID             0x2E8A      // Raspberry Pi
#define USB_PID             0x0009      // Pico SDK default for RP2350; replace when the PID is assigned
#define USB_MANUFACTURER    "FlightHouse Engineering"
#define USB_PRODUCT         "FHE Magnet Controller"

// ------------------------------------------------------------------ pins (v1 board, Pico 2)
// Magnet n (1..18) is driven by MAGNET_GPIO[n-1]. Magnets 1-16 use hardware
// PWM; 17 and 18 use PIO, because GP16/17 share PWM slice 0 with GP0/1.
#define MAGNET_GPIO_LIST    { 9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 10, 11, 12, 13, 14, 15, 16, 17 }
#define NUM_HW_PWM          16          // magnets 1..16
#define PIO_MAGNET_FIRST    17          // magnets 17, 18 on PIO

#define PIN_MAG_EN          18          // all UCC27524 EN pins; 10k pull-down on the board
#define PIN_LED             25          // Pico 2 on-board LED
#define PIN_ADC_CURRENT     27          // ADC1: INA180A2 output
#define PIN_ADC_SUPPLY      28          // ADC2: HV divider
#define ADC_CH_CURRENT      1
#define ADC_CH_SUPPLY       2

// ------------------------------------------------------------------ PWM
// 150 MHz system clock, divider 1, 4096 counts per period: 36.62 kHz. The
// output filters (1 mH, 11 uF) are designed for this frequency.
#define PWM_PERIOD_CYCLES   4096
#define PWM_WRAP            (PWM_PERIOD_CYCLES - 1)
#define PWM_PHASE_STEP      410         // ~PERIOD/10: 8 slices + 2 PIO channels staggered

// ------------------------------------------------------------------ analog scaling
// Supply: R37 = 100k over R38 = 3.3k into GP28. Current: 5 mOhm shunt
// (RL1632T4F-R005-FNH, 1 %) into an INA180A2 (gain 50), into GP27.
// ADC: 12-bit, referenced to the Pico's 3.3 V rail.
#define ADC_VREF_MV         3300
#define ADC_COUNTS          4096
#define HV_R_TOP_OHM        100000
#define HV_R_BOTTOM_OHM     3300
#define SHUNT_MICROOHM      5000
#define CSA_GAIN            50

// Nominal conversions, in micro-units per ADC count. Replace with calibrated
// values after test item 15.
#define SUPPLY_UV_PER_COUNT  ((uint32_t)(((uint64_t)ADC_VREF_MV * 1000 * (HV_R_TOP_OHM + HV_R_BOTTOM_OHM)) / ((uint64_t)HV_R_BOTTOM_OHM * ADC_COUNTS)))        // ~25220
#define CURRENT_UA_PER_COUNT ((uint32_t)(((uint64_t)ADC_VREF_MV * 1000 * 1000000) / ((uint64_t)CSA_GAIN * SHUNT_MICROOHM * ADC_COUNTS)))                     // ~3222
#define CURRENT_OFFSET_MA    0          // INA180 output offset, from calibration

// ADC sampling: round-robin current/supply, 20 kS/s total = 10 kS/s per channel.
#define ADC_SAMPLE_RATE_HZ  20000
#define SLOW_WINDOW         50          // 5 ms of readings per channel
#define FAST_WINDOW         5           // 0.5 ms of supply readings

// ------------------------------------------------------------------ limits (spec section 8)
#define UNDERVOLT_TRIP_MV   50000       // trips below, 5 ms average
#define UNDERVOLT_CLEAR_MV  52000       // CLEAR accepted at or above
#define OVERCURRENT_TRIP_MA 6000        // trips above, 5 ms average; CLEAR at or below
#define OVERVOLT_TRIP_MV    80000       // trips above, 0.5 ms average
#define OVERVOLT_CLEAR_MV   75000       // CLEAR accepted at or below (5 ms average)

// ------------------------------------------------------------------ timing (spec sections 3-5)
#define WATCHDOG_MS         250         // no valid frame while the port is open
#define HW_WATCHDOG_MS      100         // RP2350 hardware watchdog
#define MAX_LINE            160         // longer lines are discarded
#define STREAM_MAX_RATE     100

#endif
