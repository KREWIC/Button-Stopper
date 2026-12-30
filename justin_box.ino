// Justin's Christmas Box - 15 second challenge (16x2 I2C LCD version)
//
// How it works:
//   - On power-up the box always LOCKS first. Screen shows 00.00.
//   - Press the button to start the timer. The time counts up live.
//   - Press again to stop. 15.000-15.010 s -> unlocks (always displays 15.00) and stays unlocked.
//   - Miss -> the final time stays on screen until the next press, which restarts from 00.00.
//   - To relock: power cycle (unplug / replug or press reset).
//
// Screen shows ONLY the time, centered on the top line.
//
// Accuracy:
//   - Button presses are captured by a hardware interrupt with a microsecond timestamp,
//     so screen updates can never delay or skew the measured time.
//
// Secret override: HOLD the button while powering on for 5 seconds -> unlocks.
// Failsafe: HOLD the button down continuously for 115 seconds (any time) -> unlocks.
//   Nothing on screen hints at it: the held press just runs and times out like a normal miss.
//
// Library (Library Manager): "LiquidCrystal I2C" by Frank de Brabander
//
// ---------------- Wiring (Arduino Uno) ----------------
//   Button COM -> GND, Button NO -> D2   (D2 is required: it's an interrupt pin)
//   Servo signal -> D4, red -> 5V, brown -> GND
//   LED (optional) -> D6 and GND
//   LCD backpack: GND -> GND, VCC -> 5V, SDA -> A4, SCL -> A5
//   Leave the jumper cap on the backpack's two "LED" pins (it powers the backlight).
// ------------------------------------------------------

#include <Servo.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

LiquidCrystal_I2C lcd(0x27, 16, 2);   // try 0x3F if the screen lights but shows nothing

// ---- Pins ----
const int BUTTON_PIN = 2;   // must stay on 2 (or 3) for the interrupt
const int SERVO_PIN  = 4;
const int LED_PIN    = 6;

// ---- Screen position of the time ("00.00" is 5 chars, centered on 16) ----
const int TIME_COL = 5;
const int TIME_ROW = 0;

// ---- Servo positions (adjust to your latch) ----
const int LOCKED_ANGLE   = 90;
const int UNLOCKED_ANGLE = 0;

// ---- Challenge settings ----
const unsigned long TARGET_MS       = 15000; // 15.00 seconds
// Unlocks only between 15.000 and 15.010 s (15000-15010 ms). Success always displays "15.00".
const unsigned long WINDOW_START_MS = 15000; // earliest winning time (inclusive)
const unsigned long WINDOW_END_MS   = 15011; // first losing time after the window (exclusive)
const unsigned long HIDE_AFTER_MS   = 0;     // 0 = always show time; e.g. 5000 shows ??.?? after 5 s
const unsigned long TIMEOUT_MS      = 30000; // cancel a run after 30 s
const unsigned long OVERRIDE_MS     = 5000;  // hold time at power-up to force open
const unsigned long HOLD_UNLOCK_MS  = 115000; // failsafe: continuous hold this long unlocks (115 s)
const unsigned long DISPLAY_EVERY_MS = 50;   // live timer refresh rate (screen)
const unsigned long SERIAL_EVERY_MS  = 200;  // live timer print rate (Serial Monitor)

// ---- Interrupt-based press capture ----
const unsigned long RELEASE_MS = 50;         // button must be fully released this long before the next press counts
const unsigned long LOCKOUT_US = 300000UL;   // and no second press is accepted within 0.3 s of the last one
volatile unsigned long pressMicros = 0;
volatile unsigned long lastAcceptedMicros = 0;
volatile bool pressFlag = false;
volatile bool armed = false;
unsigned long highSince = 0;

void onButtonFall() {
  if (!armed) return;
  unsigned long now = micros();
  if (now - lastAcceptedMicros < LOCKOUT_US) return;
  armed = false;
  lastAcceptedMicros = now;
  pressMicros = now;
  pressFlag = true;
}

void updateArming() {
  if (digitalRead(BUTTON_PIN) == LOW) {
    highSince = millis();
  } else if (!armed && millis() - highSince >= RELEASE_MS) {
    noInterrupts();
    armed = true;
    interrupts();
  }
}

// ---- Long-hold failsafe ----
// Tracks one continuous hold. A brief contact bounce (under RELEASE_MS) does not reset it;
// a real release does.
bool holding = false;
unsigned long holdStart = 0;
unsigned long lastLowSeen = 0;

bool holdFailsafeReached() {
  unsigned long now = millis();
  if (digitalRead(BUTTON_PIN) == LOW) {
    if (!holding) {
      holding = true;
      holdStart = now;
    }
    lastLowSeen = now;
    return (now - holdStart >= HOLD_UNLOCK_MS);
  }
  if (holding && now - lastLowSeen >= RELEASE_MS) {
    holding = false;
  }
  return false;
}

