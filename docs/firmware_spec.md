# HFMC firmware specification (serial protocol version 1)

**This is the master firmware specification for the HFMC magnet controller.**
Firmware changes are made here first and recorded in the change log
(section 13).

The protocol part (sections 1–11) was copied on 2026-12-02 from motorTester
`docs/magnet_controller_protocol.md` (branch `control-software`, commit
6d53ccd, draft dated 2026-12-01). The Pi side in motorTester implements that
protocol. Any change here to the protocol, limits, fault bits or channel
numbering must also be reflected in motorTester's driver and documentation.

Section 12 holds the board-specific firmware requirements from the v0
design review (2026-12-02).

Status: draft, revision 4, 2026-12-02. Implemented by `firmware/`
(version 0.1.0, not yet tested on hardware).

---

The protocol connects the Raspberry Pi (the rig software, "the Pi") and the
production electromagnet controller (RP2350, "the controller"). It replaces
the prototype controller's protocol (`<magnet>,<pwm>` text lines, no replies).

## Goals

1. The Pi can find the controller without sending anything to other devices.
2. Every command gets a reply, so the Pi knows it arrived.
3. Noise, a half-received line, or bytes meant for another device can never
   change a magnet's output.
4. If the Pi, the rig software or the USB link fails, the controller turns
   every magnet off by itself.

## 1. USB connection

The controller uses the RP2350's built-in USB as a CDC serial port (TinyUSB).
On the Pi it appears as `/dev/ttyACM<n>`.

| USB descriptor | Value |
|---|---|
| Manufacturer string | `FlightHouse Engineering` |
| Product string | `FHE Magnet Controller` |
| Serial number string | The RP2350's 64-bit unique board ID as 16 uppercase hex digits (`pico_get_unique_board_id()`), e.g. `E6614103E7452D2F` |
| Vendor ID | `0x2E8A` (Raspberry Pi) |
| Product ID | Applied for from Raspberry Pi (2026-12-01), not yet assigned. Until it is, the firmware uses the Pico SDK's default IDs. Production firmware must use the assigned ID. |

The Pi finds the controller by its product string, which Linux shows in
`/dev/serial/by-id/usb-FlightHouse_Engineering_FHE_Magnet_Controller_<serial>-if00`.
It never needs to probe the port, and it does not check the vendor or product
ID, so nothing on the Pi changes when the product ID is assigned.

The baud rate and other line settings the Pi sets are ignored, because native
USB has none. The Pi opens the port at 115200 baud for consistency.

The USB link runs at full speed (12 Mbit/s). It goes through a USB isolator
(ADuM3160-based, low and full speed only), so the firmware must not need
high speed.

## 2. Framing

Messages are ASCII text lines in both directions:

```
$<body>*<checksum>\n
```

- `$` starts a message. Receiving `$` always throws away any partly received
  message and starts a new one, so the controller re-synchronises after noise.
- `<body>`: fields separated by commas, no spaces. Commands are uppercase and
  case-sensitive. Numbers are plain decimal: no `+`, no leading zeros needed,
  no decimal point.
- `*` ends the body.
- `<checksum>`: the XOR of every byte of `<body>` (between `$` and `*`, not
  including them), as two uppercase hex digits.
- `\n` (0x0A) ends the message. A `\r` before it is allowed and ignored.
- The longest message is about 125 bytes (a `STATUS` reply with every field
  at its widest). A line longer than 160 bytes is discarded.

Checksum example in Python:

```python
from functools import reduce
body = "SET,7,2048"
checksum = reduce(lambda a, c: a ^ ord(c), body, 0)    # 0x7B
line = f"${body}*{checksum:02X}\n"                    # "$SET,7,2048*7B\n"
```

and in C:

```c
uint8_t cs = 0;
for (const char *p = body; *p; p++) cs ^= (uint8_t)*p;
```

### What the controller does with a received line

