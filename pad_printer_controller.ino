/*
  =====================================================================
  PAD PRINTING MACHINE CONTROLLER
  =====================================================================
  Controls an automated pad printing machine:
    - Pneumatic ink cup actuator via solenoid valve
    - Z-axis stepper motor via DRV8825 driver
    - I2C SH1106 OLED (128x64) UI with rotary encoder navigation,
      driven via U8g2 in page-buffer mode for a smaller RAM footprint
    - Foot pedal for semi-automatic single-cycle triggering

  MACHINE SEQUENCE (one full print cycle):
    1. Ink cup retracts   (solenoid ON  / coil energized)
    2. Pad descends to CLICHE position   (pick up ink, pump "unset")
    3. Pad rises to SAFETY position      (safe transit height)
    4. Ink cup extends    (solenoid OFF / coil de-energized, refills cliche)
    5. Pad descends to OBJECT position   (print on item, pump "set")
    6. Pad rises to SAFETY position      (cycle complete)

  ---------------------------------------------------------------------
  *** NO LIMIT SWITCH / NO HOMING -- READ THIS BEFORE ANYTHING ELSE ***
  ---------------------------------------------------------------------
  This machine has NO Z-axis limit switch and performs NO automatic
  homing. There is no absolute position reference at all. Instead,
  EVERY power-on requires the operator to manually jog the pad, via
  the rotary encoder, through a mandatory 3-point setup sequence
  BEFORE any cycling (auto or semi-auto) is possible:

    1. SAFETY height  -- jog to the safe/clearance transit height.
                          Confirming this point sets it as STEP ZERO
                          for the rest of this power-on session.
    2. OBJECT height   -- jog DOWN from safety to the print/product
                          height (where the pneumatic pump is "set" /
                          engaged during the cycle).
    3. CLICHE height   -- jog DOWN from safety to the ink-pickup
                          height (where the pneumatic pump is "unset" /
                          disengaged during the cycle).
    4. MODE SELECT      -- choose AUTO or SEMI for this session.

  Only after all four steps are confirmed does the machine fall
  through to normal operation. This sequence is MANDATORY on every
  single power-on/reset -- nothing is remembered from a previous
  session, by deliberate design choice (no assumed position is ever
  safer than a remembered one that may no longer be physically true
  after the machine was powered off).

  Because safety height becomes zero and is jogged to FIRST, and
  object/cliche are jogged to FROM that zero, object and cliche
  positions are enforced to be at or below zero (safety is the top of
  the usable travel range for this setup flow).

  The solenoid stays OFF/idle for the ENTIRE jog-setup sequence --
  "pump set/unset" in the naming above describes what state the pump
  is in during actual cycling at that height, it is not toggled live
  while jogging.

  ---------------------------------------------------------------------
  PIN ASSIGNMENT TABLE
  ---------------------------------------------------------------------
    Pin 3   Rotary encoder CLK  (interrupt-capable on Uno/Nano -- only
            D2 and D3 support attachInterrupt() on ATmega328 boards.
            STEP/DIR were deliberately moved off D2/D3 to free this up.)
    Pin 4   Stepper ENABLE      -> DRV8825 ENABLE (active LOW on DRV8825)
    Pin 5   (unused -- no limit switch in this configuration)
    Pin 6   Solenoid valve control (drives external MOSFET/relay, NOT
            the coil directly -- coil is 12V or 24V, needs a driver
            circuit rated for the coil current/voltage)
    Pin 7   Foot pedal input (INPUT_PULLUP, normally open to GND)
    Pin 9   Rotary encoder DT   (read by polling, inside ISR)
    Pin 10  Rotary encoder push button (INPUT_PULLUP)
    Pin 11  Piezo buzzer (passive, tone()-driven)
    Pin 12  Stepper STEP        -> DRV8825 STEP
    Pin 13  Stepper DIR         -> DRV8825 DIR (Note: D13 is tied to
            the onboard LED on most Uno/Nano boards -- this is fine as
            a DIR output, but the LED will flicker with direction
            changes; harmless, just expected)
    I2C     SH1106 OLED 128x64 (board-specific SDA/SCL --
            Uno/Nano: A4/A5, which do not collide with any pin above)

  All switches wired normally-open to ground (INPUT_PULLUP, LOW = active).

  This pin map is written for Uno/Nano-class boards specifically (only
  D2/D3 support attachInterrupt() on those boards). If you use a
  different board with more interrupt-capable pins, you are free to
  move the encoder CLK and reclaim D3 for something else -- just update
  PIN_ENCODER_CLK and re-check for collisions with your board's I2C
  pins (e.g. Leonardo/Micro use D2/D3 for I2C, so this exact pin map
  would collide there -- move STEP/DIR/CLK further if using one of
  those boards).

  ---------------------------------------------------------------------
  IMPORTANT WIRING / PLATFORM NOTE
  ---------------------------------------------------------------------
  On the classic ATmega328 boards (Uno/Nano), only D2 and D3 support
  external interrupts via attachInterrupt(). The pin map above puts
  the encoder CLK on D3 for exactly this reason, and moves STEP/DIR to
  D12/D13 to keep D2/D3 free. D2 itself is left unused/available.
  If you move to a board with more interrupt-capable pins (32u4, SAMD,
  ESP32, etc.), you can rearrange pins freely as long as you keep
  PIN_ENCODER_CLK on a pin that supports attachInterrupt() on your
  specific board -- the sketch checks this at boot and prints a
  warning to Serial if the chosen pin can't be attached.
  This sketch uses attachInterrupt(digitalPinToInterrupt(...)) so it
  will simply fail to attach on a pin that doesn't support it --
  check the serial output at boot, which reports success/failure.

  ---------------------------------------------------------------------
  MOTION MATH FOR THIS MACHINE (calculated for the confirmed hardware)
  ---------------------------------------------------------------------
  Motor: 1.8 deg/step  -> 200 full steps / revolution
  DRV8825 microstepping jumpers (M0/M1/M2): ALL LOW -> FULL STEP (1x)
  Lead screw pitch: 2 mm / revolution

  steps_per_mm = (200 steps/rev * 1 microstep/step) / 2 mm/rev
               = 100 steps/mm

  Full-step was chosen deliberately for SPEED over resolution: fewer
  pulses per mm means a lower step-pulse rate is needed to hit the same
  real-world travel speed (mm/s), which is easier for the Arduino to
  generate reliably and leaves more headroom before hitting a step-rate
  ceiling. Step resolution at this ratio is 0.01mm/step, which is also
  the fixed jog increment used during the manual setup sequence (one
  encoder detent = one step = 0.01mm).

  ---------------------------------------------------------------------
  DESIGN DECISIONS / DEVIATIONS FROM A NAIVE READING OF THE BRIEF
  (documented here since they affect behavior -- confirm these match
  your expectations before relying on the machine unattended)
  ---------------------------------------------------------------------
  1. ARBITRATION BETWEEN MENU AND CYCLE STATE MACHINES: the setup menu
     can only be entered/navigated while the cycle state machine is
     IDLE. If a cycle is running, encoder button presses are ignored
     for menu purposes (editing speed/positions mid-cycle would be
     unsafe). The main screen still updates live during a cycle.
  2. ENCODER LONG-PRESS = CANCEL (setup menu only): holding the encoder
     button down (LONG_PRESS_MS) while in the setup menu exits to the
     main screen WITHOUT saving the item currently being edited. The
     mandatory jog-setup sequence at boot has NO cancel/skip path by
     design -- it must be completed to reach normal operation.
  3. NO HOMING, NO LIMIT SWITCH: replaced entirely by the mandatory
     manual 3-point jog sequence described above. There is no timeout
     or failure mode for this sequence since it is operator-paced and
     manually confirmed at each step.
  4. SOLENOID DEFAULTS OFF (de-energized / cup extended state) on
     power-up, after any reset, and throughout the entire jog-setup
     sequence, regardless of what step a prior cycle was interrupted
     at. This is a deliberate fail-safe: we never assume the physical
     valve state matches software state after an unplanned reset, and
     we never energize the valve while the operator is jogging.
  5. clearancePos IS the safety height set during jog-setup, established
     fresh every power-on -- there is no separate "clearance margin"
     setting anymore, since safety height is now explicitly set by the
     operator rather than computed from plate/product + a margin.
  6. OBJECT/CLICHE POSITIONS ARE CONSTRAINED to be reachable by jogging
     DOWN from safety height (i.e. safety/zero is enforced as the top
     of usable travel for this setup flow) -- jogging attempts past
     zero during object/cliche setup are clamped at zero.
  7. MODE SELECTION MOVED INTO BOOT SEQUENCE: Auto/Semi mode is chosen
     as the last step of the mandatory setup flow (not buried in the
     setup menu), since the brief now specifies mode is decided before
     each session's cycling begins. It can still be changed later via
     the setup menu without re-doing the whole jog sequence.
  8. ENCODER DEBOUNCE: a short minimum-interval debounce (separate
     from the foot pedal's 50ms) is applied between CLK edges to
     reduce double-counting on cheap encoders, since the brief did not
     specify one.

  ---------------------------------------------------------------------
  REQUIRED LIBRARIES (install via Arduino Library Manager)
  ---------------------------------------------------------------------
    - AccelStepper       (Mike McCauley)
    - U8g2                (oliver / olikraus) -- SH1106 driver, page-buffer mode
    - Wire                (built-in)
    - EEPROM              (built-in)
  =====================================================================
*/