bool takePress(unsigned long &when) {
  bool got = false;
  noInterrupts();
  if (pressFlag) {
    when = pressMicros;
    pressFlag = false;
    got = true;
  }
  interrupts();
  return got;
}

Servo lockServo;

enum State { READY, TIMING, RESULT, OPEN };
State state = READY;
unsigned long startMicros = 0;
unsigned long resultSince = 0;
unsigned long lastLcdUpdate = 0;
unsigned long lastSerialUpdate = 0;

unsigned long toMs(unsigned long rawMicros) {
  return rawMicros / 1000UL;
}

// Format milliseconds as "14.82"
String formatSeconds(unsigned long ms) {
  unsigned long whole = ms / 1000;
  unsigned long hundredths = (ms % 1000) / 10;
  String out = "";
  if (whole < 10) out += "0";
  out += String(whole) + ".";
  if (hundredths < 10) out += "0";
  out += String(hundredths);
  return out;
}

// ---------- Display ----------
// Overwrites only the 5 time characters (no clear = no flicker)
void drawTime(const String &t) {
  lcd.setCursor(TIME_COL, TIME_ROW);
  lcd.print(t);
}

void showLiveTime(unsigned long ms) {
  bool hidden = (HIDE_AFTER_MS > 0 && ms >= HIDE_AFTER_MS);
  String t = hidden ? "??.??" : formatSeconds(ms);

  unsigned long now = millis();
  if (now - lastLcdUpdate >= DISPLAY_EVERY_MS) {
    lastLcdUpdate = now;
    drawTime(t);
  }
  if (now - lastSerialUpdate >= SERIAL_EVERY_MS) {
    lastSerialUpdate = now;
    Serial.println(t);
  }
}

void openBox(const char *why) {
  lockServo.write(UNLOCKED_ANGLE);
  digitalWrite(LED_PIN, HIGH);
  Serial.print(why);
  Serial.println(" - UNLOCKED");
  drawTime("15.00");               // always shows 15.00 on a win
  state = OPEN;
}

void setup() {
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(LED_PIN, OUTPUT);
  Serial.begin(9600);

  lcd.init();
  lcd.backlight();
  lcd.clear();
  drawTime("00.00");

  // Always make sure the box is locked on power-up
  lockServo.attach(SERVO_PIN);
  lockServo.write(LOCKED_ANGLE);
  delay(500);

  // ---- Secret override: hold button during power-up for 5 s ----
  if (digitalRead(BUTTON_PIN) == LOW) {
    unsigned long heldSince = millis();
    while (digitalRead(BUTTON_PIN) == LOW) {
      if (millis() - heldSince >= OVERRIDE_MS) {
        openBox("Override");
        return;
      }
    }
  }

  highSince = millis();
  attachInterrupt(digitalPinToInterrupt(BUTTON_PIN), onButtonFall, FALLING);
  Serial.println("Ready - press to start");
}

void loop() {
  unsigned long pressAt = 0;
  updateArming();
  bool pressed = takePress(pressAt);

  // Failsafe check runs in every state except OPEN
  if (state != OPEN && holdFailsafeReached()) {
    openBox("Hold failsafe");
    return;
  }

  switch (state) {
    case READY:
    case RESULT:
      if (pressed) {
        startMicros = pressAt;
        digitalWrite(LED_PIN, HIGH);
        drawTime("00.00");
        lastLcdUpdate = lastSerialUpdate = 0;
        state = TIMING;
      }
      // In RESULT the last time just stays on screen until the next press
      break;

    case TIMING: {
      if (pressed) {
        unsigned long elapsedMs = toMs(pressAt - startMicros);
        digitalWrite(LED_PIN, LOW);

        if (elapsedMs >= WINDOW_START_MS && elapsedMs < WINDOW_END_MS) {
          openBox("PERFECT");
        } else {
          drawTime(formatSeconds(elapsedMs));
          Serial.print(elapsedMs / 1000.0, 3);
          Serial.println(elapsedMs < TARGET_MS ? " - too early" : " - too late");
          resultSince = millis();
          state = RESULT;
        }
        break;
      }

      unsigned long liveMs = toMs(micros() - startMicros);
      if (liveMs > TIMEOUT_MS) {
        digitalWrite(LED_PIN, LOW);
        Serial.println("Timed out");
        drawTime(formatSeconds(TIMEOUT_MS));
        resultSince = millis();
        state = RESULT;
      } else {
        showLiveTime(liveMs);
      }
      break;
    }

    case OPEN:
      break;   // stays unlocked, keeps showing 15.00
  }
}