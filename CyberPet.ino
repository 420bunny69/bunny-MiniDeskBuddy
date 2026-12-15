/*
 * Cyber Pet - eye animations v2 (big expressive eyes)
 * ESP32 + 0.96" 128x64 I2C OLED (SSD1306)
 * Libraries (Library Manager): "Adafruit SSD1306" and "Adafruit GFX Library"
 *
 * Wiring (power everything from 3V3, common GND)
 *   OLED SDA            -> GPIO 21
 *   OLED SCL            -> GPIO 22
 *   TTP223 touch OUT    -> GPIO 27
 *   Sound sensor DO     -> GPIO 26   (KY-037 / KY-038, set threshold with its pot)
 *
 * Test without sensors: Serial Monitor at 115200, send
 *   h = happy, s = surprised, z = sleepy, i = idle
 *   t = single tap, d = double tap, l = long press, w = wake-up animation
 *   m = mic monitor on/off (for setting the sound sensor's potentiometer)
 */

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ---------- Hardware ----------
#define SCREEN_W   128
#define SCREEN_H   64
#define OLED_ADDR  0x3C
#define SDA_PIN    21
#define SCL_PIN    22
#define TOUCH_PIN  27
#define SOUND_PIN  26

Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1);

// ---------- Timing (ms) ----------
const unsigned long DEBOUNCE_MS    = 30;
const unsigned long TAP_MAX_MS     = 400;   // a double tap is made of two touches shorter than this
const unsigned long DOUBLE_GAP_MS  = 350;   // max pause between those two touches
const unsigned long PET_HOLD_MS    = 3000;
const unsigned long TAP_HAPPY_MS   = 1800;
const unsigned long HAPPY_MS       = 3000;  // long-press reaction
const unsigned long SURPRISED_MS   = 2200;
const unsigned long WAKE_MS        = 1400;  // wake-up animation length
const unsigned long SLEEP_AFTER_MS = 5UL * 60UL * 1000UL;  // use 15000 while testing
const unsigned long QUIET_MS       = 400;   // mic must be silent this long before a clap counts
const unsigned long COOLDOWN_MS    = 2000;  // ignore claps for this long after returning to idle

const int LX_EYE = 36, RX_EYE = 92;                 // eye centres (x)

// ---------- State ----------
enum State { ST_IDLE, ST_HAPPY, ST_SURPRISED, ST_SLEEPY, ST_WAKING };
State state = ST_IDLE;

unsigned long stateStart = 0, lastActivity = 0, soundReadyAt = 0;
unsigned long happyLength = HAPPY_MS;
bool bigHappy = false;                       // true = long press: longer, with hearts

enum Gesture { G_NONE, G_TAP, G_DOUBLE, G_LONG };
bool touching = false;                       // debounced touch level

bool micMonitor = false;

volatile bool soundFlag = false;
volatile unsigned long lastEdge = 0, edgeCount = 0;

// A clap is a change that follows silence. Continuous flicker never qualifies.
void IRAM_ATTR onSound() {
  unsigned long n = millis();
  if (n - lastEdge >= QUIET_MS) soundFlag = true;
  lastEdge = n;
  edgeCount++;
}

void setState(State s) {
  state = s;
  stateStart = millis();
  if (s == ST_IDLE) soundReadyAt = stateStart + COOLDOWN_MS;
}

void startHappy(bool big) {
  bigHappy = big;
  happyLength = big ? HAPPY_MS : TAP_HAPPY_MS;
  setState(ST_HAPPY);
}

void wakeUp() { setState(ST_WAKING); }       // sleepy -> wake-up animation -> idle

// ---------- Helpers ----------
float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
float ease(float t)    { t = clamp01(t); return t * t * (3 - 2 * t); }
float mixf(float a, float b, float t) { return a + (b - a) * t; }

void box(float x, float y, float w, float h, uint16_t c = SSD1306_WHITE) {
  display.fillRect(lroundf(x), lroundf(y), lroundf(w), lroundf(h), c);
}