#include <AccelStepper.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <EEPROM.h>

// =====================================================================
// STATE MACHINE ENUM TYPES
// (Declared immediately after the includes, before any function
// definition. The Arduino IDE auto-generates forward prototypes for
// every function and inserts them right after the last #include --
// if these enums were defined further down the file, near the
// functions that use them, the auto-generated prototypes would
// reference a type that doesn't exist yet and fail to compile. See
// SETUP.md / header notes for details.)
// =====================================================================
enum SetupState {
  SETUP_SAFETY,
  SETUP_OBJECT,
  SETUP_CLICHE,
  SETUP_MODE_SELECT,
  SETUP_DONE
};

enum CycleState {
  CYCLE_IDLE,
  CYCLE_VALVE_ON,
  CYCLE_GO_CLICHE,
  CYCLE_UP_CLEAR,
  CYCLE_VALVE_OFF,
  CYCLE_GO_OBJECT,
  CYCLE_UP_DONE
};

enum MenuState {
  MENU_MAIN,
  MENU_MODE,
  MENU_SPEED,
  MENU_ACCEL,
  MENU_DELAY,
  MENU_BUZZER,
  MENU_ZERO_COUNTER,
  MENU_STATE_COUNT
};

// =====================================================================
// PIN DEFINITIONS
// =====================================================================
const uint8_t PIN_STEP          = 11;
const uint8_t PIN_DIR            = 13;
const uint8_t PIN_ENABLE        = 4;
// Pin 5 intentionally unused -- no limit switch in this configuration
const uint8_t PIN_SOLENOID      = 6;
const uint8_t PIN_FOOT_PEDAL    = 7;
const uint8_t PIN_ENCODER_CLK   = 3;   // interrupt-capable on Uno/Nano (D2/D3 only)
const uint8_t PIN_ENCODER_DT    = 9;
const uint8_t PIN_ENCODER_BTN   = 10;
const uint8_t PIN_BUZZER        = 12;