| Received | Action | Reply |
|---|---|---|
| Valid frame, known command, valid arguments | Carry it out | As listed for the command |
| Checksum wrong | Nothing | `ERR,CHECKSUM` |
| No `$`, no `*`, bad hex, or too long | Nothing | `ERR,FRAME` (or nothing, if no `$` was seen at all) |
| Unknown command | Nothing | `ERR,UNKNOWN` |
| Wrong number of arguments, or not a number | Nothing | `ERR,ARGS` |
| Number out of range | Nothing | `ERR,RANGE,<text>` |

A line that fails any of these checks changes no output. Only a valid frame
feeds the watchdog (section 5).

The checks run in the order of the table. A command's arguments are checked
(`ERR,ARGS`, `ERR,RANGE`) before the state is (`ERR,TRIPPED`, `ERR,FAULT`).

## 3. Exchange rules

- The Pi sends one command and waits for its reply before sending the next.
  There is only ever one command outstanding.
- The controller replies to every valid frame within **10 ms** of receiving
  its `\n`.
- If the Pi gets no reply within **50 ms**, it treats the controller as lost
  and puts the rig in the safe state (motor stopped).
- The controller sends only replies and, once the Pi has turned it on with
  `STREAM`, telemetry lines (`TLM`, section 4). It sends no greeting on
  connection, because the Pi might not be listening yet. The Pi asks with
  `ID?` instead.
- `TLM` lines can arrive at any moment, including between a command and its
  reply. The Pi sorts incoming lines by their first field: `TLM` lines are
  telemetry, everything else is the reply to the outstanding command.

## 4. Commands

Magnets are numbered 1 to 18. PWM values are 0 to 4095, where 0 is off and
4095 is full on.

### `ID?`: identify

```
Pi:          $ID?*32
Controller:  $ID,FHE-MAGNETS,1,1.0.0,E6614103E7452D2F,18*0A
```

Reply fields: `ID`, the fixed text `FHE-MAGNETS`, protocol version (`1`),
firmware version, board ID (same as the USB serial number), number of
magnets (`18`). Allowed in any state.

### `SET,<magnet>,<pwm>`: set one magnet

```
Pi:          $SET,7,2048*7B
Controller:  $OK*04
```

Refused with `ERR,TRIPPED,send CLEAR first` or `ERR,FAULT,<names> send
CLEAR first` in those states (section 6). `<names>` lists the latched fault
bits that caused `FAULT`, separated by spaces (for example
`ERR,FAULT,UNDERVOLT send CLEAR first`). `SETALL` is refused the same way.

### `SETALL,<pwm1>,...,<pwm18>`: set all 18 magnets at once

```
Pi:          $SETALL,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100,2100*03
Controller:  $OK*04
```

All 18 values are checked first. If any is out of range, nothing changes.
The new values take effect together, in the same PWM update. Magnets 17 and
18 run on PIO (section 12.2), and their new values must take effect in the
same PWM period as the hardware-PWM channels, within one period.

### `OFF`: all magnets off

```
Pi:          $OFF*4F
Controller:  $OK*04
```

Sets every output to 0. **Always accepted, in every state.**

### `PING`: heartbeat

```
Pi:          $PING*10
Controller:  $PONG,ON*3B
```

Reply: `PONG,<state>`, where the state is one from section 6 (`OFF`, `ON`,
`TRIPPED` or `FAULT`), e.g. `$PONG,FAULT*70`. It changes nothing. The Pi
sends it whenever it has had nothing else to send for 100 ms.

### `STREAM,<rate>`: telemetry stream on or off

```
Pi:          $STREAM,80*38
Controller:  $OK*04
             $TLM,1523,71850,4123*43
             $TLM,1524,71846,4131*40
             $TLM,1525,71852,4127*43
             ... 80 lines per second ...
Pi:          $STREAM,0*00
Controller:  $OK*04
```

`<rate>` is lines per second: 1 to 100, or 0 to stop. The Pi uses 80. It is
allowed in any state. Telemetry keeps coming in `TRIPPED` and `FAULT`, so
the Pi can see the supply voltage while the magnet supply is off. The stream
is off after power-on and is switched off when the port is closed or USB is
lost, so a newly opened port is always quiet until the Pi asks.

Each telemetry line is

```
TLM,<seq>,<supply_mV>,<current_mA>
```