void eye(float cx, float cy, float w, float h) {
  int wi = lroundf(w), hi = lroundf(h);
  int r = min(10, min(wi, hi) / 2);
  display.fillRoundRect(lroundf(cx - w / 2), lroundf(cy - h / 2), wi, hi, r, SSD1306_WHITE);
}

void heart(int x, int y) {
  display.fillCircle(x - 2, y, 2, SSD1306_WHITE);
  display.fillCircle(x + 2, y, 2, SSD1306_WHITE);
  for (int i = 0; i < 5; i++) box(x - 4 + i, y + 1 + i, 9 - 2 * i, 1);
}

void letterZ(int x, int y, int s) {
  box(x, y, s, 1);
  box(x, y + s - 1, s, 1);
  display.drawLine(x + s - 1, y, x, y + s - 1, SSD1306_WHITE);
}

// ---------- Idle: breathe, glance, blink ----------
void drawIdle(unsigned long ms) {
  float t = ms % 7000;

  float lx = 0;                                   // glance offset
  if (t > 1500 && t < 3200) lx = -12 * ease((t - 1500) / 150) * (1 - ease((t - 3050) / 150));
  if (t > 3600 && t < 5200) lx =  12 * ease((t - 3600) / 150) * (1 - ease((t - 5050) / 150));

  float k = 1;                                    // 1 = open, 0 = shut
  const int blinks[3] = { 800, 5800, 6100 };      // last two = double blink
  for (int i = 0; i < 3; i++) {
    float p = (t - blinks[i]) / 220;
    if (p > 0 && p < 1) k = fabsf(p * 2 - 1);
  }

  int breathe = sinf(ms / 500.0f) > 0 ? 0 : 1;
  float growL = max(0.0f, -lx) / 3;               // leading eye grows
  float growR = max(0.0f,  lx) / 3;
  float w = 34 + (1 - k) * 6;                     // squash and stretch

  eye(LX_EYE + lx, 32 + breathe, w, max(4.0f, (36 + growL) * k));
  eye(RX_EYE + lx, 32 + breathe, w, max(4.0f, (36 + growR) * k));
}

// ---------- Happy: smiling arcs, bounce, hearts ----------
void drawHappy(unsigned long ms) {
  float t = ms;
  float p = ease(t / 250) * (1 - ease((t - (happyLength - 250.0f)) / 250));
  float bounce = p > 0.9f ? -fabsf(sinf(t / 170)) * 4 : 0;

  const int xs[2] = { LX_EYE, RX_EYE };
  for (int i = 0; i < 2; i++) {
    eye(xs[i], 32 + bounce, 34, 36);
    if (p > 0)                                    // cheek pushes up from below
      display.fillCircle(xs[i], lroundf(mixf(76, 44, p) + bounce), 24, SSD1306_BLACK);
  }

  if (bigHappy && p > 0.9f) {
    heart(10,  lroundf(56 - ((ms % 1400) / 1400.0f) * 48));
    heart(117, lroundf(56 - (((ms + 700) % 1400) / 1400.0f) * 48));
  }
}

// ---------- Surprised: squint, pop, shake ----------
void drawSurprised(unsigned long ms) {
  float t = ms, w = 34, h = 36;
  int shake = 0;
  bool popped = ms >= 120 && ms < 1900;

  if (ms < 120) { h = 14; w = 40; }
  else if (popped) {
    float q = t - 120;
    float o = expf(-q / 110) * cosf(q / 55);      // springy overshoot
    w = 36 + o * 6;
    h = 50 + o * 10;
    if (q < 400) shake = ((int)(q / 50) % 2) ? 2 : -2;
  } else {
    float q = ease((t - 1900) / 300);
    w = mixf(36, 34, q);
    h = mixf(50, 36, q);
  }

  const int xs[2] = { LX_EYE, RX_EYE };
  for (int i = 0; i < 2; i++) {
    eye(xs[i] + shake, 32, w, h);
    if (popped) display.fillCircle(xs[i] + shake, 32, 6, SSD1306_BLACK);
  }
  if (popped) { box(62, 6, 4, 16); box(62, 26, 4, 4); }
}