// =====================================================================
// OLED CONFIGURATION
// =====================================================================
// SH1106, 128x64, I2C, PAGE BUFFER mode ("_1_" constructor) -- only one
// 8-pixel-tall page of the display lives in RAM at a time (as little as
// ~128-256 bytes, vs. ~1024 bytes for a full frame buffer). The tradeoff:
// every draw*Screen() function below must redraw its ENTIRE screen once
// per page inside a u8g2.firstPage()/nextPage() loop -- see each function.
// Default I2C address 0x3C, same as before; no change to SDA/SCL wiring.
U8G2_SH1106_128X64_NONAME_1_HW_I2C u8g2(U8G2_R0, /* reset=*/ U8X8_PIN_NONE);

// Two fonts stand in for the old setTextSize(1) / setTextSize(2):
#define FONT_SMALL u8g2_font_6x10_tf   // ~= old size-1 text
#define FONT_LARGE u8g2_font_10x20_tf  // ~= old size-2 text

// =====================================================================
// MOTION CONSTANTS (see header comment for derivation)
// =====================================================================
const float STEPS_PER_MM = 200.0f;   // 200 steps/rev, full-step, 2mm pitch
const long  JOG_STEP_INCREMENT = 50;  // 1 encoder detent = 1 step = 0.01mm

const float DEFAULT_MAX_SPEED = 6000.0f;  // steps/s -> 60 mm/s
const float DEFAULT_ACCEL     = 8000.0f;  // steps/s^2 -> 80 mm/s^2
const float JOG_SPEED         = 800.0f;   // steps/s, slow/controlled for manual jogging
const unsigned long DEFAULT_AUTO_DELAY_MS = 1000;
const bool  DEFAULT_BUZZER_ENABLED = true;

// Valid ranges
const float MIN_SPEED = 100.0f,   MAX_SPEED_LIMIT = 30000.0f;
const float MIN_ACCEL = 50.0f,    MAX_ACCEL_LIMIT  = 30000.0f;
const unsigned long MIN_AUTO_DELAY = 0, MAX_AUTO_DELAY = 10000;

// Cycle dwell times (ms) -- from brief
const unsigned long DWELL_VALVE_SETTLE = 2000; //200
const unsigned long DWELL_INK_PICKUP   = 1500; //150
const unsigned long DWELL_PRINT        = 1500;//150

// UI / timing
const unsigned long DISPLAY_UPDATE_INTERVAL_MS = 200;
const unsigned long PEDAL_DEBOUNCE_MS  = 50;
const unsigned long ENCODER_DEBOUNCE_US = 1200; // min time between valid CLK edges
const unsigned long LONG_PRESS_MS      = 1200;  // hold to cancel edit / exit setup menu
const unsigned long BUTTON_DEBOUNCE_MS = 30;

// Cycle counter bounds
const unsigned long MAX_CYCLE_COUNT = 9999999UL;

// =====================================================================
// EEPROM LAYOUT
// (Positions are NOT stored here anymore -- they are re-established
// every power-on via the mandatory jog sequence. Only tuning settings
// persist.)
// =====================================================================
struct Settings {
  uint16_t magic;              // validity marker
  uint8_t  mode;                // 0 = AUTO, 1 = SEMI
  float    maxSpeed;
  float    acceleration;
  unsigned long autoDelayMs;
  bool     buzzerEnabled;
};

const uint16_t SETTINGS_MAGIC = 0xB7D2; // bumped: EEPROM layout changed (positions removed)
const int EEPROM_ADDR_SETTINGS = 0;
const int EEPROM_ADDR_CYCLE_COUNT = EEPROM_ADDR_SETTINGS + sizeof(Settings);

Settings settings;
unsigned long cycleCount = 0;

// Session-only positions -- set fresh every power-on by the jog
// sequence, never persisted to EEPROM.
long safetyPos = 0;   // always 0 -- this position defines step zero
long objectPos = 0;   // steps from safety, always <= 0
long clichePos = 0;   // steps from safety, always <= 0

// =====================================================================
// STEPPER
// =====================================================================
AccelStepper stepper(AccelStepper::DRIVER, PIN_STEP, PIN_DIR);

// =====================================================================
// BOOT-TIME MANUAL JOG SETUP STATE MACHINE
// (enum SetupState is defined near the top of the file, right after
// the includes -- see the comment there for why)
// =====================================================================
SetupState setupState = SETUP_SAFETY;

const char* setupStateName(SetupState s) {
  switch (s) {
    case SETUP_SAFETY:       return "Set SAFETY hgt";
    case SETUP_OBJECT:       return "Set OBJECT hgt";
    case SETUP_CLICHE:       return "Set CLICHE hgt";
    case SETUP_MODE_SELECT:  return "Select MODE";
    default:                 return "";
  }
}