- `<seq>`: counts up by 1 per line, 0 to 65535, then back to 0. A gap tells
  the Pi a line was lost.
- `<supply_mV>`, `<current_mA>`: supply voltage and total controller current
  (section 8). Each is the **average of all readings since the previous
  line** (12.5 ms at 80 per second), so the PWM ripple averages out instead
  of showing up as noise.
- Lines are sent on the controller's own timer, every 1/rate seconds, with
  under 1 ms of jitter. Sending them must never delay a command reply beyond
  the 10 ms limit.

Telemetry does not feed the watchdog, which only counts what the Pi sends.

### `STATUS?`: full status

```
Pi:          $STATUS?*2B
Controller:  $STATUS,ON,00,71850,412,0,0,0,0,0,0,2048,0,0,0,0,0,0,0,0,0,0,0*27
```

Reply fields: `STATUS`, state, fault bits (2 hex digits, section 7), supply
voltage in millivolts, total controller current in milliamps (section 8),
then the 18 PWM values currently applied (magnet 1 first). The example is
71.85 V, 0.412 A, magnet 7 at 2048.

### `CLEAR`: clear a trip or fault

```
Pi:          $CLEAR*59
Controller:  $OK*04
```

`CLEAR` moves from `TRIPPED` or `FAULT` to `OFF`, with all outputs still 0.
It is refused with `ERR,FAULT,<text>` while a fault condition is still
present, for example while the supply is still below the under-voltage
reset level:

```
Controller:  $ERR,FAULT,UNDERVOLT supply 0.0 V*0D
```

or still above the over-voltage reset level (`ERR,FAULT,OVERVOLT supply
<V> V`), or while the current is still above the limit
(`ERR,FAULT,OVERCURRENT current <A> A`). If several conditions are present,
the first in that order is reported.

- **In `OFF` or `ON`,** `CLEAR` does nothing and replies `OK`.
- **In `TRIPPED`,** a present fault condition also refuses `CLEAR`. An
  example is a supply between 50 and 52 V: it is too low to clear, but not
  low enough to have tripped.

## 5. Watchdog

The controller turns every output off and goes to `TRIPPED` (section 6) if
any of these happens:

| Event | Fault bit |
|---|---|
| No valid frame received for **250 ms** | `WATCHDOG` |
| The Pi closes the port (the CDC DTR signal goes low; `tud_cdc_connected()` becomes false) | `DISCONNECT` |
| USB unplugged or suspended | `DISCONNECT` |

The Pi sends a command at least every 100 ms (a `PING` if nothing else), so a
running rig never comes close to 250 ms.

**When the watchdog runs.** It starts when the port is opened (DTR goes high)
or when the first valid frame arrives, whichever comes first. It stops when
the link is lost. So a controller that has never been connected stays in
`OFF` and does not trip by itself. It trips once per silence: the next valid
frame re-arms it.

**`DISCONNECT`** trips only if the watchdog was running or the state is
`ON`. Closing a port that was never used, or USB enumeration on its own,
does not trip.

The firmware should also use the RP2350's hardware watchdog, so that a
firmware hang resets the chip, and a reset always starts with every output
off.

**At power-on and after any reset**, every output must be 0 before USB
starts, and the state is `OFF`. The PWM pins and the gate-driver enable
(`MAG_EN`, section 12.3) must not float or glitch high during start-up. The
board has a 4.7 kΩ pull-down on each gate-driver input and a strong
pull-down (about 470 Ω, section 12.3) on `MAG_EN`. The
firmware must keep `MAG_EN` low until the state is `ON`.

## 6. States

| State | Outputs | `MAG_EN` | Accepts `SET` / `SETALL` | Left by |
|---|---|---|---|---|
| `OFF` | All 0 | Low | Yes (goes to `ON` if any value > 0) | `SET`/`SETALL` with a value > 0 |
| `ON` | As set | High | Yes | `OFF`, or every value set to 0 (to `OFF`); a trip; a fault |
| `TRIPPED` | All 0 | Low | No: `ERR,TRIPPED,send CLEAR first` | `CLEAR` (to `OFF`) |
| `FAULT` | All 0 | Low | No: `ERR,FAULT,<text>` | `CLEAR` once the fault condition has gone (to `OFF`) |

