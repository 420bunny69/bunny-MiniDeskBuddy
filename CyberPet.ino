/* BUILD #11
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
 * Serial Monitor: 115200 baud, line ending "Newline" (or "Both NL & CR").
 * Type HELP for the command list.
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
const unsigned long TAP_MAX_MS     = 600;   // a double tap is made of two touches shorter than this
const unsigned long DOUBLE_GAP_MS  = 550;   // max pause between those two touches
const unsigned long PET_HOLD_MS    = 3000;
const unsigned long TAP_HAPPY_MS   = 1800;
const unsigned long HAPPY_MS       = 3000;  // long-press reaction
const unsigned long SURPRISED_MS   = 2200;
const unsigned long WAKE_MS        = 1400;  // wake-up animation length
const unsigned long SLEEP_AFTER_MS = 5UL * 60UL * 1000UL;  // use 15000 while testing
const unsigned long QUIET_MS       = 400;   // mic must be silent this long before a clap counts
const unsigned long CLAP_MAX_MS    = 300;   // a clap's burst is shorter than this; speech and music run longer
const unsigned long CLAP_SETTLE_MS = 200;   // burst is over when the pin is quiet this long
const int           CLAP_MAX_EDGES = 8;     // more pin changes than this = not a clap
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
volatile unsigned long lastEdge = 0, edgeCount = 0, burstStart = 0;
volatile int burstEdges = 0;

// Records bursts of pin changes. A burst only starts after QUIET_MS of silence,
// so continuous noise never begins one. analyzeSound() decides if it was a clap.
void IRAM_ATTR onSound() {
  unsigned long n = millis();
  if (burstEdges == 0) {
    if (n - lastEdge < QUIET_MS) { lastEdge = n; edgeCount++; return; }
    burstStart = n;
  }
  burstEdges++;
  lastEdge = n;
  edgeCount++;
}

void analyzeSound(unsigned long now) {
  noInterrupts();
  int edges = burstEdges;
  unsigned long start = burstStart, last = lastEdge;
  interrupts();
  static int quietLevel = 0;                     // pin level when the room is silent
  if (edges == 0) {
    if (now - last >= QUIET_MS) quietLevel = digitalRead(SOUND_PIN);
    return;
  }
  if (now - last < CLAP_SETTLE_MS) return;

  // Pin still away from its quiet level = a sustained sound, wait for it to end
  bool sustained = digitalRead(SOUND_PIN) != quietLevel;
  if (sustained && now - start < 1500) return;

  unsigned long dur = last - start;
  bool clap = !sustained && dur <= CLAP_MAX_MS && edges <= CLAP_MAX_EDGES;
  if (micMonitor) Serial.printf("sound burst: %d changes, %lu ms -> %s\n", edges, dur, clap ? "CLAP" : "ignored");
  if (clap) soundFlag = true;

  noInterrupts();
  burstEdges = 0;
  interrupts();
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

// ---------- Pomodoro timer ----------
// Runs beside the eyes: the pet keeps its normal expressions while a bar along the
// bottom edge shows progress. Focus fills left to right; breaks drain (dashed).
enum PomoPhase { PM_IDLE, PM_FOCUS, PM_SHORT, PM_LONG };   // PM_IDLE = no session running

unsigned long pomoFocusMin = 25, pomoShortMin = 5, pomoLongMin = 15;
int           pomoCycles   = 4;                    // focus sessions before a long break
unsigned long pomoUnitMs   = 60000UL;              // 1 "minute"; POMODORO FAST makes it 1 s for testing

PomoPhase     pomoPhase = PM_IDLE;
bool          pomoPaused = false;
unsigned long pomoStart = 0, pomoLen = 0, pomoPausedAt = 0;
int           pomoDone = 0;                        // focus sessions finished in this cycle

// Audio hook: replaced by real speaker output in the audio phase.
void playSound(const char* name) { Serial.printf("[sound] %s\n", name); }

bool pomoActive() { return pomoPhase != PM_IDLE && !pomoPaused; }
unsigned long pomoElapsed(unsigned long now) { return pomoPaused ? pomoPausedAt : now - pomoStart; }

const char* pomoName() {
  switch (pomoPhase) {
    case PM_FOCUS: return "FOCUS";
    case PM_SHORT: return "SHORT BREAK";
    case PM_LONG:  return "LONG BREAK";
    default:       return "OFF";
  }
}

void pomoBegin(PomoPhase p, unsigned long now) {
  pomoPhase = p;
  pomoLen = (p == PM_FOCUS ? pomoFocusMin : p == PM_SHORT ? pomoShortMin : pomoLongMin) * pomoUnitMs;
  pomoStart = now;
  pomoPaused = false;
}

void pomoUpdate(unsigned long now) {
  if (!pomoActive() || now - pomoStart < pomoLen) return;
  lastActivity = now;
  if (pomoPhase == PM_FOCUS) {
    pomoDone++;
    bool longBreak = (pomoDone % pomoCycles) == 0;
    Serial.printf("Focus session %d done. %s break starts.\n", pomoDone, longBreak ? "Long" : "Short");
    playSound("pomodoro done");
    startHappy(true);                              // celebrate
    pomoBegin(longBreak ? PM_LONG : PM_SHORT, now);
  } else {
    if (pomoPhase == PM_LONG) pomoDone = 0;
    pomoPhase = PM_IDLE;
    Serial.println(F("Break over. POMODORO START for the next focus session."));
    playSound("break over");
    wakeUp();                                      // perky 'back to work' cue
  }
}

void drawPomodoroBar(unsigned long now) {
  if (pomoPhase == PM_IDLE || state == ST_SLEEPY || state == ST_IDLE) return;  // IDLE shows the full timer screen
  if (pomoPaused && (now / 500) % 2) return;       // blink while paused
  float frac = clamp01((float)pomoElapsed(now) / (float)pomoLen);
  int w = lroundf((pomoPhase == PM_FOCUS ? frac : 1 - frac) * 128);
  for (int x = 0; x < 128; x += 4) display.drawPixel(x, 63, SSD1306_WHITE);   // track
  if (pomoPhase == PM_FOCUS) box(0, 62, w, 2);
  else for (int x = 0; x < w; x++) if (x % 6 < 4) box(x, 62, 1, 2);            // dashed
}

// Full-screen timer shown instead of the eyes while a session is running.
// Touch and clap reactions still show the eyes briefly, then the timer returns.
void drawTextCentered(const char* txt, int y, int size) {
  int w = (int)strlen(txt) * 6 * size - size;      // 5x7 font: 6 px per char, minus trailing gap
  display.setTextSize(size);
  display.setCursor((128 - w) / 2, y);
  display.print(txt);
}

void drawPomodoroScreen(unsigned long now) {
  unsigned long el  = min(pomoElapsed(now), pomoLen);
  unsigned long sec = (pomoLen - el + 999) / 1000;           // round up so it never shows 0:00 early
  unsigned long mm = sec / 60, ss = sec % 60;
  int cycles = max(1, pomoCycles);
  int doneInCycle = min(pomoDone, cycles);

  display.setTextColor(SSD1306_WHITE);

  // header: phase on the left, PAUSED or session number on the right
  char hdr[12];
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(pomoName());
  if (pomoPaused) snprintf(hdr, sizeof hdr, "PAUSED");
  else            snprintf(hdr, sizeof hdr, "%d/%d", min(pomoPhase == PM_FOCUS ? doneInCycle + 1 : doneInCycle, cycles), cycles);
  display.setCursor(128 - (int)strlen(hdr) * 6 + 1, 0);
  display.print(hdr);

  // time, blinking while paused; drops to size 3 for 100+ minute sessions
  char tm[16];
  snprintf(tm, sizeof tm, "%lu:%02lu", mm, ss);
  if (!pomoPaused || (now / 500) % 2 == 0) drawTextCentered(tm, mm >= 100 ? 16 : 14, mm >= 100 ? 3 : 4);

  // progress bar: fills during focus, drains during breaks
  float frac = clamp01((float)el / (float)pomoLen);
  int w = lroundf((pomoPhase == PM_FOCUS ? frac : 1 - frac) * 124);
  display.drawRect(0, 47, 128, 8, SSD1306_WHITE);
  box(2, 49, w, 4);

  // session dots: filled = finished, ring = still to do
  if (cycles <= 10) {
    int x0 = 64 - (cycles * 10 - 4) / 2 + 3;
    for (int i = 0; i < cycles; i++) {
      if (i < doneInCycle) display.fillCircle(x0 + i * 10, 60, 2, SSD1306_WHITE);
      else                 display.drawCircle(x0 + i * 10, 60, 2, SSD1306_WHITE);
    }
  }
}

void pomodoroCommand(String arg) {
  unsigned long now = millis();
  if (arg == "START") {
    if (pomoPhase == PM_IDLE) {
      pomoBegin(PM_FOCUS, now);
      Serial.printf("Focus started: %lu min.\n", pomoFocusMin);
    } else if (pomoPaused) {
      pomoStart = now - pomoPausedAt;
      pomoPaused = false;
      Serial.printf("Resumed %s.\n", pomoName());
    } else {
      Serial.println(F("Already running."));
      return;
    }
    lastActivity = now;
    playSound("pomodoro start");
  } else if (arg == "STOP") {
    if (pomoPhase == PM_IDLE) { Serial.println(F("Nothing running.")); return; }
    if (!pomoPaused) { pomoPausedAt = now - pomoStart; pomoPaused = true; }
    Serial.println(F("Paused. POMODORO START resumes, POMODORO RESET cancels."));
  } else if (arg == "RESET") {
    pomoPhase = PM_IDLE;
    pomoPaused = false;
    pomoDone = 0;
    Serial.println(F("Pomodoro reset."));
  } else if (arg == "FAST") {
    pomoUnitMs = (pomoUnitMs == 60000UL) ? 1000UL : 60000UL;
    Serial.println(pomoUnitMs == 1000UL ? F("Test speed: 1 minute = 1 second. Applies to the next phase.")
                                        : F("Normal speed."));
  } else if (arg.startsWith("SET ")) {
    String rest = arg.substring(4);
    int sp = rest.indexOf(' ');
    String key = sp < 0 ? rest : rest.substring(0, sp);
    long v = sp < 0 ? 0 : rest.substring(sp + 1).toInt();
    if (v < 1 || v > 180) { Serial.println(F("Use: POMODORO SET FOCUS|SHORT|LONG|CYCLES <1-180>")); return; }
    if      (key == "FOCUS")  pomoFocusMin = v;
    else if (key == "SHORT")  pomoShortMin = v;
    else if (key == "LONG")   pomoLongMin = v;
    else if (key == "CYCLES") pomoCycles = v;
    else { Serial.println(F("Use: POMODORO SET FOCUS|SHORT|LONG|CYCLES <1-180>")); return; }
    Serial.printf("Set %s = %ld (applies to the next phase).\n", key.c_str(), v);
  } else {
    Serial.println(F("POMODORO START | STOP | RESET | FAST | SET FOCUS|SHORT|LONG|CYCLES <n>"));
  }
}

// ---------- Touch gestures ----------
// Returns each gesture exactly once. A single tap is reported only after the
// double-tap window closes, so a double tap never fires two happy reactions.
bool gestureDebug = true;                    // prints touch timings; set false when happy

Gesture readGesture(unsigned long now) {
  static bool lastRaw = false, longFired = false, tapPending = false;
  static unsigned long rawSince = 0, pressAt = 0, releaseAt = 0;

  bool raw = digitalRead(TOUCH_PIN) == HIGH;
  if (raw != lastRaw) { lastRaw = raw; rawSince = now; }

  if (raw != touching && now - rawSince >= DEBOUNCE_MS) {
    touching = raw;
    if (touching) {
      if (gestureDebug) Serial.printf("touch: gap since last release %lu ms\n", now - releaseAt);
      pressAt = now;
      longFired = false;
    } else if (!longFired) {
      releaseAt = now;
      if (gestureDebug) Serial.printf("touch: held %lu ms\n", now - pressAt);
      if (now - pressAt >= TAP_MAX_MS) { tapPending = false; return G_TAP; }  // slow pet
      if (tapPending)                  { tapPending = false; return G_DOUBLE; }
      tapPending = true;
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
  analyzeSound(now);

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
  if (state == ST_IDLE && !pomoActive() && now - lastActivity >= SLEEP_AFTER_MS) setState(ST_SLEEPY);
}

// ---------- Serial commands ----------
const char* stateName() {
  switch (state) {
    case ST_IDLE:      return "IDLE";
    case ST_HAPPY:     return "HAPPY";
    case ST_SURPRISED: return "SURPRISED";
    case ST_SLEEPY:    return "SLEEPY";
    default:           return "WAKING";
  }
}

void printHelp() {
  Serial.println(F("Commands (type, then press Enter):"));
  Serial.println(F("  HELP              this list"));
  Serial.println(F("  STATUS            current state, timers and sensor levels"));
  Serial.println(F("  MOOD HAPPY|SURPRISED|IDLE|SLEEPY"));
  Serial.println(F("  SLEEP / WAKE      go to sleep / wake up (with animation)"));
  Serial.println(F("  PET               same as a long press (excited happy)"));
  Serial.println(F("  TAP / DOUBLE / LONG   fake a touch gesture"));
  Serial.println(F("  SOUND TEST        fake a clap"));
  Serial.println(F("  MIC               mic monitor on/off (sound sensor tuning)"));
  Serial.println(F("  TOUCH DEBUG       touch timing output on/off"));
  Serial.println(F("  POMODORO START|STOP|RESET   start/resume, pause, cancel"));
  Serial.println(F("  POMODORO SET FOCUS|SHORT|LONG|CYCLES <n>   change lengths (minutes)"));
  Serial.println(F("  POMODORO FAST     test speed: 1 minute = 1 second"));
}

void printStatus() {
  unsigned long now = millis();
  unsigned long idleFor = now - lastActivity;
  Serial.printf("State: %s (for %lu s)\n", stateName(), (now - stateStart) / 1000);
  Serial.printf("No activity for: %lu s", idleFor / 1000);
  if (state != ST_SLEEPY)
    Serial.printf("  (sleeps in %lu s)\n", idleFor >= SLEEP_AFTER_MS ? 0UL : (SLEEP_AFTER_MS - idleFor) / 1000);
  else
    Serial.println();
  if (pomoPhase == PM_IDLE) Serial.printf("Pomodoro: off (%d/%d focus sessions done)\n", pomoDone, pomoCycles);
  else {
    unsigned long el = pomoElapsed(now), left = pomoLen > el ? (pomoLen - el) / 1000 : 0;
    Serial.printf("Pomodoro: %s%s, %lu:%02lu left (%d/%d focus sessions done)\n", pomoName(),
                  pomoPaused ? " (paused)" : "", left / 60, left % 60, pomoDone, pomoCycles);
  }
  Serial.printf("Touch pin: %d   Mic pin: %d   Mic changes so far: %lu\n",
                digitalRead(TOUCH_PIN), digitalRead(SOUND_PIN), edgeCount);
  Serial.printf("Mic monitor: %s   Touch debug: %s   Uptime: %lu s\n",
                micMonitor ? "ON" : "OFF", gestureDebug ? "ON" : "OFF", now / 1000);
}

void runCommand(String line) {
  line.trim();
  line.toUpperCase();
  if (line.length() == 0) return;

  // old single-letter shortcuts still work
  if (line == "H") line = "MOOD HAPPY";
  else if (line == "S") line = "MOOD SURPRISED";
  else if (line == "Z") line = "SLEEP";
  else if (line == "I") line = "MOOD IDLE";
  else if (line == "T") line = "TAP";
  else if (line == "D") line = "DOUBLE";
  else if (line == "L") line = "LONG";
  else if (line == "W") line = "WAKE";
  else if (line == "M") line = "MIC";

  unsigned long now = millis();
  if (line == "HELP" || line == "?") { printHelp(); return; }
  if (line == "STATUS")              { printStatus(); return; }

  if (line.startsWith("MOOD ")) {
    String m = line.substring(5);
    m.trim();
    lastActivity = now;
    if      (m == "HAPPY")     startHappy(true);
    else if (m == "SURPRISED") setState(ST_SURPRISED);
    else if (m == "IDLE")      setState(ST_IDLE);
    else if (m == "SLEEPY")    setState(ST_SLEEPY);
    else { Serial.println(F("Unknown mood. Try HAPPY, SURPRISED, IDLE or SLEEPY.")); return; }
    Serial.printf("Mood: %s\n", m.c_str());
    return;
  }

  if (line == "SLEEP") {
    if (state == ST_SLEEPY) Serial.println(F("Already asleep."));
    else { setState(ST_SLEEPY); Serial.println(F("Going to sleep.")); }
  } else if (line == "WAKE") {
    if (state == ST_SLEEPY) { lastActivity = now; wakeUp(); Serial.println(F("Waking up.")); }
    else Serial.println(F("Already awake."));
  } else if (line == "PET" || line == "LONG") {
    onGesture(G_LONG);
  } else if (line == "TAP") {
    onGesture(G_TAP);
  } else if (line == "DOUBLE") {
    onGesture(G_DOUBLE);
  } else if (line == "SOUND TEST") {
    soundReadyAt = 0;
    soundFlag = true;
    Serial.println(F("Fake clap sent."));
  } else if (line == "MIC") {
    micMonitor = !micMonitor;
    Serial.println(micMonitor ? F("Mic monitor ON") : F("Mic monitor OFF"));
  } else if (line == "TOUCH DEBUG") {
    gestureDebug = !gestureDebug;
    Serial.println(gestureDebug ? F("Touch debug ON") : F("Touch debug OFF"));
  } else if (line.startsWith("POMODORO")) {
    String arg = line.substring(8);
    arg.trim();
    pomodoroCommand(arg);
  } else {
    Serial.println(F("Unknown command. Type HELP."));
  }
}

void handleSerial() {
  static String buf;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      runCommand(buf);
      buf = "";
    } else if (buf.length() < 40) {
      buf += c;
    }
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println(F("Cyber Pet online. Type HELP for commands."));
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
  pomoUpdate(millis());
  reportMic(millis());

  unsigned long t = millis() - stateStart;

  display.clearDisplay();
  switch (state) {
    case ST_IDLE:      if (pomoPhase != PM_IDLE) drawPomodoroScreen(millis()); else drawIdle(t); break;
    case ST_HAPPY:     drawHappy(t);     break;
    case ST_SURPRISED: drawSurprised(t); break;
    case ST_SLEEPY:    drawSleepy(t);    break;
    case ST_WAKING:    drawWaking(t);    break;
  }
  drawPomodoroBar(millis());
  display.display();
  delay(15);
}