// =====================================================================
// CYCLE STATE MACHINE
// (enum CycleState is defined near the top of the file, right after
// the includes -- see the comment there for why)
// =====================================================================
CycleState cycleState = CYCLE_IDLE;
unsigned long cycleStateEnteredAt = 0;
unsigned long lastCycleFinishedAt = 0;

const char* cycleStateName(CycleState s) {
  switch (s) {
    case CYCLE_IDLE:        return "IDLE";
    case CYCLE_VALVE_ON:
    case CYCLE_GO_CLICHE:   return "PICKUP";
    case CYCLE_UP_CLEAR:    return "CLEAR";
    case CYCLE_VALVE_OFF:
    case CYCLE_GO_OBJECT:   return "PRINT";
    case CYCLE_UP_DONE:     return "DONE";
    default:                return "?";
  }
}

void enterCycleState(CycleState s) {
  cycleState = s;
  cycleStateEnteredAt = millis();
  Serial.print(F("[CYCLE] -> "));
  Serial.println(cycleStateName(s));
}

void startCycle() {
  if (cycleState != CYCLE_IDLE) return; // must be idle -- required by brief
  digitalWrite(PIN_SOLENOID, HIGH); // energize coil -> cup retracts
  enterCycleState(CYCLE_VALVE_ON);
}

// =====================================================================
// SETUP MENU STATE MACHINE (post-boot tuning, NOT the jog sequence)
// (enum MenuState is defined near the top of the file, right after
// the includes -- see the comment there for why)
// =====================================================================
MenuState menuState = MENU_MAIN;
bool menuEditMode = false;

const char* menuItemName(MenuState s) {
  switch (s) {
    case MENU_MODE:          return "Mode";
    case MENU_SPEED:         return "Max Speed";
    case MENU_ACCEL:         return "Acceleration";
    case MENU_DELAY:         return "Auto Delay";
    case MENU_BUZZER:        return "Buzzer";
    case MENU_ZERO_COUNTER:  return "Zero Counter";
    default:                 return "";
  }
}

// =====================================================================
// ENCODER (interrupt-driven)
// =====================================================================
volatile int encoderDelta = 0;       // accumulated, consumed by main loop
volatile unsigned long lastEncoderEdgeMicros = 0;

void encoderISR() {
  unsigned long now = micros();
  if (now - lastEncoderEdgeMicros < ENCODER_DEBOUNCE_US) return; // debounce
  lastEncoderEdgeMicros = now;

  bool clk = digitalRead(PIN_ENCODER_CLK);
  bool dt  = digitalRead(PIN_ENCODER_DT);
  // Standard quadrature decode on CLK falling edge
  if (clk == LOW) {
    if (dt == HIGH) encoderDelta++;
    else            encoderDelta--;
  }
}

int consumeEncoderDelta() {
  noInterrupts();
  int d = encoderDelta;
  encoderDelta = 0;
  interrupts();
  return d;
}

// Encoder button (polled, not interrupt -- brief only requires the
// encoder rotation itself to be interrupt-driven)
bool btnLastRaw = HIGH;
bool btnStableState = HIGH;
unsigned long btnLastChangeMs = 0;
unsigned long btnPressStartMs = 0;
bool btnLongPressFired = false;

// Returns: 0 = nothing, 1 = short press (release), 2 = long press (fires once while still held)
int pollEncoderButton() {
  bool raw = digitalRead(PIN_ENCODER_BTN);
  unsigned long now = millis();

  if (raw != btnLastRaw) {
    btnLastChangeMs = now;
    btnLastRaw = raw;
  }

  int result = 0;

  if ((now - btnLastChangeMs) > BUTTON_DEBOUNCE_MS) {
    if (btnStableState != raw) {
      btnStableState = raw;
      if (btnStableState == LOW) {
        // just pressed
        btnPressStartMs = now;
        btnLongPressFired = false;
      } else {
        // just released
        if (!btnLongPressFired) {
          result = 1; // short press
        }
      }
    }
  }

  // long press fires once, while still held, without waiting for release
  if (btnStableState == LOW && !btnLongPressFired &&
      (now - btnPressStartMs) > LONG_PRESS_MS) {
    btnLongPressFired = true;
    result = 2;
  }

  return result;
}

// =====================================================================
// FOOT PEDAL (polled with debounce, per brief -- not interrupt-required)
// =====================================================================
bool pedalLastRaw = HIGH;
bool pedalStableState = HIGH;
unsigned long pedalLastChangeMs = 0;

bool pollFootPedalPressed() {
  bool raw = digitalRead(PIN_FOOT_PEDAL);
  unsigned long now = millis();
  if (raw != pedalLastRaw) {
    pedalLastChangeMs = now;
    pedalLastRaw = raw;
  }
  bool edgeToPressed = false;
  if ((now - pedalLastChangeMs) > PEDAL_DEBOUNCE_MS) {
    if (pedalStableState != raw) {
      pedalStableState = raw;
      if (pedalStableState == LOW) edgeToPressed = true; // active low
    }
  }
  return edgeToPressed;
}

// =====================================================================
// BUZZER
// =====================================================================
void buzz(unsigned int freq, unsigned long durMs) {
  if (!settings.buzzerEnabled) return;
  tone(PIN_BUZZER, freq, durMs);
}

