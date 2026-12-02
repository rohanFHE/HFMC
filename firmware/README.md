# HFMC firmware

The firmware for the HFMC v1 board, a Raspberry Pi Pico 2. It is written in
C with the Pico SDK and TinyUSB.

**Specification:** [`../docs/firmware_spec.md`](../docs/firmware_spec.md).
Change the spec first, then the code.

## Layout

| File | What it does |
|---|---|
| `src/config.h` | Pins, PWM timing, analog scaling, limits. Every tunable constant is here. |
| `src/main.c` | Start-up order, main loop, USB link state, watchdog, telemetry, LED |
| `src/protocol.c` | Framing, checksum and commands (spec sections 2–4) |
| `src/control.c` | States `OFF` / `ON` / `TRIPPED` / `FAULT` and fault bits (spec sections 6–7) |
| `src/monitor.c` | ADC sampling, 5 ms and 0.5 ms averages, trips (spec section 8) |
| `src/outputs.c` | Hardware PWM (magnets 1–16), PIO (magnets 17, 18), `MAG_EN`, instant kill |
| `src/hfmc_pwm.pio` | PIO PWM program for magnets 17 and 18 |
| `src/usb_descriptors.c`, `src/tusb_config.h` | USB CDC identity (spec section 1) |

## Building

You need:
- CMake;
- Ninja;
- Arm GNU Toolchain (`arm-none-eabi`);
- Pico SDK 2.3.1, with the `lib/tinyusb` submodule;
- picotool and pioasm, from `raspberrypi/pico-sdk-tools`.

Set `PICO_SDK_PATH`, `picotool_DIR` and `pioasm_DIR`. On this project's PC
the environment variables are already set, and the tools live in
`C:\Users\rohan.jhunjhunwala\pico`.

```
cmake -S . -B build -G Ninja
cmake --build build
```

The output is `build/hfmc.uf2`. The VS Code Raspberry Pi Pico extension
builds the same project.

## Flashing

**Never flash a board that has magnets connected or the 72 V supply on**
without first agreeing what will happen.

1. Hold BOOTSEL on the Pico 2 and plug in USB.
2. Copy `build/hfmc.uf2` to the `RP2350` drive that appears, or run
   `picotool load -x build/hfmc.uf2`.

## Status

Version 0.1.0 compiles cleanly but has **not been run on hardware yet**.
Bench bring-up follows the test checklist in spec section 11. Start with the
board unpowered from 72 V and no magnets connected, with a scope on the PWM
pins and `MAG_EN`.

The analog conversions in `config.h` are nominal values. Replace them with
calibrated values after test item 15.
