# Pad Printing Machine Controller — Setup Guide

Companion document to `pad_printer_controller.ino`. Covers hardware
specifications, wiring, and first-time/every-time configuration.

> ⚠️ **This machine has no Z-axis limit switch and performs no automatic
> homing.** Every single power-on requires the operator to manually jog
> the pad through a 3-point setup sequence before any cycling is
> possible. See §5 and §6 — this is the most important part of this
> document.

---

## 1. Bill of Materials / Core Hardware

| Component | Notes |
|---|---|
| Arduino board | Must have at least one interrupt-capable digital pin available for the encoder CLK signal (see §3 wiring notes) |
| DRV8825 stepper driver module | Configured for **full-step** (M0/M1/M2 jumpers all removed / LOW) |
| Stepper motor | 1.8°/step (200 steps/rev), NEMA-class, current rating matched to your DRV8825 current-limit setting |
| Lead screw | 2 mm pitch |
| ~~Z-axis limit switch~~ | **Not used in this configuration** — position is set manually every power-on |
| Solenoid valve + driver circuit | MOSFET or relay module rated for the valve coil's voltage (12V or 24V) and current — **do not drive the coil directly from an Arduino pin** |
| Foot pedal | Normally open switch |
| Rotary encoder w/ push button | Standard 2-bit quadrature (CLK/DT) + integrated pushbutton |
| Passive piezo buzzer | Must be passive (tone-driven), not a self-oscillating active buzzer |
| OLED display | SH1106-based, 128×64, I2C interface, driven via the U8g2 library in page-buffer mode |

---

## 2. Motion Specifications

| Parameter | Value |
|---|---|
| Motor step angle | 1.8° (200 full steps/revolution) |
| DRV8825 microstepping | Full step (1×) — M0/M1/M2 all LOW |
| Lead screw pitch | 2 mm/revolution |
| **Steps per mm** | **100** (200 ÷ 2) |
| Step resolution | 0.01 mm/step |
| Manual jog increment | 1 encoder detent = 1 step = 0.01 mm (fine control only, no fast-jog mode) |

Full-step was chosen deliberately for **speed over resolution**: fewer
pulses per mm means a lower step-pulse rate is needed to hit the same
real-world travel speed, leaving more headroom before hitting a
step-rate ceiling.

### Tunable settings (persisted in EEPROM)

| Setting | Default | Equivalent |
|---|---|---|
| Max speed | 6000 steps/s | 60 mm/s |
| Acceleration | 8000 steps/s² | 80 mm/s² |
| Auto delay | 1000 ms | pause between auto-mode cycles |
| Jog speed (fixed, not user-tunable) | 800 steps/s | 8 mm/s — deliberately slow/controlled for manual jogging |

### What is NOT persisted in EEPROM

**Safety, object, and cliché positions are never saved.** They are
re-established from scratch every single power-on via the manual jog
sequence (§6). This is a deliberate safety choice — a remembered
position from a prior session may no longer be physically true (screw
adjusted, tooling changed, machine moved), so nothing is assumed.

### Valid ranges (enforced by firmware, EEPROM-validated on load)

| Setting | Range |
|---|---|
| Speed | 100 – 30,000 steps/s |
| Acceleration | 50 – 30,000 steps/s² |
| Auto delay | 0 – 10,000 ms |
| Cycle counter | 0 – 9,999,999 (auto-resets past this) |

---

## 3. Pin Assignments & Wiring

This layout is written for **Uno/Nano-class boards** specifically —
STEP/DIR were deliberately placed on D12/D13 (not the more "obvious"
D2/D3) so that D3 stays free for the encoder CLK, since D2/D3 are the
*only* pins on these boards that support hardware interrupts.

| Arduino Pin | Function | Wiring Notes |
|---|---|---|
| D3 | Rotary encoder CLK | Interrupt-capable on Uno/Nano — this is why it's here and not D2/D8 |
| D4 | Stepper ENABLE | → DRV8825 ENABLE (active LOW — driver is enabled when this pin is LOW) |
| D5 | *(unused)* | No limit switch in this configuration |
| D6 | Solenoid valve control | → external MOSFET/relay gate/coil input, **not** the valve coil directly |
| D7 | Foot pedal | `INPUT_PULLUP`; wire normally-open to GND |
| D9 | Rotary encoder DT | Polled inside the CLK interrupt handler |
| D10 | Rotary encoder pushbutton | `INPUT_PULLUP`; wire normally-open to GND |
| D11 | Piezo buzzer | Passive buzzer, driven via `tone()` |
| D12 | Stepper STEP | → DRV8825 STEP |
| D13 | Stepper DIR | → DRV8825 DIR — note: D13 is tied to the onboard LED on most Uno/Nano boards, so the LED will flicker with direction changes. Harmless, just expected. |
| I2C (SDA/SCL) | OLED SH1106 128×64 | A4/A5 on Uno/Nano — no collision with any pin above |

