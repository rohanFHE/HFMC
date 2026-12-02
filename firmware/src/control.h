// Controller state, fault bits and the magnet values (spec sections 6, 7).

#ifndef HFMC_CONTROL_H
#define HFMC_CONTROL_H

#include <stdbool.h>
#include <stdint.h>
#include "config.h"

typedef enum { STATE_OFF, STATE_ON, STATE_TRIPPED, STATE_FAULT } ctl_state_t;

typedef enum {
    CTL_OK,
    CTL_ERR_TRIPPED,        // refused: TRIPPED
    CTL_ERR_FAULT,          // refused: FAULT (or a fault condition still present, for CLEAR)
} ctl_result_t;

void control_init(void);

// Fault from the monitor (interrupt context): everything off, state FAULT.
void control_fault_isr(uint8_t fault_bit);

// Watchdog or disconnect (main loop): everything off, state TRIPPED unless FAULT.
void control_trip(uint8_t fault_bit);

ctl_result_t control_set(int magnet, uint16_t value);        // magnet 1..18
ctl_result_t control_setall(const uint16_t values[NUM_MAGNETS]);
void control_off(void);
ctl_result_t control_clear(uint8_t *blocking_bits);           // bits still present if refused

ctl_state_t control_state(void);
uint8_t control_faults(void);
void control_values(uint16_t out[NUM_MAGNETS]);
const char *control_state_name(ctl_state_t s);

#endif