void toneRotaryClick()  { buzz(1000, 5); }
void toneMenuSelect()   { buzz(2000, 30); }
void toneSettingConfirm() {
  if (!settings.buzzerEnabled) return;
  tone(PIN_BUZZER, 2500, 50);
  delay(80); // brief, discrete confirm-event sound, not in the hot loop path
  tone(PIN_BUZZER, 2500, 50);
}
void toneCycleComplete() {
  if (!settings.buzzerEnabled) return;
  tone(PIN_BUZZER, 2000, 80);
  delay(90);
  tone(PIN_BUZZER, 2500, 80);
  delay(90);
  tone(PIN_BUZZER, 3000, 100);
}
void toneSetupStepDone() {
  if (!settings.buzzerEnabled) return;
  tone(PIN_BUZZER, 1500, 100);
  delay(150);
  tone(PIN_BUZZER, 1500, 100);
}
void toneStartupReady() {
  if (!settings.buzzerEnabled) return;
  tone(PIN_BUZZER, 600, 80);
  delay(90);
  tone(PIN_BUZZER, 800, 80);
  delay(90);
  tone(PIN_BUZZER, 1000, 100);
}
void toneErrorAlert() {
  if (!settings.buzzerEnabled) return;
  tone(PIN_BUZZER, 500, 200);
  delay(250);
  tone(PIN_BUZZER, 500, 200);
}

// =====================================================================
// EEPROM HANDLING (tuning settings +  counter only)
// =====================================================================
bool settingsInRange(const Settings &s) {
  if (s.magic != SETTINGS_MAGIC) return false;
  if (s.mode > 1) return false;
  if (s.maxSpeed < MIN_SPEED || s.maxSpeed > MAX_SPEED_LIMIT) return false;
  if (s.acceleration < MIN_ACCEL || s.acceleration > MAX_ACCEL_LIMIT) return false;
  if (s.autoDelayMs > MAX_AUTO_DELAY) return false;
  return true;
}

void applyFactoryDefaults() {
  settings.magic = SETTINGS_MAGIC;
  settings.mode = 1; // default to SEMI until operator chooses at boot
  settings.maxSpeed = DEFAULT_MAX_SPEED;
  settings.acceleration = DEFAULT_ACCEL;
  settings.autoDelayMs = DEFAULT_AUTO_DELAY_MS;
  settings.buzzerEnabled = DEFAULT_BUZZER_ENABLED;
}

void loadSettings() {
  EEPROM.get(EEPROM_ADDR_SETTINGS, settings);
  if (!settingsInRange(settings)) {
    Serial.println(F("[EEPROM] Settings invalid or missing, applying factory defaults."));
    applyFactoryDefaults();
    saveSettings();
  } else {
    Serial.println(F("[EEPROM] Settings loaded OK."));
  }
}

void saveSettings() {
  EEPROM.put(EEPROM_ADDR_SETTINGS, settings);
}

void loadCycleCount() {
  EEPROM.get(EEPROM_ADDR_CYCLE_COUNT, cycleCount);
  if (cycleCount > MAX_CYCLE_COUNT) {
    Serial.println(F("[EEPROM] Cycle count invalid, resetting to 0."));
    cycleCount = 0;
    saveCycleCount();
  }
}

void saveCycleCount() {
  EEPROM.put(EEPROM_ADDR_CYCLE_COUNT, cycleCount);
}

// =====================================================================
// DISPLAY
// =====================================================================
unsigned long lastDisplayUpdate = 0;
bool displayDirty = true;

void requestDisplayUpdate() { displayDirty = true; }

void drawSetupJogScreen() {
  // Page-buffer mode: the whole screen must be re-issued once per page,
  // since only one 8px-tall page of the panel is ever in RAM at a time.
  u8g2.firstPage();
  do {
    u8g2.setFont(FONT_SMALL);
    u8g2.setCursor(0, 0);
    u8g2.print(F("MANUAL SETUP"));

    u8g2.setCursor(0, 12);
    u8g2.print(setupStateName(setupState));

    u8g2.setFont(FONT_LARGE);
    u8g2.setCursor(0, 26);
    u8g2.print(stepper.currentPosition());
    u8g2.print(F(" stp"));

    u8g2.setFont(FONT_SMALL);
    u8g2.setCursor(0, 46);
    u8g2.print(stepper.currentPosition() / STEPS_PER_MM, 2);
    u8g2.print(F(" mm"));

    u8g2.setCursor(0, 56);
    u8g2.print(F("Rot:jog Btn:set"));
  } while (u8g2.nextPage());
}

void drawModeSelectScreen() {
  u8g2.firstPage();
  do {
    u8g2.setFont(FONT_SMALL);
    u8g2.setCursor(0, 0);
    u8g2.print(F("Select mode"));

    u8g2.setFont(FONT_LARGE);
    u8g2.setCursor(0, 20);
    u8g2.print(settings.mode == 0 ? F("AUTO") : F("SEMI"));

    u8g2.setFont(FONT_SMALL);
    u8g2.setCursor(0, 46);
    u8g2.print(F("Rot:chg Btn:confirm"));
  } while (u8g2.nextPage());
}