All switches (pedal, encoder button) are wired **normally open to
ground**, read with internal pull-ups (`INPUT_PULLUP`), so a
pressed state reads LOW.

### I2C pin locations by board

| Board | SDA | SCL |
|---|---|---|
| Uno / Nano / Pro Mini | A4 | A5 |
| Leonardo / Micro | D2 | D3 |
| Mega 2560 | D20 | D21 |
| Most 32-bit boards (SAMD, ESP32, etc.) | dedicated SDA/SCL pins | — |

> ⚠️ **This exact pin map is for Uno/Nano.** If you use a Leonardo or
> Micro instead, its I2C pins are D2/D3 — which would collide with the
> encoder CLK pin here. On those boards, move the encoder CLK to
> whichever pins are interrupt-capable there, and move I2C-conflicting
> pins as needed. If you use a 32-bit board (SAMD/ESP32/etc.), most
> digital pins support interrupts, so you have more freedom to
> rearrange without hitting this constraint at all.

### Encoder interrupt requirement — read this first

On classic ATmega328 boards (**Uno, Nano**), only **D2 and D3** support
`attachInterrupt()`. This pin map puts the encoder CLK signal on **D3**
for exactly this reason, and moves STEP/DIR to D12/D13 to keep D2/D3
free (D2 itself is left unused). The sketch still checks this at boot
and prints a warning to the Serial Monitor (115200 baud) if the chosen
CLK pin can't be attached — useful confirmation if you switch boards or
change `PIN_ENCODER_CLK`.

---

## 4. Solenoid Valve Driver Circuit

The Arduino **cannot** switch a 12V or 24V solenoid coil directly. Pin
D6 must drive an external circuit:

- **MOSFET module**: logic-level N-channel MOSFET, gate driven from
  D6, coil in the drain path, flyback diode across the coil.
- **Relay module**: opto-isolated relay board, D6 → relay input,
  contacts switch the coil's supply.

Confirm the driver circuit's coil-side voltage/current rating matches
your actual valve before wiring it up. The solenoid stays de-energized
(OFF) throughout the entire manual jog-setup sequence (§6) and on every
power-up/reset, regardless of what point a prior cycle was interrupted
at — this is a deliberate fail-safe.

---

## 5. Machine Cycle Sequence (reference)

1. Ink cup retracts — solenoid **ON** (D6 HIGH, coil energized)
2. Pad descends to **cliché position** (pick up ink; pneumatic pump "unset")
3. Pad rises to **safety position** (safe transit height)
4. Ink cup extends — solenoid **OFF** (D6 LOW, coil de-energized, cliché refills)
5. Pad descends to **object position** (print on item; pneumatic pump "set")
6. Pad rises to **safety position** (cycle complete)

Unlike the earlier "clearance margin" concept, **safety height is not
calculated — it is the exact height the operator jogs to and confirms**
at the start of every session (§6). It also defines step zero for that
entire session.

---

## 6. Mandatory Manual Setup Sequence (every power-on)

This runs automatically at boot, before the main screen or any menu is
reachable. **There is no skip or cancel path** — it must be completed
every time the machine powers on or resets.

| Step | What happens | Encoder rotate | Encoder press |
|---|---|---|---|
| 1. **Safety height** | Jog the pad to the safe/clearance transit height | Moves pad up/down, 1 step (0.01mm) per detent | Confirms this point **and sets it as step zero** for the session |
| 2. **Object height** | Jog down from safety to the print/product height (pump "set" position) | Moves pad down (jogging past zero is clamped) | Confirms object height, then pad auto-returns to zero |
| 3. **Cliché height** | Jog down from safety to the ink-pickup height (pump "unset" position) | Moves pad down (jogging past zero is clamped) | Confirms cliché height, then pad auto-returns to safety/zero |
| 4. **Mode select** | Choose the operating mode for this session | Toggles between AUTO / SEMI | Confirms mode and enters normal operation |

**Important behaviors to know:**

- Object and cliché heights are **constrained to be at or below safety
  height** (safety/zero is the top of usable travel during setup) —
  the firmware clamps jogging attempts that would go above zero.
- After confirming object height, and again after confirming cliché
  height, the pad **automatically returns to zero** before the next
  step, so you always jog down from a known reference point rather
  than from wherever the previous point happened to be.
- The solenoid/pneumatic pump is **never toggled during this
  sequence** — "pump set/unset" in the step names describes what state
  the pump will be in *during actual cycling* at that height, not an
  instruction happening live while you jog.