// ---------- Sleepy: droop, half wake, doze, Zs ----------
void drawSleepy(unsigned long ms) {
  float t = ms, open;
  if (ms < 1500)      open = mixf(1.0f, 0.4f, ease(t / 1500));
  else if (ms < 1800) open = mixf(0.4f, 0.8f, ease((t - 1500) / 300));
  else                open = mixf(0.8f, 0.0f, ease((t - 1800) / 1600));

  int breathe = lroundf(sinf(t / 600) * 2);
  int drop = lroundf((1 - open) * 10);

  const int xs[2] = { LX_EYE, RX_EYE };
  for (int i = 0; i < 2; i++) {
    if (open > 0.08f) {
      eye(xs[i], 32 + drop / 2.0f, 34, 36);
      box(xs[i] - 22, 0, 44, 14 + drop / 2.0f + 36 * (1 - open), SSD1306_BLACK);  // eyelid
    } else {
      display.fillRoundRect(xs[i] - 17, 43 + breathe, 34, 5, 2, SSD1306_WHITE);
    }
  }

  if (ms > 3400) {
    const int delayMs[3] = { 0, 500, 1000 }, zx[3] = { 100, 109, 118 }, size[3] = { 5, 7, 9 };
    for (int i = 0; i < 3; i++) {
      long since = (long)ms - 3400 - delayMs[i];
      if (since <= 0) continue;
      long q = since % 2400;
      if (q < 1800) letterZ(zx[i], lroundf(30 - q / 80.0f), size[i]);
    }
  }
}

// ---------- Mic monitor ----------
void reportMic(unsigned long now) {
  static unsigned long lastReport = 0, lastCount = 0;
  if (now - lastReport < 1000) return;
  unsigned long count = edgeCount;
  if (micMonitor)
    Serial.printf("mic pin=%d  changes in last second=%lu\n", digitalRead(SOUND_PIN), count - lastCount);
  lastCount = count;
  lastReport = now;
}

// ---------- Wake-up: stir, half open, heavy blink, pop open, settle ----------
void drawWaking(unsigned long ms) {
  float t = ms, open, pop = 0;
  if (ms < 200)       open = 0;
  else if (ms < 600)  open = mixf(0.0f, 0.7f, ease((t - 200) / 400));
  else if (ms < 800)  open = mixf(0.7f, 0.0f, ease((t - 600) / 200));   // one slow blink
  else if (ms < 1000) open = mixf(0.0f, 1.0f, ease((t - 800) / 200));
  else {
    open = 1;
    pop = expf(-(t - 1000) / 90) * cosf((t - 1000) / 45) * 4;           // little spring
  }

  int drop = lroundf((1 - open) * 10);
  const int xs[2] = { LX_EYE, RX_EYE };
  for (int i = 0; i < 2; i++) {
    if (open > 0.08f) {
      eye(xs[i], 32 + drop / 2.0f, 34 + pop, 36 + pop * 1.5f);
      box(xs[i] - 22, 0, 44, 14 + drop / 2.0f + 36 * (1 - open), SSD1306_BLACK);  // eyelid
    } else {
      display.fillRoundRect(xs[i] - 17, 43, 34, 5, 2, SSD1306_WHITE);
    }
  }
}

// ---------- Touch gestures ----------
// Returns each gesture exactly once. A single tap is reported only after the
// double-tap window closes, so a double tap never fires two happy reactions.
Gesture readGesture(unsigned long now) {
  static bool lastRaw = false, longFired = false, tapPending = false;
  static unsigned long rawSince = 0, pressAt = 0, releaseAt = 0;

  bool raw = digitalRead(TOUCH_PIN) == HIGH;
  if (raw != lastRaw) { lastRaw = raw; rawSince = now; }

  if (raw != touching && now - rawSince >= DEBOUNCE_MS) {
    touching = raw;
    if (touching) {
      pressAt = now;
      longFired = false;
    } else if (!longFired) {
      if (now - pressAt >= TAP_MAX_MS) { tapPending = false; return G_TAP; }  // slow pet
      if (tapPending)                  { tapPending = false; return G_DOUBLE; }
      tapPending = true;
      releaseAt = now;
    }
  }

  if (touching && !longFired && now - pressAt >= PET_HOLD_MS) {
    longFired = true;
    tapPending = false;
    return G_LONG;
  }
  if (tapPending && !touching && !raw && now - releaseAt > DOUBLE_GAP_MS) {
    tapPending = false;
    return G_TAP;
  }
  return G_NONE;
}