void drawMainScreen() {
  u8g2.firstPage();
  do {
    u8g2.setFont(FONT_SMALL);
    u8g2.setCursor(0, 0);
    u8g2.print(settings.mode == 0 ? F("AUTO") : F("SEMI"));
    u8g2.print(F(" | "));
    u8g2.print(cycleStateName(cycleState));

    u8g2.setFont(FONT_LARGE);
    u8g2.setCursor(0, 12);
    u8g2.print(F("Cyc:"));
    u8g2.print(cycleCount);

    u8g2.setFont(FONT_SMALL);
    u8g2.setCursor(0, 32);
    u8g2.print(F("Pos:"));
    u8g2.print(stepper.currentPosition());

    u8g2.setCursor(0, 42);
    u8g2.print(F("Obj:"));
    u8g2.print(objectPos);
    u8g2.print(F(" Clc:"));
    u8g2.print(clichePos);

    u8g2.setCursor(0, 52);
    u8g2.print(F("Safe:0 Buz:"));
    u8g2.print(settings.buzzerEnabled ? F("ON") : F("OFF"));

    if (cycleState == CYCLE_IDLE) {
      u8g2.setCursor(90, 0);
      u8g2.print(F("[Menu]"));
    }
  } while (u8g2.nextPage());
}

void drawMenuScreen() {
  u8g2.firstPage();
  do {
    u8g2.setFont(FONT_SMALL);
    u8g2.setCursor(0, 0);
    u8g2.print(F("SETUP MENU"));
    if (menuEditMode) u8g2.print(F(" *EDIT*"));

    u8g2.setCursor(0, 16);
    u8g2.print(menuItemName(menuState));

    u8g2.setFont(FONT_LARGE);
    u8g2.setCursor(0, 28);

    switch (menuState) {
      case MENU_MODE:
        u8g2.print(settings.mode == 0 ? F("AUTO") : F("SEMI"));
        break;
      case MENU_SPEED:
        u8g2.print((long)settings.maxSpeed);
        break;
      case MENU_ACCEL:
        u8g2.print((long)settings.acceleration);
        break;
      case MENU_DELAY:
        u8g2.print(settings.autoDelayMs);
        break;
      case MENU_BUZZER:
        u8g2.print(settings.buzzerEnabled ? F("ON") : F("OFF"));
        break;
      case MENU_ZERO_COUNTER:
        u8g2.print(F("Press=Zero"));
        break;
      default:
        break;
    }

    u8g2.setFont(FONT_SMALL);
    u8g2.setCursor(0, 54);
    u8g2.print(F("Rot:chg Btn:next"));
  } while (u8g2.nextPage());
}

void updateDisplay(bool force = false) {
  unsigned long now = millis();
  if (!force && (now - lastDisplayUpdate) < DISPLAY_UPDATE_INTERVAL_MS && !displayDirty) return;
  lastDisplayUpdate = now;
  displayDirty = false;

  if (setupState != SETUP_DONE) {
    if (setupState == SETUP_MODE_SELECT) {
      drawModeSelectScreen();
    } else {
      drawSetupJogScreen();
    }
  } else if (menuState == MENU_MAIN) {
    drawMainScreen();
  } else {
    drawMenuScreen();
  }
}

// =====================================================================
// BOOT-TIME MANUAL JOG SETUP LOGIC
// =====================================================================
// Jogs the stepper by `delta` steps immediately (blocking a few ms at
// most -- this is fine here since it only runs during the deliberately
// operator-paced setup sequence, never during automatic cycling).
void jogStepperBy(long delta) {
  if (delta == 0) return;
  stepper.move(delta);
  while (stepper.distanceToGo() != 0) {
    stepper.run();
  }
}

// Handles one encoder rotation event during the jog-setup sequence.
void handleSetupJogRotation(int delta) {
  if (delta == 0) return;
  long steps = (long)delta * JOG_STEP_INCREMENT;

  if (setupState == SETUP_OBJECT || setupState == SETUP_CLICHE) {
    // Constrain: object/cliche must stay at or below safety (zero) --
    // see design note 6. Predict resulting position before moving.
    long predicted = stepper.currentPosition() + steps;
    if (predicted > 0) {
      steps = -stepper.currentPosition(); // clamp exactly to zero
    }
  }

  if (steps != 0) {
    jogStepperBy(steps);
    toneRotaryClick();
    requestDisplayUpdate();
  }
}

// Handles a short encoder button press during the jog-setup sequence.
void handleSetupJogConfirm() {
  switch (setupState) {
    case SETUP_SAFETY:
      stepper.setCurrentPosition(0); // this point becomes step zero
      safetyPos = 0;
      Serial.println(F("[SETUP] Safety height confirmed -> zero set."));
      toneSetupStepDone();
      setupState = SETUP_OBJECT;
      break;

    case SETUP_OBJECT:
      objectPos = stepper.currentPosition();
      Serial.print(F("[SETUP] Object height confirmed at "));
      Serial.println(objectPos);
      toneSetupStepDone();
      // return pad to zero before jogging to cliche, so the operator
      // always jogs down from a known reference rather than from
      // wherever object height happened to be
      jogStepperBy(-stepper.currentPosition());
      setupState = SETUP_CLICHE;
      break;

    case SETUP_CLICHE:
      clichePos = stepper.currentPosition();
      Serial.print(F("[SETUP] Cliche height confirmed at "));
      Serial.println(clichePos);
      toneSetupStepDone();
      // return pad to zero (safety height) before normal operation begins
      jogStepperBy(-stepper.currentPosition());
      setupState = SETUP_MODE_SELECT;
      break;

    case SETUP_MODE_SELECT:
      saveSettings(); // persist chosen mode
      Serial.print(F("[SETUP] Mode confirmed: "));
      Serial.println(settings.mode == 0 ? F("AUTO") : F("SEMI"));
      toneStartupReady();
      setupState = SETUP_DONE;
      break;

    default:
      break;
  }
  requestDisplayUpdate();
}