`TRIPPED` is latched on purpose. After a lost connection the magnets stay off
until the Pi has reconnected and deliberately sent `CLEAR`. A late or repeated
command can never turn them back on by itself.

## 7. Fault bits

Two hex digits in the `STATUS` reply. A bit stays set until `CLEAR` succeeds.

| Bit | Value | Name | Meaning |
|---|---|---|---|
| 0 | 0x01 | `OVERTEMP` | Not fitted on this board (no temperature sensing): always 0 |
| 1 | 0x02 | `OVERCURRENT` | Total controller current above 6.0 A (section 8) |
| 2 | 0x04 | `UNDERVOLT` | Supply voltage below 50.0 V (section 8) |
| 3 | 0x08 | `WATCHDOG` | Watchdog trip (section 5) |
| 4 | 0x10 | `DISCONNECT` | Port closed or USB lost (section 5) |
| 5 | 0x20 | `OVERVOLT` | Board supply voltage above 80.0 V (section 8) |
| 6-7 | | | Reserved, always 0 |

Bits 1, 2 and 5 put the controller in `FAULT`; bits 3-4 put it in `TRIPPED`.
If both kinds happen, `FAULT` wins (both bits are set).

## 8. Supply monitoring

The controller measures two things for the whole board (not per magnet):

- **Supply voltage:** the board's HV rail, fed from the 72 V, 6.66 A power
  supply.
- **Total current:** everything the controller draws from that supply.

Both are reported in every `STATUS` reply (millivolts and milliamps) and
checked continuously, whatever the state:

| Fault | Trips when | Condition gone (`CLEAR` accepted) when |
|---|---|---|
| `UNDERVOLT` | Supply below **50.0 V**, averaged over 5 ms | Supply at or above **52.0 V** |
| `OVERCURRENT` | Total current above **6.0 A**, averaged over 5 ms | Total current at or below **6.0 A** (it is, once the outputs are off) |
| `OVERVOLT` | Supply above **80.0 V**, averaged over **0.5 ms** | Supply at or below **75.0 V** |

- **Averaging:** the coil current ripples with every PWM cycle, so single
  readings are not compared with the limits. `UNDERVOLT` and `OVERCURRENT`
  use the average over the last 5 ms (at least 10 readings). `OVERVOLT` uses
  the average over the last 0.5 ms (at least 4 readings), because it has to
  act within about 1 ms (see below).
- **Tripping** turns every output off and drives `MAG_EN` low at once, then
  latches the fault (state `FAULT`), like the other faults.
- **The 2 V gap** for under-voltage stops a supply sitting near 50 V from
  clearing and re-tripping repeatedly.
- **Why over-voltage is needed:** each magnet's + end is wired to +72 V off
  the board, so every channel's freewheel current (MAG → L → D → board HV)
  returns to the magnets through CN1+ and the main fuse F19. If that feed
  opens while the supply still powers the magnets (F19 blown, CN1+ wire
  loose), the freewheel current charges the board's bulk capacitor U11
  (470 µF). With 6 A flowing, HV rises at about 13 V/ms. The input TVS
  (5.0SMDJ85A, breakdown ≥ 94.4 V) would then clamp it and absorb the
  freewheel power continuously until it failed. With every output off, the
  freewheeling stops and the coils' stored energy only lifts HV a few volts.
  So the trip must act before HV reaches about 90 V: within about 1 ms of
  passing 80 V.
- **The 80 V limit** leaves 8 V of margin above the nominal 72 V supply. If
  the supply's output is ever adjusted above about 76 V, revisit this limit.
- **Power:** the RP2350 is powered from the Pi over USB; the 72 V supply
  only powers the magnet outputs. So the controller runs, and answers on USB,
  whether the 72 V supply is on or not.
- **72 V supply off:** under-voltage applies all the time, including at
  power-on. With the supply off (or still ramping up), the controller is in
  `FAULT` with `UNDERVOLT`, and `CLEAR` is refused until the supply is at or
  above 52 V. The Pi shows the operator "magnet supply off" (section 9).