- Jog motion uses a slower, fixed jog speed (not your tuned max
  speed/acceleration) for safer manual control.
- Mode (Auto/Semi) **is** remembered in EEPROM after first being set,
  but Safety/Object/Cliché positions are **never** remembered — those
  three must be re-set every power-on without exception.

### After setup completes

The main screen appears, motion settings (speed/acceleration) switch
from the slow jog defaults to your tuned values, and the machine is
ready to cycle in whichever mode you selected.

- **Semi-Auto**: foot pedal triggers one single cycle. Additional
  presses during an active cycle are ignored.
- **Auto**: cycles run continuously, with the configured Auto Delay
  pause between each one.

### Setup menu (post-boot, IDLE only)

Separate from the mandatory jog sequence above — this is for tuning,
reached by pressing the encoder button from the main screen while the
machine is IDLE.

| Menu Item | What it does |
|---|---|
| Mode | Toggle AUTO / SEMI (can also be changed here later without redoing the jog sequence) |
| Max Speed | Stepper max speed, steps/s |
| Acceleration | Stepper acceleration, steps/s² |
| Auto Delay | Pause between cycles in Auto mode |
| Buzzer | Enable/disable audio feedback |
| Zero Counter | Reset the cycle counter to 0 |

| Action | Result |
|---|---|
| Press encoder button (from main screen) | Enter menu, land on first item |
| Rotate encoder (viewing an item, not editing) | Move to next/previous menu item |
| Press encoder button (viewing an item) | Enter edit mode for that item |
| Rotate encoder (in edit mode) | Change the value |
| Press encoder button (in edit mode) | Save value, advance to next item |
| **Hold** encoder button (long press) | Cancel edit / exit menu to main screen **without saving** the item currently being edited |
| After last menu item | Returns to main screen automatically |

> Note: the setup menu can only be entered/navigated while the machine
> is **IDLE**. It's locked out while a print cycle is running, to
> prevent editing speed or mode values mid-motion.

---

## 7. Buzzer Feedback Reference

| Event | Tone |
|---|---|
| Encoder rotation (per detent) | 1000 Hz, 5 ms |
| Entering menu / selecting item | 2000 Hz, 30 ms |
| Setting confirmed/saved | 2500 Hz, double 50 ms beep |
| Cycle complete | Ascending 2000→2500→3000 Hz |
| Jog-setup step confirmed | 1500 Hz, double 100 ms beep |
| Startup ready (mode confirmed, entering normal operation) | Ascending 600→800→1000 Hz |
| Error | 500 Hz, double 200 ms beep |

All tones are silenced if Buzzer is set to OFF in the menu.

---

## 8. First Power-On Checklist

1. **Wire everything per §3** before applying power. Double-check the
   solenoid driver circuit.
2. **Power on.** Firmware loads tuning settings from EEPROM (or
   defaults, if none saved yet) and immediately shows **Step 1: Safety
   height**.
3. **Jog the pad to your safe/clearance height** (high enough that the
   pneumatic cup can extend/retract without hitting the pad) and press
   the encoder button to confirm. This becomes zero.
4. **Jog down to your object/print height** and confirm.
5. **Jog down to your cliché/ink-pickup height** and confirm.
6. **Select Auto or Semi-Auto mode** and confirm.
7. The main screen appears — the machine is ready.
8. **Test in Semi-Auto mode first** (single cycle per foot pedal
   press) even if you plan to use Auto mode, to visually confirm the
   three heights are correct before running continuous cycles.
9. Repeat steps 2–6 **every time the machine is power-cycled** — this
   is not a one-time setup.

---

## 9. Troubleshooting

| Symptom | Likely cause |
|---|---|
| Encoder skips or double-counts steps during jog setup | CLK pin isn't truly interrupt-capable on your board — check Serial Monitor warning at boot |
| Display blank | Wrong I2C address (default `0x3C`) or wiring; check SDA/SCL for your specific board |
| Pad crashes into cliché or product | A jog point was confirmed at the wrong height — redo the setup sequence carefully, watching the live step/mm readout on the OLED |
| Can't jog object/cliché height above the safety point | This is intentional — see §6, jogging is clamped so object/cliché can't exceed safety/zero |
| Solenoid doesn't fire | Check driver circuit wiring and coil voltage rating, not just the Arduino pin |
| Machine won't leave the setup screens | The jog sequence has no skip path by design — all four steps (safety, object, cliché, mode) must be confirmed with the encoder button |
| Mode reverts unexpectedly after power-off | Only Mode is saved to EEPROM between sessions; if EEPROM was invalid/corrupted it resets to the SEMI default — re-confirm mode at the next boot's mode-select step |
