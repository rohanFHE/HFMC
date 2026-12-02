// Magnet outputs. See docs/firmware_spec.md section 12.
//
// Turning off never waits for a PWM period to end: outputs_kill() forces every
// magnet pin low with the GPIO output override, which acts at once whatever
// the PWM or PIO hardware is doing. Values of 0 and 4095 on the PIO channels
// also use the override (always low / always high), because the PIO program
// has a few cycles of fixed overhead in each period.

#include "outputs.h"

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/pwm.h"
#include "hardware/sync.h"
#include "pico/time.h"

#include "hfmc_pwm.pio.h"

static const uint8_t magnet_gpio[NUM_MAGNETS] = MAGNET_GPIO_LIST;

static PIO pwm_pio = pio0;
static uint pio_sm[2];          // state machines for magnets 17, 18

// ------------------------------------------------------------------ helpers

static inline uint16_t hw_level(uint16_t value)
{
    // Output is high while the counter (0..4095) is below the level, so
    // level 4096 is always high: 4095 means full on.
    return value >= PWM_MAX ? PWM_PERIOD_CYCLES : value;
}

static inline uint32_t pio_word(uint32_t high_cycles)
{
    // See hfmc_pwm.pio. High phase 2..4090 cycles, period always 4096.
    if (high_cycles < 2) high_cycles = 2;
    if (high_cycles > 4090) high_cycles = 4090;
    uint32_t hcount = high_cycles - 1;
    uint32_t lcount = 4090 - high_cycles;
    return (lcount << 16) | hcount;
}

static inline uint32_t pio_word_low(uint32_t period_cycles)
{
    // A period of the given length (>= 6) with no high phase.
    return (period_cycles - 6) << 16;
}

static void pio_put_latest(uint sm, uint32_t word)
{
    // Keep only the newest value: the program takes one word per period.
    if (pio_sm_is_tx_fifo_full(pwm_pio, sm))
        pio_sm_clear_fifos(pwm_pio, sm);
    pio_sm_put(pwm_pio, sm, word);
}

// ------------------------------------------------------------------ API

