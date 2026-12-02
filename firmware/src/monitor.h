// Supply voltage and total current monitoring (spec section 8).

#ifndef HFMC_MONITOR_H
#define HFMC_MONITOR_H

#include <stdbool.h>
#include <stdint.h>

// Fault bits (spec section 7).
#define FAULT_OVERTEMP      0x01
#define FAULT_OVERCURRENT   0x02
#define FAULT_UNDERVOLT     0x04
#define FAULT_WATCHDOG      0x08
#define FAULT_DISCONNECT    0x10
#define FAULT_OVERVOLT      0x20
#define FAULT_MASK_FAULT    (FAULT_OVERCURRENT | FAULT_UNDERVOLT | FAULT_OVERVOLT)
#define FAULT_MASK_TRIP     (FAULT_WATCHDOG | FAULT_DISCONNECT)

// Called from the ADC interrupt when a limit is crossed, with the fault bit.
typedef void (*monitor_trip_fn)(uint8_t fault_bit);

// Start sampling. on_trip is called from interrupt context.
void monitor_init(monitor_trip_fn on_trip);

// True once the 5 ms windows are full (about 5 ms after monitor_init).
bool monitor_ready(void);

// 5 ms averages.
int32_t monitor_supply_mV(void);
int32_t monitor_current_mA(void);

// Fault bits whose condition is present now (for CLEAR).
uint8_t monitor_conditions(void);

// Averages of all readings since the previous call (for TLM lines).
void monitor_take_telemetry(int32_t *supply_mV, int32_t *current_mA);

#endif
