// Controller state machine, spec section 6.
//
// The monitor interrupt can fault the controller at any moment, so every
// change made from the main loop runs with interrupts disabled. That way a
// SET can never undo a trip that happened halfway through it.

#include "control.h"

#include <string.h>

#include "hardware/sync.h"
#include "monitor.h"
#include "outputs.h"

static volatile ctl_state_t state;
static volatile uint8_t faults;
static uint16_t values[NUM_MAGNETS];

static void kill_locked(void)
{
    outputs_kill();
    memset(values, 0, sizeof values);
}

void control_init(void)
{
    state = STATE_OFF;
    faults = 0;
    memset(values, 0, sizeof values);
}

void control_fault_isr(uint8_t fault_bit)
{
    // Called from the ADC interrupt, so nothing else runs meanwhile.
    if (state != STATE_FAULT || !(faults & fault_bit)) {
        kill_locked();
        faults |= fault_bit;
        state = STATE_FAULT;
    }
}

void control_trip(uint8_t fault_bit)
{
    uint32_t irq = save_and_disable_interrupts();
    kill_locked();
    faults |= fault_bit;
    if (state != STATE_FAULT)
        state = STATE_TRIPPED;
    restore_interrupts(irq);
}

// Apply new values; caller holds interrupts disabled and state is OFF or ON.
static void apply_locked(const uint16_t v[NUM_MAGNETS])
{
    bool any = false;
    for (int i = 0; i < NUM_MAGNETS; i++)
        if (v[i]) any = true;

    memcpy(values, v, sizeof values);
    if (any) {
        outputs_apply(values);      // values first, then enable (spec 12.3)
        outputs_enable(true);
        state = STATE_ON;
    } else {
        outputs_enable(false);      // enable off first, then values
        outputs_apply(values);
        state = STATE_OFF;
    }
}

static ctl_result_t refused(void)
{
    return state == STATE_FAULT ? CTL_ERR_FAULT : CTL_ERR_TRIPPED;
}

ctl_result_t control_set(int magnet, uint16_t value)
{
    ctl_result_t r = CTL_OK;
    uint32_t irq = save_and_disable_interrupts();
    if (state == STATE_TRIPPED || state == STATE_FAULT) {
        r = refused();
    } else {
        uint16_t v[NUM_MAGNETS];
        memcpy(v, values, sizeof v);
        v[magnet - 1] = value;
        apply_locked(v);
    }
    restore_interrupts(irq);
    return r;
}

ctl_result_t control_setall(const uint16_t v[NUM_MAGNETS])
{
    ctl_result_t r = CTL_OK;
    uint32_t irq = save_and_disable_interrupts();
    if (state == STATE_TRIPPED || state == STATE_FAULT)
        r = refused();
    else
        apply_locked(v);
    restore_interrupts(irq);
    return r;
}

void control_off(void)
{
    // Always accepted. In TRIPPED or FAULT the outputs are already 0 and the
    // state stays (only CLEAR leaves it).
    uint32_t irq = save_and_disable_interrupts();
    kill_locked();
    if (state == STATE_ON)
        state = STATE_OFF;
    restore_interrupts(irq);
}

ctl_result_t control_clear(uint8_t *blocking_bits)
{
    *blocking_bits = 0;
    if (state != STATE_TRIPPED && state != STATE_FAULT)
        return CTL_OK;                      // nothing to clear

    // Any fault condition still present refuses CLEAR, whichever state
    // (spec: TRIPPED is cleared unconditionally, but a present fault
    // condition would put it straight back in FAULT anyway).
    ctl_result_t r = CTL_OK;
    uint32_t irq = save_and_disable_interrupts();
    uint8_t present = monitor_conditions();
    if (present) {
        *blocking_bits = present;
        r = CTL_ERR_FAULT;
    } else {
        kill_locked();
        faults = 0;
        state = STATE_OFF;
    }
    restore_interrupts(irq);
    return r;
}

ctl_state_t control_state(void)
{
    return state;
}

uint8_t control_faults(void)
{
    return faults;
}

void control_values(uint16_t out[NUM_MAGNETS])
{
    uint32_t irq = save_and_disable_interrupts();
    memcpy(out, values, sizeof values);
    restore_interrupts(irq);
}

const char *control_state_name(ctl_state_t s)
{
    switch (s) {
    case STATE_OFF:     return "OFF";
    case STATE_ON:      return "ON";
    case STATE_TRIPPED: return "TRIPPED";
    default:            return "FAULT";
    }
}
