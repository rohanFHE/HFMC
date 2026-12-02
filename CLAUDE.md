# HFMC: High Frequency Magnet Controller

HFMC is the production 18-channel electromagnet controller for the
**motorTester** brushless-motor test rig (private repo `rohanFHE/motorTester`).
It replaces the rig's prototype magnet controller. A Raspberry Pi running the
rig software controls it over USB.

## Repository contents

| Path | What it is |
|---|---|
| `docs/firmware_spec.md` | **Master firmware specification**: USB protocol, states, faults, limits, pin map, test checklist and change log |
| `firmware/` | RP2350 firmware: C, Pico SDK 2.3.1, TinyUSB. See `firmware/README.md`. Targets the **v1 board only**. |
| `v0 schematic.png` | v0 schematic (PNG export only) |
| `v0 top layer.png`, `v0 inner1.png`, `v0 inner2.png`, `v0 bottom.png` | v0 PCB layer exports (4-layer board) |

The repo holds no CAD source files, only PNG exports.
Pin numbers and values come from the schematic image; if a detail can't be
read from it, ask rather than guess.

## Rules

- **The firmware spec is the source of truth.** Change `docs/firmware_spec.md`
  first, add a row to its change log (section 13), then change the firmware.
  The user asked for every firmware change to be tracked there.
- **Protocol changes affect the Pi.** motorTester's
  `docs/magnet_controller_protocol.md` (branch `control-software`) is only a
  pointer to this spec, plus a list of the changes that affect the Pi. Any
  change to commands, replies, fault bits, limits or channel numbering needs
  that list updated, and usually the Pi driver too. Say what must change
  there.
- **Never energize hardware without approval.** This means powering the 72 V
  supply, switching magnets on, or flashing firmware to a board that is
  connected to magnets. Explain what will happen and get explicit approval
  first. This is motorTester's rule too.

## motorTester context

- **Use the `control-software` branch.** `main` is stale.
- **Fetching files:** there is no local clone (`Documents\motorTester` is an
  old pre-repo folder), so fetch files with
  `gh api "repos/rohanFHE/motorTester/contents/<path>?ref=control-software" -H "Accept: application/vnd.github.raw"`.
- **Useful files:** `CLAUDE.md` (machine, decisions, safety), `README.md`,
  `magnets.py` (prototype driver), `ports.py` (already finds the production
  controller by its USB name), `rig.py`.
- **Commit messages** there carry the decision history.
- **Pi side status:** only the prototype driver exists (`<magnet>,<pwm>`
  text, 9600 baud). The production driver for this protocol is not written
  yet.

## Hardware summary (v0)

- **MCU:** Raspberry Pi Pico 2 (RP2350A). It is powered from the Pi over USB,
  through an ADuM3160 USB isolator (Seeed), so USB is full speed only.
- **Supply:** 72 V, 6.66 A (TDK-Lambda D1SE480-72, isolated output).
  - Power entry: CN1 → F19 fuse → HV rail.
  - Protection and storage: TVS 5.0SMDJ85A, bulk capacitor U11
    (UCY2C471MHD, 470 µF 160 V).
  - Current sensing: a low-side shunt U13 in the return,
    RL1632T4F-R005-FNH (5 mΩ ±1 %).
  - Gate-drive supply: U12 (TMR 10-7212WIR, 40–160 V in, 12 V out) makes 12 V
    for the gate drivers. It is fitted on a TMR 6-2411 footprint; the
    pin-outs match.
- **Each channel is a filtered buck**, 18 in all:
  - Q1 FDS86242 is a low-side switch, and D1 SS320 runs from SW to HV.
  - L1 (SRR1210-102M, 1 mH) runs from SW to the output node.
  - C1 (AHA1010100M125R, 10 µF 125 V hybrid) and C5 (1 µF) connect the
    output node to HV.
  - F1 (0680L1000-05, 1 A slow-blow) feeds the MAGn pin.
  - The gate driver is a UCC27524.
- **Coils:** 100 Ω each, so at most about 0.72 A. Each coil's + end is wired
  to +72 V **off the board**, and only MAGn comes back to it. Coil voltage is
  roughly duty × HV (voltage mode). Every channel's freewheel current returns
  to the coils through CN1+ and F19, which is why the firmware has an
  `OVERVOLT` trip.
- **PWM and filter:** 150 MHz / 4096 gives 36.6 kHz. The filter corner is
  about 1.5 kHz, and the ripple is about 0.49 A p-p in the inductor and
  smooth DC in the coil. Below about 27 % duty the converter runs in
  discontinuous conduction.
- **Pins:** see firmware spec section 12.
  - Magnets 17 and 18 (GP16/17) **must use PIO**, because on the RP2350A they
    share PWM slice 0 with GP0/1.
  - HV sense is on GP28; current sense is on GP27, via an INA180A2.
  - `MAG_EN` on GP18 (v1) enables all gate drivers.
- **Layout:** design-rule clearance is 30 mil, and the outer layers are
  2 oz copper.

## Decisions already made (don't re-flag)

- **U12** is a footprint-only mismatch: the fitted TMR 10-7212WIR is correct.
- **The low-side shunt is intentional.** With the coil + wiring off-board, a
  high-side shunt would see freewheel current flowing backwards.
- **Coil + returns off-board, not through CN2.**
- **Temperature drift** is compensated on the Pi by tracking average Fz, not
  by current control in the firmware.
- **Marginal parts are kept:** SRR1210-102M (Isat 0.70 A) and F1 (1 A). The
  magnets rarely run near full power.

## Planned v1 hardware changes

1. A 10 kΩ pull-down on each PWM line, near its gate driver.
2. All UCC27524 EN pins tied to one GPIO (`MAG_EN`, GP18 suggested), with a
   10 kΩ pull-down.
3. An S1D diode per channel, anode on the MAG pin (coil side of F1) and
   cathode on HV.
4. U14 (INA180) moved next to the shunt, with an input filter and a tight
   Kelvin-connected pair.
5. The HV divider (R37/R38/C75) moved next to the Pico, with resistors rated
   for the voltage across them (R37 sees about 70 V: use 1206, or two in
   series).

## Environment notes

- Windows 11, PowerShell 5.1: no `&&`, and use here-strings for multi-line
  arguments.
- If `git` isn't found, prepend `C:\Program Files\Git\cmd` to `$env:Path`.
- **Firmware toolchain:** installed on 2026-12-02 with winget and
  downloads, not with VS Code.
  - Pico SDK, picotool and pioasm are in `C:\Users\rohan.jhunjhunwala\pico`.
    `PICO_SDK_PATH`, `picotool_DIR` and `pioasm_DIR` are set as user
    environment variables.
  - CMake, Ninja and Arm GCC 12.2 are on the PATH of new shells. In an older
    shell, prepend:
    - `C:\Program Files\CMake\bin`
    - `C:\Program Files (x86)\Arm GNU Toolchain arm-none-eabi\12.2 mpacbti-rel1\bin`
    - the Ninja folder under `%LOCALAPPDATA%\Microsoft\WinGet\Packages`
  - Build from `firmware/`: `cmake -S . -B build -G Ninja`, then
    `cmake --build build`.
- **v0 will never be built.** Only v1 matters.
- The repo pushes to `https://github.com/rohanFHE/HFMC` (public), branch
  `main`.