void outputs_init(void)
{
    // MAG_EN low first: gate drivers disabled whatever the PWM pins do.
    gpio_init(PIN_MAG_EN);
    gpio_put(PIN_MAG_EN, 0);
    gpio_set_dir(PIN_MAG_EN, GPIO_OUT);
    gpio_set_input_enabled(PIN_MAG_EN, false);
    gpio_disable_pulls(PIN_MAG_EN);                 // strong pull-down on the board
    // MAG_EN drives 18 UCC27524 EN pins (each pulled up to 12 V through
    // 200 kOhm) against a low-value pull-down (spec 12.3): full drive.
    gpio_set_drive_strength(PIN_MAG_EN, GPIO_DRIVE_STRENGTH_12MA);

    // Every magnet pin: forced low by the override before it is connected
    // to PWM or PIO, so it cannot glitch high while being set up.
    for (int i = 0; i < NUM_MAGNETS; i++) {
        uint pin = magnet_gpio[i];
        gpio_set_outover(pin, GPIO_OVERRIDE_LOW);
        gpio_set_oeover(pin, GPIO_OVERRIDE_HIGH);   // drive (low), never float
        gpio_set_input_enabled(pin, false);
        gpio_disable_pulls(pin);                    // the board has external pull-downs
    }

    // Hardware PWM, magnets 1..16: level 0, wrap 4095, divider 1.
    uint32_t slice_mask = 0;
    for (int i = 0; i < NUM_HW_PWM; i++) {
        uint pin = magnet_gpio[i];
        uint slice = pwm_gpio_to_slice_num(pin);
        if (!(slice_mask & (1u << slice))) {
            pwm_config cfg = pwm_get_default_config();
            pwm_config_set_clkdiv_int(&cfg, 1);
            pwm_config_set_wrap(&cfg, PWM_WRAP);
            pwm_init(slice, &cfg, false);
            // Phase stagger (spec 12.1): slice s starts its count at s*410.
            pwm_set_counter(slice, slice * PWM_PHASE_STEP);
            slice_mask |= 1u << slice;
        }
        pwm_set_gpio_level(pin, 0);
        gpio_set_function(pin, GPIO_FUNC_PWM);
    }

    // PIO, magnets 17 and 18.
    uint offset = pio_add_program(pwm_pio, &hfmc_pwm_program);
    for (int k = 0; k < 2; k++) {
        uint pin = magnet_gpio[NUM_HW_PWM + k];
        uint sm = pio_claim_unused_sm(pwm_pio, true);
        pio_sm[k] = sm;

        pio_sm_config c = hfmc_pwm_program_get_default_config(offset);
        sm_config_set_sideset_pins(&c, pin);
        sm_config_set_out_shift(&c, true, false, 32);   // shift right, no autopull
        sm_config_set_clkdiv_int_frac8(&c, 1, 0);
        pio_sm_set_pins_with_mask(pwm_pio, sm, 0, 1u << pin);
        pio_sm_set_consecutive_pindirs(pwm_pio, sm, pin, 1, true);
        pio_gpio_init(pwm_pio, pin);
        pio_sm_init(pwm_pio, sm, offset, &c);

        // First period sets the phase (stagger), then periods of 4096 at 0.
        pio_sm_put(pwm_pio, sm, pio_word_low((uint32_t)(k + 1) * PWM_PHASE_STEP));
        pio_sm_put(pwm_pio, sm, pio_word_low(PWM_PERIOD_CYCLES));
    }

    // Start all slices and both state machines together.
    uint32_t irq = save_and_disable_interrupts();
    pwm_set_mask_enabled(slice_mask);
    pio_enable_sm_mask_in_sync(pwm_pio, (1u << pio_sm[0]) | (1u << pio_sm[1]));
    restore_interrupts(irq);

    // Hardware PWM channels now run at level 0: release their override.
    // The PIO channels stay overridden low until a value between 1 and 4094.
    for (int i = 0; i < NUM_HW_PWM; i++)
        gpio_set_outover(magnet_gpio[i], GPIO_OVERRIDE_NORMAL);

    gpio_init(PIN_LED);
    gpio_set_dir(PIN_LED, GPIO_OUT);
}

void outputs_apply(const uint16_t values[NUM_MAGNETS])
{
    // Hardware PWM: levels are double-buffered and take effect at each
    // slice's next wrap, i.e. within one period.
    for (int i = 0; i < NUM_HW_PWM; i++) {
        uint pin = magnet_gpio[i];
        pwm_set_gpio_level(pin, hw_level(values[i]));
        gpio_set_outover(pin, GPIO_OVERRIDE_NORMAL);
    }

    // PIO: 0 and full on by override, anything else by the program.
    for (int k = 0; k < 2; k++) {
        uint pin = magnet_gpio[NUM_HW_PWM + k];
        uint16_t v = values[NUM_HW_PWM + k];
        if (v == 0) {
            gpio_set_outover(pin, GPIO_OVERRIDE_LOW);
            pio_put_latest(pio_sm[k], pio_word_low(PWM_PERIOD_CYCLES));
        } else if (v >= PWM_MAX) {
            gpio_set_outover(pin, GPIO_OVERRIDE_HIGH);
            pio_put_latest(pio_sm[k], pio_word_low(PWM_PERIOD_CYCLES));
        } else {
            pio_put_latest(pio_sm[k], pio_word(v));
            gpio_set_outover(pin, GPIO_OVERRIDE_NORMAL);
        }
    }
}

void outputs_enable(bool on)
{
    gpio_put(PIN_MAG_EN, on);
}

void outputs_kill(void)
{
    gpio_put(PIN_MAG_EN, 0);
    for (int i = 0; i < NUM_MAGNETS; i++)
        gpio_set_outover(magnet_gpio[i], GPIO_OVERRIDE_LOW);
    for (int i = 0; i < NUM_HW_PWM; i++)
        pwm_set_gpio_level(magnet_gpio[i], 0);
    for (int k = 0; k < 2; k++)
        pio_put_latest(pio_sm[k], pio_word_low(PWM_PERIOD_CYCLES));
}