- **Supply lost while running:** under-voltage trips, every output goes off
  and the fault latches, so the magnets cannot come back on by themselves
  when the supply returns. The controller stays on USB and reports it.
- **The 6.0 A limit is below the supply's 6.66 A rating,** so the controller
  trips before the supply reaches its own current limit and lets its output
  voltage sag.
- **Short circuits** are handled by the power supply's built-in short-circuit
  protection. The firmware's under-voltage and over-current checks are slower
  (milliseconds) and are there for sustained over-current and a sagging
  supply.

The limits are constants in the firmware. The Pi does not set them.

## 9. How the Pi uses it

At start-up:

1. Find `FHE Magnet Controller` in `/dev/serial/by-id/` and open it.
2. `ID?`: check `FHE-MAGNETS`, protocol version `1` and 18 magnets; record the
   firmware version and board ID in the campaign log.
3. `OFF`, then `CLEAR`. If `CLEAR` is refused with `UNDERVOLT`, the 72 V
   supply is off or low. That is normal while the rig is idle, so it is not
   an error: the Pi shows "magnet supply off" and tries `CLEAR` again about
   once a second. Runs that need the magnets are refused until `CLEAR` has
   been accepted. A refusal with `OVERVOLT` is an error, not a normal idle
   condition: it is reported to the operator.
4. `STREAM,80`. If no `TLM` line arrives for 50 ms after that, the Pi treats
   the controller as lost (safe state), just like a missing reply.
5. From then on, a `PING` whenever nothing else was sent for 100 ms.

The Pi shows the latest supply voltage and current on the calibration and
testing pages, and writes the latest values into every campaign log row
(about 80 rows per second, so each row has the newest telemetry line).

The rig's Stop button and safe state send `OFF`. The Pi puts the whole rig in
the safe state and reports it to the operator on any of these:

- any `ERR`;
- a missing reply (50 ms);
- a `PONG` with an unexpected state, for example `TRIPPED` during a campaign;
- the controller disappearing from USB (cable unplugged, or a USB or
  firmware fault).

When the controller reappears, the Pi repeats the start-up steps above; it
never resumes a run by itself.

## 10. Example session

```
Pi -> $ID?*32
   <- $ID,FHE-MAGNETS,1,1.0.0,E6614103E7452D2F,18*0A
Pi -> $OFF*4F
   <- $OK*04
Pi -> $CLEAR*59
   <- $OK*04
Pi -> $PING*10
   <- $PONG,OFF*75
Pi -> $SET,7,2048*7B
   <- $OK*04
Pi -> $SET,7,5000*70
   <- $ERR,RANGE,pwm must be 0-4095*5D
Pi -> $SET,7,2048*7C                    (corrupted: wrong checksum)
   <- $ERR,CHECKSUM*64
      ... the rig software crashes; nothing arrives for 250 ms:
      the controller turns all outputs off and goes to TRIPPED ...
Pi -> $PING*10                          (software restarted)
   <- $PONG,TRIPPED*74
Pi -> $SET,7,2048*7B
   <- $ERR,TRIPPED,send CLEAR first*34
Pi -> $STATUS?*2B
   <- $STATUS,TRIPPED,08,71920,35,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0*69
Pi -> $CLEAR*59
   <- $OK*04
```

## 11. Firmware test checklist

1. `ID?` reply matches section 4; USB descriptors match section 1.
2. Every example in section 10 gives exactly the reply shown.
3. A wrong checksum, a missing `*`, a line with no `$`, a 200-byte line, and
   `SET,19,100` change no output.
4. `SETALL` with one value out of range changes no output.
5. Outputs go to 0 within 300 ms of the last frame when the Pi stops sending
   (measure on a PWM pin with a scope).
6. Outputs go to 0 at once when the port is closed and when the cable is
   unplugged.
7. After a trip, `SET` is refused until `CLEAR`.
8. Power-on: no PWM pin goes high before the first `SET` (scope on start-up).
9. Random bytes at any baud rate (for example a Vertiq packet sent at
   921600 baud) change no output.