void onGesture(Gesture g) {
  if (g == G_NONE) return;
  lastActivity = millis();

  if (g == G_LONG) {
    Serial.println("Gesture: long press");
    startHappy(true);
  } else if (g == G_DOUBLE) {
    Serial.println("Gesture: double tap");
    if (state == ST_SLEEPY) wakeUp(); else setState(ST_SLEEPY);
  } else {
    Serial.println("Gesture: single tap");
    if (state == ST_SLEEPY) wakeUp();            // one tap just wakes
    else startHappy(false);
  }
}

// ---------- Inputs and state flow ----------
void handleInputs(unsigned long now) {
  onGesture(readGesture(now));
  now = millis();

  bool sound = soundFlag;
  soundFlag = false;

  if (touching) {
    lastActivity = now;
    if (state == ST_HAPPY && bigHappy) {          // stay happy while petted
      happyLength = max((unsigned long)HAPPY_MS, now - stateStart + 1000);
    }
  } else if (sound) {
    if (state == ST_SLEEPY) {
      if (now - stateStart > 1000) { lastActivity = now; wakeUp(); }
    } else if ((long)(now - soundReadyAt) >= 0) {
      lastActivity = now;
      if (state == ST_IDLE) setState(ST_SURPRISED);
    }
  }

  if (state == ST_HAPPY && now - stateStart >= happyLength)       setState(ST_IDLE);
  if (state == ST_SURPRISED && now - stateStart >= SURPRISED_MS) setState(ST_IDLE);
  if (state == ST_WAKING && now - stateStart >= WAKE_MS)         setState(ST_IDLE);
  if (state == ST_IDLE && now - lastActivity >= SLEEP_AFTER_MS)  setState(ST_SLEEPY);
}

void handleSerial() {
  if (!Serial.available()) return;
  char c = Serial.read();
  if (c == 'm') {
    micMonitor = !micMonitor;
    Serial.println(micMonitor ? "Mic monitor ON" : "Mic monitor OFF");
  }
  if (c == 't') onGesture(G_TAP);
  if (c == 'd') onGesture(G_DOUBLE);
  if (c == 'l') onGesture(G_LONG);
  if (c == 'w') { lastActivity = millis(); wakeUp(); }
  if (c != 'h' && c != 's' && c != 'z' && c != 'i') return;
  lastActivity = millis();
  if (c == 'h') startHappy(true);
  if (c == 's') setState(ST_SURPRISED);
  if (c == 'z') setState(ST_SLEEPY);
  if (c == 'i') setState(ST_IDLE);
}

void setup() {
  Serial.begin(115200);
  pinMode(TOUCH_PIN, INPUT_PULLDOWN);
  pinMode(SOUND_PIN, INPUT_PULLDOWN);

  Wire.begin(SDA_PIN, SCL_PIN);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED not found. Check wiring / try address 0x3D.");
    while (true) delay(100);
  }
  Wire.setClock(400000);

  // CHANGE catches a clap whether the module's DO is active-high or active-low
  lastEdge = millis();
  attachInterrupt(digitalPinToInterrupt(SOUND_PIN), onSound, CHANGE);

  lastActivity = millis();
  setState(ST_WAKING);                    // power-up: wake animation, then idle
}

void loop() {
  handleSerial();
  handleInputs(millis());
  reportMic(millis());

  unsigned long t = millis() - stateStart;

  display.clearDisplay();
  switch (state) {
    case ST_IDLE:      drawIdle(t);      break;
    case ST_HAPPY:     drawHappy(t);     break;
    case ST_SURPRISED: drawSurprised(t); break;
    case ST_SLEEPY:    drawSleepy(t);    break;
    case ST_WAKING:    drawWaking(t);    break;
  }
  display.display();
  delay(15);
}