// =====================================================================
// MENU EDITING LOGIC (post-boot setup menu)
// =====================================================================
void applyMotionSettingsLive() {
  stepper.setMaxSpeed(settings.maxSpeed);
  stepper.setAcceleration(settings.acceleration);
}

void adjustCurrentMenuValue(int delta) {
  if (delta == 0) return;
  switch (menuState) {
    case MENU_MODE:
      settings.mode = settings.mode == 0 ? 1 : 0;
      break;
    case MENU_SPEED:
      settings.maxSpeed = constrain(settings.maxSpeed + delta * 50.0f, MIN_SPEED, MAX_SPEED_LIMIT);
      break;
    case MENU_ACCEL:
      settings.acceleration = constrain(settings.acceleration + delta * 50.0f, MIN_ACCEL, MAX_ACCEL_LIMIT);
      break;
    case MENU_DELAY:
      settings.autoDelayMs = constrain((long)settings.autoDelayMs + delta * 50L, (long)MIN_AUTO_DELAY, (long)MAX_AUTO_DELAY);
      break;
    case MENU_BUZZER:
      settings.buzzerEnabled = !settings.buzzerEnabled;
      break;
    default:
      break;
  }
  requestDisplayUpdate();
}

void confirmCurrentMenuItem() {
  switch (menuState) {
    case MENU_SPEED:
    case MENU_ACCEL:
      applyMotionSettingsLive();
      break;
    case MENU_ZERO_COUNTER:
      cycleCount = 0;
      saveCycleCount();
      break;
    default:
      break;
  }
  saveSettings();
  toneSettingConfirm();

  menuEditMode = false;
  int next = (int)menuState + 1;
  if (next >= (int)MENU_STATE_COUNT) {
    menuState = MENU_MAIN;
  } else {
    menuState = (MenuState)next;
  }
  requestDisplayUpdate();
}

// handles one encoder button event while in the post-boot setup menu
// pressKind: 1 = short press, 2 = long press
void handleMenuButton(int pressKind) {
  if (pressKind == 2) {
    // long press = cancel edit / exit to main, without saving
    menuEditMode = false;
    menuState = MENU_MAIN;
    requestDisplayUpdate();
    return;
  }
  if (pressKind != 1) return;

  if (menuState == MENU_MAIN) {
    menuState = MENU_MODE; // enter menu at first item
    menuEditMode = false;
    toneMenuSelect();
  } else if (!menuEditMode) {
    if (menuState == MENU_ZERO_COUNTER) {
      cycleCount = 0;
      saveCycleCount();
      toneSettingConfirm();
      menuState = MENU_MAIN;
    } else {
      menuEditMode = true;
      toneMenuSelect();
    }
  } else {
    confirmCurrentMenuItem();
  }
  requestDisplayUpdate();
}

// =====================================================================
// CYCLE STATE MACHINE UPDATE (non-blocking)
// =====================================================================
void updateCycleStateMachine() {
  unsigned long elapsed = millis() - cycleStateEnteredAt;

  switch (cycleState) {
    case CYCLE_IDLE:
      // nothing to do; entry point is startCycle()
      break;

    case CYCLE_VALVE_ON:
      if (elapsed >= DWELL_VALVE_SETTLE) {
        stepper.moveTo(clichePos);
        enterCycleState(CYCLE_GO_CLICHE);
      }
      break;

    case CYCLE_GO_CLICHE:
      stepper.run();
      if (stepper.distanceToGo() == 0) {
        enterCycleState(CYCLE_UP_CLEAR); // dwell for ink pickup happens here
      }
      break;

    case CYCLE_UP_CLEAR:
      if (elapsed < DWELL_INK_PICKUP) {
        break; // dwelling at cliche before rising
      }
      if (elapsed == DWELL_INK_PICKUP) {
        stepper.moveTo(safetyPos);
      }
      stepper.run();
      if (elapsed > DWELL_INK_PICKUP && stepper.distanceToGo() == 0) {
        digitalWrite(PIN_SOLENOID, LOW); // de-energize -> cup extends
        enterCycleState(CYCLE_VALVE_OFF);
      }
      break;

    case CYCLE_VALVE_OFF:
      if (elapsed >= DWELL_VALVE_SETTLE) {
        stepper.moveTo(objectPos);
        enterCycleState(CYCLE_GO_OBJECT);
      }
      break;

    case CYCLE_GO_OBJECT:
      stepper.run();
      if (stepper.distanceToGo() == 0) {
        enterCycleState(CYCLE_UP_DONE); // dwell for print, then rise
      }
      break;

    case CYCLE_UP_DONE:
      if (elapsed < DWELL_PRINT) {
        break;
      }
      if (elapsed == DWELL_PRINT) {
        stepper.moveTo(safetyPos);
      }
      stepper.run();
      if (elapsed > DWELL_PRINT && stepper.distanceToGo() == 0) {
        // cycle complete
        cycleCount++;
        if (cycleCount > MAX_CYCLE_COUNT) cycleCount = 0;
        saveCycleCount();
        Serial.print(F("[CYCLE] Complete. Count = "));
        Serial.println(cycleCount);
        toneCycleComplete();
        lastCycleFinishedAt = millis();
        enterCycleState(CYCLE_IDLE);
      }
      break;
  }
}

