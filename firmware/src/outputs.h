// Magnet outputs: 16 hardware PWM channels, 2 PIO channels and MAG_EN.

#ifndef HFMC_OUTPUTS_H
#define HFMC_OUTPUTS_H

#include <stdbool.h>
#include <stdint.h>
#include "config.h"

// Call first thing at boot: every output low, MAG_EN low, PWM running at 0.
void outputs_init(void);

// Apply 18 values (0..4095, magnet 1 first). Leaves MAG_EN as it is.
// Call with interrupts disabled (it must not interleave with outputs_kill).
void outputs_apply(const uint16_t values[NUM_MAGNETS]);

// Drive MAG_EN.
void outputs_enable(bool on);

// Everything off at once: MAG_EN low, every magnet pin forced low, all
// values 0. Safe to call from an interrupt.
void outputs_kill(void);

#endif