10. Under-voltage: with magnets on, lower the supply (bench supply) below
    50 V: outputs go off, `STATUS` shows `FAULT`, `04`. `CLEAR` is refused at
    51 V and accepted at 52 V or above.
11. Over-current: with a load drawing just over 6 A (or the trip level
    temporarily lowered in a test build), outputs go off and `STATUS` shows
    `FAULT`, `02`. Normal PWM ripple at full calibration power does not trip.
12. 72 V supply off, USB connected: `PING` replies `PONG,FAULT`, `STATUS`
    shows `UNDERVOLT` (`04`), and `CLEAR` is refused. Switch the supply on:
    `CLEAR` is accepted once it is at or above 52 V. No PWM pin goes high
    during the ramp (scope).
13. Supply switched off while magnets are on: outputs go off, `STATUS` shows
    `FAULT`, `04`, and they stay off when the supply comes back until
    `CLEAR`.
14. `STREAM,80`: 80 `TLM` lines per second (count over 60 s: 4800 +/- 1), the
    sequence number has no gaps, and command replies still arrive within
    10 ms while streaming. `STREAM,0` stops it; closing and reopening the
    port leaves it stopped.
15. `STATUS` and `TLM` voltage and current agree with a meter within the
    accuracy the hardware is designed for.
16. Magnets 17 and 18 (PIO, section 12.2): with each set to 0, 1, 2048, 4094
    and 4095 in turn, the scope shows the same frequency and duty as a
    hardware-PWM channel at the same value. Changing magnets 9 and 10 does
    not change magnets 17 and 18, and the reverse.
17. `OFF`, a watchdog trip and a fault each drive GP16 and GP17 low
    (including when they were high mid-period), and they stay low.
18. `MAG_EN` (section 12.3): low from power-on, through reset and BOOTSEL,
    and in `OFF`, `TRIPPED` and `FAULT`; high only in `ON`. Check on a scope
    together with one PWM pin across power-on and a watchdog trip.
19. Over-voltage: with magnets on, raise the bench supply above 80 V (no
    higher than 84 V, below the 85 V TVS stand-off), or use a test build
    with the limit temporarily lowered. Outputs go off, `STATUS` shows
    `FAULT`, `20`, and `CLEAR` is refused until the supply is at or below
    75 V. Measure the time from crossing the limit to `MAG_EN` low: it must
    be under 1 ms.
20. PWM phase stagger (section 12.1): with every magnet at 2048, the scope
    shows the channels' rising edges spread across the period, not aligned.

## 12. Board-specific requirements (HFMC v0)

The firmware targets the **v1 board** only; v0 will not be built. Pin
numbers refer to the Raspberry Pi Pico 2 module (plain Pico 2, RP2350A, Arm
cores). The magnet pins are unchanged from v0, and v1 adds `MAG_EN`. Check
the pins against the v1 schematic when it is done.

**No stdio.** The Pico SDK's default UART is on GP0/GP1, which drive magnets
10 and 9. The firmware must not enable stdio on the UART or on USB (it has its
own CDC port).

### 12.1 PWM outputs

| Magnet | GPIO | Pico pin | Generated by |
|---|---|---|---|
| 1 | GP9 | 12 | PWM slice 4 B |
| 2 | GP8 | 11 | PWM slice 4 A |
| 3 | GP7 | 10 | PWM slice 3 B |
| 4 | GP6 | 9 | PWM slice 3 A |
| 5 | GP5 | 7 | PWM slice 2 B |
| 6 | GP4 | 6 | PWM slice 2 A |
| 7 | GP3 | 5 | PWM slice 1 B |
| 8 | GP2 | 4 | PWM slice 1 A |
| 9 | GP1 | 2 | PWM slice 0 B |
| 10 | GP0 | 1 | PWM slice 0 A |
| 11 | GP10 | 14 | PWM slice 5 A |
| 12 | GP11 | 15 | PWM slice 5 B |
| 13 | GP12 | 16 | PWM slice 6 A |
| 14 | GP13 | 17 | PWM slice 6 B |
| 15 | GP14 | 19 | PWM slice 7 A |
| 16 | GP15 | 20 | PWM slice 7 B |
| 17 | GP16 | 21 | **PIO** (section 12.2) |
| 18 | GP17 | 22 | **PIO** (section 12.2) |