// =====================================================================
// SETUP (Arduino setup(), runs once at boot)
// =====================================================================
void setup() {
  Serial.begin(115200);
  Serial.println(F("Pad Printer Controller starting..."));

  pinMode(PIN_STEP, OUTPUT);
  pinMode(PIN_DIR, OUTPUT);
  pinMode(PIN_ENABLE, OUTPUT);
  digitalWrite(PIN_ENABLE, LOW); // enable driver immediately -- no homing gate anymore

  pinMode(PIN_SOLENOID, OUTPUT);
  digitalWrite(PIN_SOLENOID, LOW); // fail-safe default: de-energized (see design note 4)

  pinMode(PIN_FOOT_PEDAL, INPUT_PULLUP);
  pinMode(PIN_ENCODER_CLK, INPUT_PULLUP);
  pinMode(PIN_ENCODER_DT, INPUT_PULLUP);
  pinMode(PIN_ENCODER_BTN, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);

  loadSettings();
  loadCycleCount();

  // Use conservative jog speed until setup completes; normal
  // speed/accel are applied once the mandatory setup sequence finishes.
  stepper.setMaxSpeed(JOG_SPEED);
  stepper.setAcceleration(JOG_SPEED * 4);
  stepper.setMinPulseWidth(2); // conservative default pulse width for DRV8825
  stepper.setCurrentPosition(0); // arbitrary starting reference until operator sets safety height

  u8g2.setBusClock(400000); // 400kHz I2C, same as SSD1306 default
  u8g2.begin();
  // Make setCursor(x, y) treat y as the TOP of the text, matching the
  // Adafruit_GFX convention the draw functions below were written for
  // (u8g2's default reference point is the text baseline, not the top).
  u8g2.setFontPosTop();

  int irq = digitalPinToInterrupt(PIN_ENCODER_CLK);
  if (irq == NOT_AN_INTERRUPT) {
    Serial.println(F("[ENCODER] WARNING: chosen CLK pin is not interrupt-capable on this board."));
    Serial.println(F("[ENCODER] Move ENCODER_CLK_PIN to an interrupt-capable pin (see header notes)."));
  } else {
    attachInterrupt(irq, encoderISR, CHANGE);
    Serial.println(F("[ENCODER] Interrupt attached OK."));
  }

  Serial.println(F("[SETUP] Manual jog setup required before operation."));
  setupState = SETUP_SAFETY;
  requestDisplayUpdate();
}

// =====================================================================
// MAIN LOOP (non-blocking, except during the deliberately operator-
// paced boot jog sequence which uses brief blocking jogs -- see
// jogStepperBy())
// =====================================================================
void loop() {
  // ---- mandatory boot-time jog setup sequence ----
  if (setupState != SETUP_DONE) {
    int delta = consumeEncoderDelta();
    int btnEvent = pollEncoderButton();

    if (setupState == SETUP_MODE_SELECT) {
      if (delta != 0) {
        settings.mode = settings.mode == 0 ? 1 : 0;
        toneRotaryClick();
        requestDisplayUpdate();
      }
    } else {
      if (delta != 0) {
        handleSetupJogRotation(delta);
      }
    }

    if (btnEvent == 1) {
      handleSetupJogConfirm();
    }

    if (setupState == SETUP_DONE) {
      // setup just completed this iteration -- apply real motion settings
      applyMotionSettingsLive();
      Serial.println(F("[SETUP] Complete. Entering normal operation."));
    }

    updateDisplay();
    return; // do not fall through to normal operation until setup finishes
  }

  // ---- encoder rotation (normal operation: menu navigation/editing) ----
  int delta = consumeEncoderDelta();
  if (delta != 0) {
    if (menuState != MENU_MAIN && menuEditMode) {
      adjustCurrentMenuValue(delta);
    } else if (menuState != MENU_MAIN && !menuEditMode) {
      int dir = (delta > 0) ? 1 : -1;
      int next = (int)menuState + dir;
      if (next < (int)MENU_MODE) next = (int)MENU_ZERO_COUNTER;
      if (next > (int)MENU_ZERO_COUNTER) next = (int)MENU_MODE;
      menuState = (MenuState)next;
      requestDisplayUpdate();
    }
    toneRotaryClick();
  }

  // ---- encoder button ----
  int btnEvent = pollEncoderButton();
  if (btnEvent != 0) {
    // Arbitration: block menu entry/navigation while a cycle is active
    // (design note 1). The single exception is MENU_MAIN, which never
    // changes cycle behavior, so it's always safe to "view".
    if (cycleState == CYCLE_IDLE || menuState != MENU_MAIN) {
      handleMenuButton(btnEvent);
    }
  }

  // ---- foot pedal (semi-auto trigger) ----
  if (settings.mode == 1 /* SEMI */ && pollFootPedalPressed()) {
    if (cycleState == CYCLE_IDLE) {
      startCycle();
    }
    // else: ignored, per brief ("ignore additional pedal presses during
    // active cycle")
  }

  // ---- auto mode continuous cycling ----
  if (settings.mode == 0 /* AUTO */) {
    if (cycleState == CYCLE_IDLE) {
      if (lastCycleFinishedAt == 0 ||
          (millis() - lastCycleFinishedAt) >= settings.autoDelayMs) {
        startCycle();
      }
    }
  }

  // ---- run state machines ----
  updateCycleStateMachine();

  // ---- display ----
  updateDisplay();
}
