// Supply and current monitoring, spec section 8.
//
// The ADC runs free in round-robin mode, current (ADC1) then supply (ADC2),
// at 20 kS/s in total. Each interrupt handles complete current/supply pairs
// and checks the limits at once, so a trip acts within one reading pair
// (100 us) of the average crossing the limit.

#include "monitor.h"

#include "config.h"
#include "hardware/adc.h"
#include "hardware/irq.h"
#include "hardware/sync.h"

static monitor_trip_fn trip_cb;

// Raw ADC rings and running sums.
static uint16_t cur_ring[SLOW_WINDOW], sup_ring[SLOW_WINDOW], sup_fast_ring[FAST_WINDOW];
static uint32_t cur_sum, sup_sum, sup_fast_sum;
static uint32_t slow_i, fast_i, filled;

// Telemetry accumulators (raw counts).
static uint64_t tlm_cur_sum, tlm_sup_sum;
static uint32_t tlm_n;

static volatile bool ready;

static inline int32_t to_mV(uint64_t raw_sum, uint32_t n)
{
    return (int32_t)((raw_sum * SUPPLY_UV_PER_COUNT / n + 500) / 1000);
}

static inline int32_t to_mA(uint64_t raw_sum, uint32_t n)
{
    return (int32_t)((raw_sum * CURRENT_UA_PER_COUNT / n + 500) / 1000) - CURRENT_OFFSET_MA;
}

static void restart_adc(void)
{
    adc_run(false);
    adc_fifo_drain();
    adc_select_input(ADC_CH_CURRENT);   // round robin goes 1, 2, 1, 2 ...
    adc_hw->fcs |= ADC_FCS_OVER_BITS | ADC_FCS_UNDER_BITS;
    adc_run(true);
}

static void adc_irq(void)
{
    if (adc_hw->fcs & (ADC_FCS_OVER_BITS | ADC_FCS_UNDER_BITS)) {
        // Lost readings: the current/supply pairing may be broken. Restart.
        restart_adc();
        return;
    }

    while (adc_fifo_get_level() >= 2) {
        uint16_t cur = adc_fifo_get() & 0x0FFF;
        uint16_t sup = adc_fifo_get() & 0x0FFF;

        cur_sum += cur - cur_ring[slow_i];
        sup_sum += sup - sup_ring[slow_i];
        cur_ring[slow_i] = cur;
        sup_ring[slow_i] = sup;
        if (++slow_i == SLOW_WINDOW) slow_i = 0;

        sup_fast_sum += sup - sup_fast_ring[fast_i];
        sup_fast_ring[fast_i] = sup;
        if (++fast_i == FAST_WINDOW) fast_i = 0;

        if (tlm_n >= (1u << 20)) {          // stream off for ~100 s: start again
            tlm_cur_sum = tlm_sup_sum = 0;
            tlm_n = 0;
        }
        tlm_cur_sum += cur;
        tlm_sup_sum += sup;
        tlm_n++;

        if (filled < SLOW_WINDOW) {
            if (++filled == SLOW_WINDOW) ready = true;
            continue;
        }

        // Limit checks (spec section 8).
        if (to_mV(sup_fast_sum, FAST_WINDOW) > OVERVOLT_TRIP_MV)
            trip_cb(FAULT_OVERVOLT);
        if (to_mV(sup_sum, SLOW_WINDOW) < UNDERVOLT_TRIP_MV)
            trip_cb(FAULT_UNDERVOLT);
        if (to_mA(cur_sum, SLOW_WINDOW) > OVERCURRENT_TRIP_MA)
            trip_cb(FAULT_OVERCURRENT);
    }
}

void monitor_init(monitor_trip_fn on_trip)
{
    trip_cb = on_trip;

    adc_init();
    adc_gpio_init(PIN_ADC_CURRENT);
    adc_gpio_init(PIN_ADC_SUPPLY);
    adc_set_round_robin((1u << ADC_CH_CURRENT) | (1u << ADC_CH_SUPPLY));
    adc_fifo_setup(true, false, 2, false, false);   // IRQ at 2 readings, no DMA, no shift
    adc_set_clkdiv(48000000.0f / ADC_SAMPLE_RATE_HZ - 1.0f);

    irq_set_exclusive_handler(ADC_IRQ_FIFO, adc_irq);
    irq_set_priority(ADC_IRQ_FIFO, PICO_HIGHEST_IRQ_PRIORITY);
    adc_irq_set_enabled(true);
    irq_set_enabled(ADC_IRQ_FIFO, true);

    restart_adc();
}

bool monitor_ready(void)
{
    return ready;
}

int32_t monitor_supply_mV(void)
{
    uint32_t irq = save_and_disable_interrupts();
    uint32_t s = sup_sum;
    restore_interrupts(irq);
    return to_mV(s, SLOW_WINDOW);
}

int32_t monitor_current_mA(void)
{
    uint32_t irq = save_and_disable_interrupts();
    uint32_t s = cur_sum;
    restore_interrupts(irq);
    return to_mA(s, SLOW_WINDOW);
}

uint8_t monitor_conditions(void)
{
    uint8_t bits = 0;
    if (!ready) return FAULT_UNDERVOLT;     // no valid reading yet
    int32_t mv = monitor_supply_mV();
    if (mv < UNDERVOLT_CLEAR_MV) bits |= FAULT_UNDERVOLT;
    if (mv > OVERVOLT_CLEAR_MV) bits |= FAULT_OVERVOLT;
    if (monitor_current_mA() > OVERCURRENT_TRIP_MA) bits |= FAULT_OVERCURRENT;
    return bits;
}

void monitor_take_telemetry(int32_t *supply_mV, int32_t *current_mA)
{
    uint32_t irq = save_and_disable_interrupts();
    uint64_t cs = tlm_cur_sum, ss = tlm_sup_sum;
    uint32_t n = tlm_n;
    tlm_cur_sum = tlm_sup_sum = 0;
    tlm_n = 0;
    restore_interrupts(irq);

    if (n == 0) {
        *supply_mV = monitor_supply_mV();
        *current_mA = monitor_current_mA();
    } else {
        *supply_mV = to_mV(ss, n);
        *current_mA = to_mA(cs, n);
    }
}