- **Frequency:** 150 MHz system clock, divider 1, wrap 4095, giving
  36.62 kHz. The output filter of each channel (1 mH, 11 µF, corner about
  1.5 kHz) is designed for this frequency. Do not change it without
  rechecking the filter.
- **Full on:** a value of 4095 must give 100 % duty. With wrap 4095, a
  compare level of 4095 gives only 4095/4096, so the firmware writes 4096
  for a value of 4095.
- **Phase stagger:** start the slices (and the PIO channels) with their
  counters offset across the period, rather than all from 0. This spreads
  the channels' current pulses and cuts the ripple current in the bulk
  capacitor U11. The A and B channels of one slice share a counter, so the
  stagger is per slice: 8 slices plus 2 PIO channels, about 36° apart.
- The output stage is voltage mode (coil voltage ≈ duty × HV). Below about
  27 % duty (value ≈ 1100), the converter runs in discontinuous conduction
  with 100 Ω coils, and the coil voltage rises above duty × HV. The
  firmware does not correct for this; the Pi's force tracking does.

### 12.2 Magnets 17 and 18 on PIO

On the RP2350A, GP16 and GP17 are connected to PWM slice 0, the same slice
as GP0 and GP1 (magnets 10 and 9). PWM slices 8–11 exist only on GPIO 32–47
(RP2350B). Driving GP16 and GP17 from hardware PWM would make magnet 17
copy magnet 10 and magnet 18 copy magnet 9. So:

- GP16 and GP17 are driven by PIO state machines, never by the PWM block
  (their GPIO function is PIO, not PWM).
- Same period (36.62 kHz, 4096 steps) and the same 0–4095 meaning as the
  hardware channels, including 0 = always low and 4095 = always high.
- **How the firmware does it:** each period is exactly 4096 system-clock
  cycles, like the hardware channels.
  - Values 1–4094 run through the PIO program. Its fixed overhead limits the
    high time to 2–4090 cycles: a value of 1 gives 2 cycles, and 4091–4094
    give 4090 cycles. That is an error of at most 0.1 % of the period.
  - Values 0 and 4095 use the GPIO output override (always low, always
    high), so they are exact.
- A new value is loaded at a period boundary (no partial periods). It takes
  effect in the same period as the hardware channels for `SETALL`
  (section 4).
- **Turning off:** `OFF`, every trip and every fault must force GP16 and
  GP17 low at once. Stopping a state machine leaves its pin at its last
  level, so stopping is not enough. Drive the pins low, for example by
  forcing a `set pins, 0` with `pio_sm_exec`, or by switching the pins to
  SIO output low, then stop or hold the state machines.
- After any reset, GP16 and GP17 stay low (pull-down) until the PIO program
  is loaded and its value is 0.

### 12.3 Gate-driver enable (`MAG_EN`)

All 18 UCC27524 EN pins (ENA and ENB on each of the 9 drivers) are tied to
one GPIO, `MAG_EN`, with a pull-down to GND.

Each EN pin has an internal 200 kΩ pull-up to the driver's 12 V supply, so 18
in parallel act as about 11 kΩ to 12 V. The pull-down must hold the net below
the 0.8 V minimum enable-low threshold while the Pico is not driving it, so it
must be about 470 Ω. A value of 4.7 kΩ would leave the net at about 3.6 V,
with the drivers enabled.
- When `MAG_EN` drives high, the GPIO sources about 6 mA into the pull-down.
  The firmware therefore sets its drive strength to 12 mA, which keeps it
  well above the 2.3 V maximum enable-high threshold.

| Signal | GPIO | Pico pin |
|---|---|---|
| `MAG_EN` | GP18 (v1) | 24 |

- `MAG_EN` is low (drivers disabled, all gates low) in `OFF`, `TRIPPED` and
  `FAULT`, and from power-on and reset until the firmware enters `ON`.
- **Turning on:** load the PWM values first, then drive `MAG_EN` high.
- **Turning off** (`OFF`, any trip, any fault): drive `MAG_EN` low first,
  then set every PWM value to 0. `MAG_EN` is a second, independent way of
  turning everything off, so a stuck PWM pin cannot keep a magnet on.

### 12.4 Analog inputs

| Signal | GPIO | Pico pin | Circuit |
|---|---|---|---|
| Supply (HV) voltage | GP28 (ADC2) | 34 | Divider 100 kΩ / 3.3 kΩ (R37/R38) with 100 nF (C75): 72 V → 2.30 V. Full scale (3.3 V) ≈ 103 V. |
| Total current | GP27 (ADC1) | 32 | Low-side shunt U13 (RL1632T4F-R005-FNH, 5 mΩ ±1 %) → INA180A2 (gain 50) → 1 kΩ / 1 µF (R39/C76). Current = V_ADC / (50 × 5 mΩ): 3.22 mA per ADC count. 6 A gives 1.5 V; full scale is 13.2 A. |

- The ADC reference is the Pico's 3.3 V rail. Calibrate both channels at
  test (item 15) and store the calibration constants in the firmware.
- The supply ADC must be sampled often enough for the 0.5 ms `OVERVOLT`
  averaging: at least 4 readings in 0.5 ms, so at least 8 kHz. The firmware
  samples current and supply alternately at 20 kS/s in total, which is
  10 kS/s each.
  - 5 readings make the 0.5 ms average, and 50 make the 5 ms averages.
  - The limits are checked after every pair of readings.
- The current filter (1 kΩ / 1 µF, 160 Hz) averages the PWM current pulses.
  Its 1 ms time constant is acceptable for the 5 ms over-current averaging.
- The v1 layout moves U14 next to the shunt and the HV divider next to the
  Pico. Neither changes the firmware, but update this table if any resistor
  values change.

### 12.5 Other pins

- **GP25:** the Pico 2's LED. It is steady in `ON`, blinks briefly once a
  second in `OFF`, and flashes at 4 Hz in `TRIPPED` and `FAULT`.
- **Free:** GP19–GP22 and GP26 (ADC0). Keep GP26 free for a future analog
  input, for example a temperature sensor for `OVERTEMP`.

## 13. Change log

| Rev | Date | Change |
|---|---|---|
| 1 | 2026-12-01 | Draft written in motorTester (`docs/magnet_controller_protocol.md`, branch `control-software`, 6d53ccd). |
| 2 | 2026-12-02 | Copied into HFMC as the master firmware spec. Added: magnets 17 and 18 on PIO (12.2); `OVERVOLT` fault, bit 5 (0x20), trip above 80.0 V averaged over 0.5 ms, clear at or below 75.0 V (sections 7, 8, 9); `MAG_EN` gate-driver enable (5, 6, 12.3); pin map, PWM frequency, full-on and phase-stagger requirements (12.1); analog input requirements (12.4); test items 16–20. The protocol version stays 1. `OVERVOLT` uses a previously reserved bit, but the Pi must still learn its name and treat it as an error (section 9). |
| 3 | 2026-12-02 | Target is the v1 board only (plain Pico 2); `MAG_EN` on GP18. Shunt value added: 5 mΩ, 3.22 mA per count (12.4). Defined what was left open: argument checks before state checks (2); `ERR,FAULT` text for a refused `SET`/`SETALL` (4); `CLEAR` in `OFF`/`ON` replies `OK`, and in `TRIPPED` is refused while a fault condition is present (4); when the watchdog and `DISCONNECT` apply (5). Added: no stdio, because the default UART is on GP0/GP1 (12); PIO duty limits (12.2); ADC sampling scheme (12.4); LED (12.5). First firmware written (`firmware/`, 0.1.0). Nothing changes for the Pi. |
| 4 | 2026-12-02 | `MAG_EN` drives all 18 EN pins against their internal 200 kΩ pull-ups to 12 V. The pull-down must be about 470 Ω, and the GPIO is set to 12 mA drive (12.3). Nothing changes for the Pi. |
