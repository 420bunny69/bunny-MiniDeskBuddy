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
 * Phone: open the CyberPet web page in Chrome on Android (Web Bluetooth) and tap Connect.
 *   It sends the same commands as the Serial Monitor. The pet works fine with no phone.
 * Serial Monitor: 115200 baud, line ending "Newline" (or "Both NL & CR").
 * Type HELP for the command list.
 */

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#if __has_include(<BLE2902.h>)
#include <BLE2902.h>
#endif

struct BuzzerNote;

// ---------- Hardware ----------
#define SCREEN_W   128
#define SCREEN_H   64
#define OLED_ADDR  0x3C
#define SDA_PIN    21
#define SCL_PIN    22
#define TOUCH_PIN  27
#define SOUND_PIN  26
#define BUZZER_PIN 25


Adafruit_SSD1306 display(SCREEN_W, SCREEN_H, &Wire, -1);

// All text output goes to USB Serial. While a command from the phone runs
// (toBle = true) the reply is also queued for the phone.
class Tee : public Print {
 public:
  using Print::write;
  bool toBle = false;
  String bleOut;                                   // waiting to be sent to the phone
  size_t write(uint8_t c) override {
    Serial.write(c);
    if (toBle && bleOut.length() < 1500) bleOut += (char)c;
    return 1;
  }
  size_t write(const uint8_t* b, size_t n) override {
    Serial.write(b, n);
    if (toBle) for (size_t i = 0; i < n && bleOut.length() < 1500; i++) bleOut += (char)b[i];
    return n;
  }
};
Tee Out;

// ---------- Timing (ms) ----------
const unsigned long DEBOUNCE_MS    = 30;
const unsigned long TAP_MAX_MS     = 600;   // a double tap is made of two touches shorter than this
const unsigned long DOUBLE_GAP_MS  = 550;   // max pause between those two touches
const unsigned long PET_HOLD_MS    = 3000;
const unsigned long TAP_HAPPY_MS   = 1800;
const unsigned long HAPPY_MS       = 3000;  // long-press reaction
const unsigned long SURPRISED_MS   = 2200;
const unsigned long WAKE_EYES_MS   = 1550;  // eyes stir, blink, pop open, then shut for the greeting
const unsigned long GREET_MS       = 2800;  // greeting text on screen
const unsigned long WAKE_MS        = WAKE_EYES_MS + GREET_MS;   // whole wake-up
const unsigned long SLEEP_AFTER_MS      = 5UL * 60UL * 1000UL;        // use 15000 while testing
const unsigned long LOOK_SLEEP_AFTER_MS = 1UL * 60UL * 60UL * 1000UL; // 1 hour in look mode
const unsigned long STUDY_MSG_EVERY_MS  = 30UL * 60UL * 1000UL;       // 30 min gap in study mode
const unsigned long STUDY_MSG_SHOW_MS   = 15UL * 1000UL;              // 15 s display
const unsigned long SAD_SHOW_MS    = 10UL * 60UL * 1000UL; // sad eyes stay this long, then it dozes off sad
unsigned long sadAfterMs           = 30UL * 60UL * 1000UL; // not petted this long -> sad (SAD AFTER <min> changes it)
const unsigned long CLAP_SETTLE_MS = 200;   // burst is over when the pin is quiet this long
// Clap shape limits. These are the defaults; MIC LEARN and MIC SET change them while running.
const unsigned long DEF_QUIET_MS = 400;     // mic must be silent this long before a clap counts
const unsigned long DEF_CLAP_MAX_MS = 300;  // a clap's burst is shorter than this; speech runs longer
const int           DEF_CLAP_MAX_EDGES = 8; // more pin changes than this = not a clap
volatile unsigned long micQuietMs = DEF_QUIET_MS;
unsigned long clapMaxMs = DEF_CLAP_MAX_MS;
int           clapMaxEdges = DEF_CLAP_MAX_EDGES;
const unsigned long COOLDOWN_MS    = 600;   // ignore claps this long after returning to idle (echo guard)

const int LX_EYE = 36, RX_EYE = 92;                 // eye centres (x)

// ---------- State ----------
enum State { ST_IDLE, ST_HAPPY, ST_SURPRISED, ST_SLEEPY, ST_WAKING, ST_SAD, ST_MESSAGE };
enum Mode { MD_NORMAL, MD_STUDY, MD_LOOK };
enum PomoPhase { PM_IDLE, PM_FOCUS, PM_SHORT, PM_LONG };   // PM_IDLE = no session running
enum IdleAct { IA_NONE, IA_CONFUSED };    // random extras played while idle
struct Msg { char t[24]; char m[122]; uint8_t kind; };   // kind 0 = normal message, 1 water, 2 food, 3 miss you, 4 study                    // one message for the screen
State state = ST_IDLE;
Mode mode = MD_NORMAL;
unsigned long nextStudyMsgAt = 0;

unsigned long stateStart = 0, lastActivity = 0, soundReadyAt = 0;
unsigned long happyLength = HAPPY_MS;
bool bigHappy = false;                       // true = long press: longer, with hearts
unsigned long lastPetAt = 0;                 // last touch of any kind
bool lonely = false;                         // true from the moment it turns sad until it is petted
IdleAct idleAct = IA_NONE;
unsigned long idleActStart = 0, confusedFor = 0;
Msg msgQ[4];                                 // waiting messages, filled by the reminders and MSG command
volatile int msgN = 0;
Msg msgNow;                                  // the one on screen
unsigned long msgShowMs = 8000, msgDismissAt = 0;
portMUX_TYPE netMux = portMUX_INITIALIZER_UNLOCKED;

enum Gesture { G_NONE, G_TAP, G_DOUBLE, G_LONG };
bool touching = false;                       // debounced touch level

bool micMonitor = false;
bool micOn = true;                           // MIC OFF = sound is ignored, so claps never wake or startle the pet
volatile bool bleConnected = false;          // phone linked over BLE

volatile bool soundFlag = false;
volatile unsigned long lastEdge = 0, edgeCount = 0, burstStart = 0;
volatile int burstEdges = 0;

// MIC LEARN: for 15 s every burst is measured, then the limits are set from your real claps.
unsigned long learnUntil = 0, learnMaxMs = 0;
int learnCount = 0, learnMaxEdges = 0;
unsigned long micNoise10s = 0;                   // pin changes in the last 10 s (0 = quiet room)

void say(bool toPhone) { Out.toBle = toPhone && bleConnected; }   // route the next prints

void finishLearn() {
  learnUntil = 0;
  say(true);
  if (learnCount == 0) {
    Out.println(F("Learn: no claps heard. Turn the sensor's pot clockwise (more sensitive) and try again."));
  } else {
    clapMaxEdges = constrain(learnMaxEdges * 3 / 2 + 2, 4, 30);
    clapMaxMs    = constrain(learnMaxMs * 3 / 2 + 60, 150, 800);
    Out.printf("Learn: heard %d claps (most %d changes, longest %lu ms).\n", learnCount, learnMaxEdges, learnMaxMs);
    Out.printf("Now accepting up to %d changes and %lu ms.\n", clapMaxEdges, clapMaxMs);
  }
  say(false);
}

// Records bursts of pin changes. A burst only starts after micQuietMs of silence,
// so continuous noise never begins one. analyzeSound() decides if it was a clap.
void IRAM_ATTR onSound() {
  unsigned long n = millis();
  if (burstEdges == 0) {
    if (n - lastEdge < micQuietMs) { lastEdge = n; edgeCount++; return; }
    burstStart = n;
  }
  burstEdges++;
  lastEdge = n;
  edgeCount++;
}

void analyzeSound(unsigned long now) {
  if (learnUntil && (long)(now - learnUntil) >= 0) finishLearn();
  noInterrupts();
  int edges = burstEdges;
  unsigned long start = burstStart, last = lastEdge;
  interrupts();
  static int quietLevel = 0;                     // pin level when the room is silent
  if (edges == 0) {
    if (now - last >= micQuietMs) quietLevel = digitalRead(SOUND_PIN);
    return;
  }
  if (now - last < CLAP_SETTLE_MS) return;

  // Pin still away from its quiet level = a sustained sound, wait for it to end
  bool sustained = digitalRead(SOUND_PIN) != quietLevel;
  if (sustained && now - start < 1500) return;

  unsigned long dur = last - start;
  if (learnUntil) {                              // learning: measure, don't react
    if (!sustained) {
      learnCount++;
      learnMaxEdges = max(learnMaxEdges, edges);
      learnMaxMs = max(learnMaxMs, dur);
    }
    say(true);
    Out.printf("learn: %d changes, %lu ms%s\n", edges, dur, sustained ? " (long sound, skipped)" : "");
    say(false);
    noInterrupts(); burstEdges = 0; interrupts();
    return;
  }
  bool clap = !sustained && dur <= clapMaxMs && edges <= clapMaxEdges;
  if (micMonitor) Out.printf("sound burst: %d changes, %lu ms -> %s\n", edges, dur, clap ? "CLAP" : "ignored");
  if (clap) soundFlag = true;

  noInterrupts();
  burstEdges = 0;
  interrupts();
}

void playSound(const char* name);

void setState(State s) {
  state = s;
  stateStart = millis();
  if (s == ST_IDLE) soundReadyAt = stateStart + COOLDOWN_MS;
  if (s == ST_SAD)  playSound("sad");
}

// Any touch counts as petting: it cheers the pet up straight away.
void petted() {
  lastPetAt = millis();
  if (lonely) {
    lonely = false;
    if (state == ST_SAD) setState(ST_IDLE);
  }
}

void startHappy(bool big) {
  bigHappy = big;
  happyLength = big ? HAPPY_MS : TAP_HAPPY_MS;
  setState(ST_HAPPY);
  if (!big) playSound("happy");
}

// ---------- Buzzer (non-blocking melodies on GPIO 25) ----------
struct BuzzerNote { uint16_t freq; uint16_t ms; };
const BuzzerNote* bzSeq = nullptr;
int bzLen = 0, bzIdx = 0;
unsigned long bzNextAt = 0;

void buzzerPlay(const BuzzerNote* seq, int len) {
  bzSeq = seq;
  bzLen = len;
  bzIdx = 0;
  bzNextAt = millis();
}

void buzzerUpdate(unsigned long now) {
  if (!bzSeq || (long)(now - bzNextAt) < 0) return;
  if (bzIdx >= bzLen) {
    noTone(BUZZER_PIN);
    bzSeq = nullptr;
    return;
  }
  uint16_t f = bzSeq[bzIdx].freq;
  uint16_t d = bzSeq[bzIdx].ms;
  if (f > 0) tone(BUZZER_PIN, f);
  else       noTone(BUZZER_PIN);
  bzNextAt = now + d;
  bzIdx++;
}

static const BuzzerNote MEL_WAKE[]      = { {523, 110}, {0, 30}, {659, 110}, {0, 30}, {784, 170} };
static const BuzzerNote MEL_POMO_START[]= { {659, 90},  {0, 25}, {880, 120} };
static const BuzzerNote MEL_POMO_DONE[] = { {523, 100}, {0, 25}, {659, 100}, {0, 25}, {784, 100}, {0, 25}, {1047, 200} };
static const BuzzerNote MEL_BREAK_OVER[]= { {784, 110}, {0, 25}, {988, 110}, {0, 25}, {1047, 200} };
static const BuzzerNote MEL_MIC_ON[]    = { {880, 70},  {0, 20}, {1175, 100} };
static const BuzzerNote MEL_MIC_OFF[]   = { {880, 70},  {0, 20}, {587, 100} };
static const BuzzerNote MEL_HAPPY[]     = { {988, 65},  {0, 35}, {1319, 85} };
static const BuzzerNote MEL_SAD[]       = { {294, 220}, {0, 40}, {220, 350} };
static const BuzzerNote MEL_WATER[]     = { {659, 60},  {0, 25}, {880, 60},  {0, 25}, {1175, 110} };

void playSound(const char* name);

void wakeUp() { setState(ST_WAKING); playSound("wake"); }   // sleepy -> wake-up animation -> idle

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

// Heart of any size: r = 2 matches heart() above.
void heartSized(int x, int y, int r) {
  display.fillCircle(x - r, y, r, SSD1306_WHITE);
  display.fillCircle(x + r, y, r, SSD1306_WHITE);
  for (int i = 0; i <= 2 * r; i++) box(x - 2 * r + i, y + 1 + i, 4 * r + 1 - 2 * i, 1);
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

// ---------- Idle extra: confused look ----------
const unsigned long CONFUSED_MS = 3200;
const unsigned long CONFUSED_AFTER_MS = 3UL * 60UL * 1000UL;   // quiet this long -> confused look (it sleeps at 5 min)

// Returns false once the extra has finished, so drawIdle carries on as normal.
bool drawIdleAct(unsigned long ms) {
  float t = ms;
  if (ms >= CONFUSED_MS) { idleAct = IA_NONE; return false; }

  {                                                // looks left, then right, one eyebrow up, with a "?"
    float look = t < 900 ? -6 * ease(t / 900) : t < 1200 ? -6 : t < 1800 ? mixf(-6, 6, ease((t - 1200) / 600))
               : t < 2500 ? 6 : mixf(6, 0, ease((t - 2500) / 500));
    float up = (t > 200 && t < 2900) ? 1 : 0;
    eye(LX_EYE + look, 32, 34, 36 + 4 * up);
    eye(RX_EYE + look, 32, 34, 36 - 6 * up);
    if (t > 300 && t < 2900) {
      display.setTextColor(SSD1306_WHITE);
      display.setTextSize(2);
      display.setCursor(114, 1 + lroundf(sinf(t / 150) * 1.5f));
      display.print("?");
    }
  }
  return true;
}

// ---------- Glasses overlay (study mode) ----------
void drawGlasses(float cx1, float cx2, float cy) {
  const int gw = 44, gh = 42, r = 6;
  int y0 = lroundf(cy) - gh / 2;
  int x1 = lroundf(cx1) - gw / 2;
  int x2 = lroundf(cx2) - gw / 2;
  display.drawRoundRect(x1, y0, gw, gh, r, SSD1306_WHITE);
  display.drawRoundRect(x1 + 1, y0 + 1, gw - 2, gh - 2, max(1, r - 1), SSD1306_WHITE);
  display.drawRoundRect(x2, y0, gw, gh, r, SSD1306_WHITE);
  display.drawRoundRect(x2 + 1, y0 + 1, gw - 2, gh - 2, max(1, r - 1), SSD1306_WHITE);
  int by = lroundf(cy) - 2;
  display.fillRect(x1 + gw, by, x2 - (x1 + gw), 3, SSD1306_WHITE);
  display.fillRect(0, by, x1, 3, SSD1306_WHITE);
  display.fillRect(x2 + gw, by, SCREEN_W - (x2 + gw), 3, SSD1306_WHITE);
}

// ---------- Idle: breathe, glance, blink ----------
void drawIdle(unsigned long ms) {
  if (mode == MD_NORMAL && idleAct != IA_NONE && drawIdleAct(millis() - idleActStart)) return;
  float t = ms % 7000;

  float lx = 0, ly = 0;                           // glance / wobble offset
  if (mode == MD_LOOK) {
    lx = sinf(ms / 1300.0f) * 1.5f + sinf(ms / 530.0f) * 0.6f;
    ly = cosf(ms / 1700.0f) * 1.0f;
  } else {
    if (t > 1500 && t < 3200) lx = -12 * ease((t - 1500) / 150) * (1 - ease((t - 3050) / 150));
    if (t > 3600 && t < 5200) lx =  12 * ease((t - 3600) / 150) * (1 - ease((t - 5050) / 150));
  }

  float k = 1;                                    // 1 = open, 0 = shut
  const int blinks[3] = { 800, 5800, 6100 };      // last two = double blink
  for (int i = 0; i < 3; i++) {
    float p = (t - blinks[i]) / 220;
    if (p > 0 && p < 1) k = fabsf(p * 2 - 1);
  }

  int breathe = sinf(ms / 500.0f) > 0 ? 0 : 1;
  float growL = (mode == MD_LOOK) ? 0 : max(0.0f, -lx) / 3;  // leading eye grows
  float growR = (mode == MD_LOOK) ? 0 : max(0.0f,  lx) / 3;
  float w = 34 + (1 - k) * 6;                     // squash and stretch

  eye(LX_EYE + lx, 32 + breathe + ly, w, max(4.0f, (36 + growL) * k));
  eye(RX_EYE + lx, 32 + breathe + ly, w, max(4.0f, (36 + growR) * k));
  if (mode == MD_STUDY) drawGlasses(LX_EYE + lx, RX_EYE + lx, 32 + breathe + ly);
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
  static unsigned long lastReport = 0, lastCount = 0, lastWarn = 0;
  static unsigned long ring[10] = {0};
  static int slot = 0;
  if (now - lastReport < 1000) return;
  unsigned long count = edgeCount;
  if (micMonitor)
    Out.printf("mic pin=%d  changes in last second=%lu\n", digitalRead(SOUND_PIN), count - lastCount);
  ring[slot] = count - lastCount;
  slot = (slot + 1) % 10;
  micNoise10s = 0;
  for (int i = 0; i < 10; i++) micNoise10s += ring[i];
  lastCount = count;
  lastReport = now;

  // Too many pin changes with nobody clapping = the sensor is set too sensitive
  if (micNoise10s >= 25 && now - lastWarn > 60000UL && !learnUntil) {
    lastWarn = now;
    say(true);
    Out.printf("Mic too sensitive: %lu pin changes in 10 s. Turn the sensor's pot counter-clockwise until STATUS shows 0 in a quiet room.\n", micNoise10s);
    say(false);
  }
}

void micCommand(String arg) {
  if (arg == "OFF") {
    micOn = false;
    playSound("mic off");
    Out.println(F("Mic OFF: claps are ignored."));
  } else if (arg == "ON") {
    micOn = true;
    playSound("mic on");
    Out.println(F("Mic ON: it listens for claps again."));
  } else if (arg == "LEARN") {
    learnUntil = millis() + 15000UL;
    learnCount = 0; learnMaxEdges = 0; learnMaxMs = 0;
    Out.println(F("Learning for 15 s: clap normally about 5 times, a second or two apart."));
  } else if (arg == "RESET") {
    micQuietMs = DEF_QUIET_MS; clapMaxMs = DEF_CLAP_MAX_MS; clapMaxEdges = DEF_CLAP_MAX_EDGES;
    Out.println(F("Clap limits back to defaults."));
  } else if (arg.startsWith("SET ")) {
    String rest = arg.substring(4);
    int sp = rest.indexOf(' ');
    String key = sp < 0 ? rest : rest.substring(0, sp);
    long v = sp < 0 ? 0 : rest.substring(sp + 1).toInt();
    if      (key == "MAXMS" && v >= 100 && v <= 1000) clapMaxMs = v;
    else if (key == "EDGES" && v >= 2 && v <= 40)     clapMaxEdges = v;
    else if (key == "QUIET" && v >= 100 && v <= 1500) micQuietMs = v;
    else { Out.println(F("Use: MIC SET MAXMS 100-1000 | EDGES 2-40 | QUIET 100-1500")); return; }
    Out.printf("Set %s = %ld\n", key.c_str(), v);
  } else {
    Out.println(F("MIC ON | MIC OFF | MIC | MIC LEARN | MIC RESET | MIC SET MAXMS|EDGES|QUIET <n>"));
  }
}

// ---------- Sad: drooping lids, small eyes, slow blink, tears ----------
void sadEye(float cx, float cy, float w, float h, bool outerLeft, float drop) {
  eye(cx, cy, w, h);
  int x0 = lroundf(cx - w / 2), top = lroundf(cy - h / 2), wi = lroundf(w);
  for (int i = 0; i < wi; i++) {                  // lid slopes down toward the outer corner
    float u = outerLeft ? (float)i / (wi - 1) : 1.0f - (float)i / (wi - 1);
    int d = lroundf(drop * (1 - u));
    display.drawFastVLine(x0 + i, top - 1, d + 1, SSD1306_BLACK);
  }
}

void tearDrop(int x, int y, int r) {
  display.fillCircle(x, y, r, SSD1306_WHITE);
  box(x, y - r - 2, 1, 1);
  box(x - 1, y - r - 1, 3, 1);
}

void drawSad(unsigned long ms) {
  float t = ms;
  float in = ease(t / 500);                        // droop in
  float k = 1;                                     // slow blink every 6 s
  float p = ((long)(ms % 6000) - 4800) / 380.0f;
  if (p > 0 && p < 1) k = fabsf(p * 2 - 1);

  float cy = 33 + 3 * in, h = max(4.0f, (36 - 5 * in) * k), w = 34 - 2 * in;
  float drop = 16 * in * k;
  sadEye(LX_EYE, cy, w, h, true,  drop);
  sadEye(RX_EYE, cy, w, h, false, drop);

  if (ms > 1200 && k == 1) {                       // tears roll down, one eye then the other
    for (int e = 0; e < 2; e++) {
      unsigned long q = (ms + e * 2600UL) % 5200;
      if (q >= 1500) continue;
      float f = q / 1500.0f;
      const int startY = 49;                      // just under the eye
      int ty = startY + lroundf(f * f * (61 - startY));
      tearDrop(e == 0 ? LX_EYE - 12 : RX_EYE + 12, ty, f < 0.15f ? 1 : 2);
    }
  }
}

// ---------- Wake-up greeting: types "hello!" ----------
const char* GREET_1 = "hello!";

void drawGreeting(unsigned long ms) {
  const int n1 = strlen(GREET_1);
  int typed = ms / 90;                                // one character every 90 ms
  char line[12];

  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);                             // 12 px per character

  int a = min(typed, n1);
  memcpy(line, GREET_1, a); line[a] = 0;
  display.setCursor((128 - (n1 * 12 - 2)) / 2, 24);
  display.print(line);
}

// ---------- Wake-up: stir, half open, heavy blink, pop open, settle, greet ----------
void drawWaking(unsigned long ms) {
  if (ms >= WAKE_EYES_MS) { drawGreeting(ms - WAKE_EYES_MS); return; }
  float t = ms, open, pop = 0;
  if (ms < 200)       open = 0;
  else if (ms < 600)  open = mixf(0.0f, 0.7f, ease((t - 200) / 400));
  else if (ms < 800)  open = mixf(0.7f, 0.0f, ease((t - 600) / 200));   // one slow blink
  else if (ms < 1000) open = mixf(0.0f, 1.0f, ease((t - 800) / 200));
  else {
    open = 1;
    pop = expf(-(t - 1000) / 90) * cosf((t - 1000) / 45) * 4;           // little spring
  }
  float shut = (ms >= 1400) ? ease((t - 1400) / 150) : 0;                // eyes close, then the text types in

  int drop = lroundf((1 - open) * 10);
  const int xs[2] = { LX_EYE, RX_EYE };
  for (int i = 0; i < 2; i++) {
    if (open > 0.08f) {
      eye(xs[i], 32 + drop / 2.0f, 34 + pop, max(4.0f, (36 + pop * 1.5f) * (1 - shut)));
      box(xs[i] - 22, 0, 44, 14 + drop / 2.0f + 36 * (1 - open), SSD1306_BLACK);  // eyelid
    } else {
      display.fillRoundRect(xs[i] - 17, 43, 34, 5, 2, SSD1306_WHITE);
    }
  }
}

// ---------- Pomodoro timer ----------
// Runs beside the eyes: the pet keeps its normal expressions while a bar along the
// bottom edge shows progress. Focus fills left to right; breaks drain (dashed).

unsigned long pomoFocusMin = 25, pomoShortMin = 5, pomoLongMin = 15;
int           pomoCycles   = 4;                    // focus sessions before a long break
unsigned long pomoUnitMs   = 60000UL;              // 1 "minute"; POMODORO FAST makes it 1 s for testing

PomoPhase     pomoPhase = PM_IDLE;
bool          pomoPaused = false;
unsigned long pomoStart = 0, pomoLen = 0, pomoPausedAt = 0;
int           pomoDone = 0;                        // focus sessions finished in this cycle

void playSound(const char* name) {
  Out.printf("[sound] %s\n", name);
  if      (strcmp(name, "wake") == 0)           buzzerPlay(MEL_WAKE,       sizeof(MEL_WAKE) / sizeof(BuzzerNote));
  else if (strcmp(name, "pomodoro start") == 0) buzzerPlay(MEL_POMO_START, sizeof(MEL_POMO_START) / sizeof(BuzzerNote));
  else if (strcmp(name, "pomodoro done") == 0)  buzzerPlay(MEL_POMO_DONE,  sizeof(MEL_POMO_DONE) / sizeof(BuzzerNote));
  else if (strcmp(name, "break over") == 0)     buzzerPlay(MEL_BREAK_OVER, sizeof(MEL_BREAK_OVER) / sizeof(BuzzerNote));
  else if (strcmp(name, "mic on") == 0)         buzzerPlay(MEL_MIC_ON,     sizeof(MEL_MIC_ON) / sizeof(BuzzerNote));
  else if (strcmp(name, "mic off") == 0)        buzzerPlay(MEL_MIC_OFF,    sizeof(MEL_MIC_OFF) / sizeof(BuzzerNote));
  else if (strcmp(name, "happy") == 0)          buzzerPlay(MEL_HAPPY,      sizeof(MEL_HAPPY) / sizeof(BuzzerNote));
  else if (strcmp(name, "sad") == 0)            buzzerPlay(MEL_SAD,        sizeof(MEL_SAD) / sizeof(BuzzerNote));
  else if (strcmp(name, "water") == 0)          buzzerPlay(MEL_WATER,      sizeof(MEL_WATER) / sizeof(BuzzerNote));
}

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
    Out.printf("Focus session %d done. %s break starts.\n", pomoDone, longBreak ? "Long" : "Short");
    playSound("pomodoro done");
    startHappy(true);                              // celebrate
    pomoBegin(longBreak ? PM_LONG : PM_SHORT, now);
  } else {
    if (pomoPhase == PM_LONG) pomoDone = 0;
    pomoPhase = PM_IDLE;
    Out.println(F("Break over. POMODORO START for the next focus session."));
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
      Out.printf("Focus started: %lu min.\n", pomoFocusMin);
    } else if (pomoPaused) {
      pomoStart = now - pomoPausedAt;
      pomoPaused = false;
      Out.printf("Resumed %s.\n", pomoName());
    } else {
      Out.println(F("Already running."));
      return;
    }
    lastActivity = now;
    petted();                                      // starting a session counts as company
    playSound("pomodoro start");
  } else if (arg == "STOP") {
    if (pomoPhase == PM_IDLE) { Out.println(F("Nothing running.")); return; }
    if (!pomoPaused) { pomoPausedAt = now - pomoStart; pomoPaused = true; }
    Out.println(F("Paused. POMODORO START resumes, POMODORO RESET cancels."));
  } else if (arg == "RESET") {
    pomoPhase = PM_IDLE;
    pomoPaused = false;
    pomoDone = 0;
    Out.println(F("Pomodoro reset."));
  } else if (arg == "FAST") {
    pomoUnitMs = (pomoUnitMs == 60000UL) ? 1000UL : 60000UL;
    Out.println(pomoUnitMs == 1000UL ? F("Test speed: 1 minute = 1 second. Applies to the next phase.")
                                        : F("Normal speed."));
  } else if (arg.startsWith("SET ")) {
    String rest = arg.substring(4);
    int sp = rest.indexOf(' ');
    String key = sp < 0 ? rest : rest.substring(0, sp);
    long v = sp < 0 ? 0 : rest.substring(sp + 1).toInt();
    if (v < 1 || v > 180) { Out.println(F("Use: POMODORO SET FOCUS|SHORT|LONG|CYCLES <1-180>")); return; }
    if      (key == "FOCUS")  pomoFocusMin = v;
    else if (key == "SHORT")  pomoShortMin = v;
    else if (key == "LONG")   pomoLongMin = v;
    else if (key == "CYCLES") pomoCycles = v;
    else { Out.println(F("Use: POMODORO SET FOCUS|SHORT|LONG|CYCLES <1-180>")); return; }
    Out.printf("Set %s = %ld (applies to the next phase).\n", key.c_str(), v);
  } else {
    Out.println(F("POMODORO START | STOP | RESET | FAST | SET FOCUS|SHORT|LONG|CYCLES <n>"));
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
      if (gestureDebug) Out.printf("touch: gap since last release %lu ms\n", now - releaseAt);
      pressAt = now;
      longFired = false;
    } else if (!longFired) {
      releaseAt = now;
      if (gestureDebug) Out.printf("touch: held %lu ms\n", now - pressAt);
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
  if (mode == MD_STUDY) {
    if (g == G_TAP && state == ST_MESSAGE) { setState(ST_IDLE); msgDismissAt = millis(); }
    return;
  }
  lastActivity = millis();
  petted();
  if (g == G_TAP && millis() - msgDismissAt < 1500) return;                              // that tap already dismissed a message
  if (g == G_TAP && state == ST_MESSAGE) { setState(ST_IDLE); return; }                 // a tap only dismisses the message

  if (g == G_LONG) {
    Out.println("Gesture: long press");
    startHappy(true);
  } else if (g == G_DOUBLE) {
    Out.println("Gesture: double tap");
    if (state == ST_SLEEPY) wakeUp(); else setState(ST_SLEEPY);
  } else {
    Out.println("Gesture: single tap");
    if (state == ST_SLEEPY) wakeUp();            // one tap just wakes
    else startHappy(false);
  }
}

// ---------- Inputs and state flow ----------
void handleInputs(unsigned long now) {
  onGesture(readGesture(now));
  now = millis();
  analyzeSound(now);

  bool sound = soundFlag && micOn && mode != MD_STUDY;
  soundFlag = false;

  if (touching) {
    if (mode == MD_STUDY) {
      if (state == ST_MESSAGE && now - stateStart > 800) { setState(ST_IDLE); msgDismissAt = now; }
    } else {
      lastActivity = now;
      petted();
      if (state == ST_MESSAGE && now - stateStart > 800) { setState(ST_IDLE); msgDismissAt = now; }   // a touch dismisses the message
      if (state == ST_HAPPY && bigHappy) {          // stay happy while petted
        happyLength = max((unsigned long)HAPPY_MS, now - stateStart + 1000);
      }
    }
  } else if (sound) {
    if (state == ST_SLEEPY) {
      if (mode != MD_LOOK && now - stateStart > 1000) { lastActivity = now; wakeUp(); }
    } else if ((long)(now - soundReadyAt) >= 0) {
      lastActivity = now;
      if (state == ST_IDLE || state == ST_SAD || state == ST_SURPRISED) setState(ST_SURPRISED);   // a new clap restarts the startle
    }
  }

  if (state == ST_HAPPY && now - stateStart >= happyLength)       setState(ST_IDLE);
  if (state == ST_SURPRISED && now - stateStart >= SURPRISED_MS) setState(ST_IDLE);
  if (state == ST_WAKING && now - stateStart >= WAKE_MS)         setState(ST_IDLE);
  if (state == ST_MESSAGE && (msgNow.kind == 0 || msgNow.kind == 4) && now - stateStart >= msgShowMs) setState(ST_IDLE);   // reminders wait for a tap
  unsigned long sleepTimeout = (mode == MD_LOOK) ? LOOK_SLEEP_AFTER_MS : SLEEP_AFTER_MS;
  if (state == ST_IDLE && !pomoActive() && mode != MD_STUDY && now - lastActivity >= sleepTimeout) setState(ST_SLEEPY);

  // Loneliness: no petting for sadAfterMs -> sad eyes until it is petted.
  if (pomoActive() || mode == MD_STUDY) lastPetAt = now;    // a running Pomodoro or Study mode counts as company
  if (!lonely && (state == ST_IDLE || state == ST_SLEEPY) && now - lastPetAt >= sadAfterMs) {
    lonely = true;
    Out.println(F("Nobody has petted me for a while..."));
    setState(ST_SAD);
  }
  if (lonely && state == ST_IDLE) setState(ST_SAD);        // after a clap or wake-up it goes back to sad
  if (state == ST_SAD && now - stateStart >= SAD_SHOW_MS) setState(ST_SLEEPY);   // dozes off, still lonely
}

// ---------- Messages: shown on screen ----------
void msgPush(const char* title, const char* text, uint8_t kind = 0) {
  portENTER_CRITICAL(&netMux);
  if (msgN < 4) {
    strlcpy(msgQ[msgN].t, title, sizeof msgQ[msgN].t);
    strlcpy(msgQ[msgN].m, text, sizeof msgQ[msgN].m);
    msgQ[msgN].kind = kind;
    msgN++;
  }
  portEXIT_CRITICAL(&netMux);
}

// ---------- Reminders: water, food, miss you. They stay until the pet is touched. ----------
unsigned long waterEveryMs = 45UL * 60000UL, foodEveryMs = 60UL * 60000UL;
unsigned long nextWaterAt = 0, nextFoodAt = 0, nextMissAt = 0, remindQuietUntil = 0;

void remindNow(uint8_t kind, unsigned long now) {
  if (kind == 1) msgPush("Water", "Drink/water", 1);
  remindQuietUntil = now + 180000UL;                       // at least 3 min between reminders
}

void reminderUpdate(unsigned long now) {
  static bool onScreen = false;
  if (state == ST_MESSAGE) { onScreen = true; return; }
  if (onScreen) { onScreen = false; remindQuietUntil = now + 180000UL; }   // 3 quiet minutes after each dismissal
  if (mode == MD_LOOK && state == ST_SLEEPY) return;                        // sleep until next touch in look mode
  if (msgN > 0 || (long)(now - remindQuietUntil) < 0) return;               // one at a time
  if ((long)(now - nextWaterAt) >= 0) { nextWaterAt = now + waterEveryMs; remindNow(1, now); }
}

// Study mode: every 30 min show "good work jaan, keep going" for 15 s.
void studyUpdate(unsigned long now) {
  if (mode != MD_STUDY) return;
  if (msgN == 0 && (long)(now - nextStudyMsgAt) >= 0) {
    msgPush("Study", "good work jaan, keep going", 4);
    nextStudyMsgAt = now + STUDY_MSG_EVERY_MS;
  }
}

// Called every loop: when the pet is free, show the next waiting message.
void messageUpdate(unsigned long now) {
  if (msgN == 0 || !(state == ST_IDLE || state == ST_SLEEPY || state == ST_SAD)) return;
  portENTER_CRITICAL(&netMux);
  msgNow = msgQ[0];
  for (int i = 1; i < msgN; i++) msgQ[i - 1] = msgQ[i];
  msgN--;
  portEXIT_CRITICAL(&netMux);
  msgShowMs = (msgNow.kind == 4) ? STUDY_MSG_SHOW_MS
                                 : constrain(5000UL + strlen(msgNow.m) * 70UL, 6000UL, 16000UL);   // longer text stays longer
  lastActivity = now;
  setState(ST_MESSAGE);
  if (msgNow.kind == 1) playSound("water");
  Out.printf("Message: %s - %s\n", msgNow.t, msgNow.m);
}

// Big centred lines ("/" splits them) for the three reminders, with a small icon.
void drawReminder(unsigned long ms) {
  char buf[40];
  strlcpy(buf, msgNow.m, sizeof buf);
  char* ln[3]; int n = 0;
  for (char* p = strtok(buf, "/"); p && n < 3; p = strtok(NULL, "/")) ln[n++] = p;

  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);
  const int area = msgNow.kind == 1 ? 104 : 128;           // water leaves room for the drop
  int y0 = (64 - (16 * n - 2)) / 2;
  for (int i = 0; i < n; i++) {
    int w = strlen(ln[i]) * 12 - 2;
    int extra = (msgNow.kind == 3 && i == n - 1) ? 15 : 0; // room for the heart after the last word
    int x = (area - w - extra) / 2;
    int sh = msgNow.kind == 2 ? (((ms / 120) % 2) ? 1 : -1) : 0;   // hungry tummy rumble
    display.setCursor(x + sh, y0 + i * 16);
    display.print(ln[i]);
    if (extra) heartSized(x + w + 6 + 4, y0 + i * 16 + 7, ((ms % 700) < 160) ? 3 : 2);
  }
  if (msgNow.kind == 1) {                                  // water drop, bobbing
    int by = lroundf(sinf(ms / 250.0f) * 2);
    for (int y = 14; y < 28; y++) { int h = (y - 14) / 2; box(108 - h, y + by, 2 * h + 1, 1); }
    display.fillCircle(108, 35 + by, 8, SSD1306_WHITE);
    box(104, 32 + by, 2, 2, SSD1306_BLACK);
  }
  if ((ms / 500) % 2) box(123, 60, 3, 3);                  // blinking dot: tap to dismiss
}

// Perk-up with the surprised eyes, then the text. A touch dismisses it.
void drawMessage(unsigned long ms) {
  if (msgNow.kind != 4 && ms < 700) { drawSurprised(ms); return; }
  if (msgNow.kind && msgNow.kind != 4) { drawReminder(ms - 700); return; }
  display.fillRect(0, 0, 128, 10, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_BLACK);
  display.setCursor(2, 1);
  display.print(msgNow.t);
  display.setTextColor(SSD1306_WHITE);
  const char* p = msgNow.m;
  char line[22];
  for (int y = 14; *p && y <= 56; y += 9) {      // simple word wrap, 21 characters a line
    int len = 0, brk = -1;
    while (p[len] && len < 21) { if (p[len] == ' ') brk = len; len++; }
    if (p[len] && p[len] != ' ' && brk > 0) len = brk;
    memcpy(line, p, len);
    line[len] = 0;
    display.setCursor(0, y);
    display.print(line);
    p += len;
    while (*p == ' ') p++;
  }
}

// ---------- Serial commands ----------
const char* stateName() {
  switch (state) {
    case ST_IDLE:      return "IDLE";
    case ST_HAPPY:     return "HAPPY";
    case ST_SURPRISED: return "SURPRISED";
    case ST_SLEEPY:    return "SLEEPY";
    case ST_SAD:       return "SAD";
    case ST_MESSAGE:   return "MESSAGE";
    default:           return "WAKING";
  }
}

const char* modeName() {
  switch (mode) {
    case MD_STUDY: return "STUDY";
    case MD_LOOK:  return "LOOK";
    default:       return "NORMAL";
  }
}

void setMode(Mode m, unsigned long now) {
  mode = m;
  lastActivity = now;
  lastPetAt = now;
  idleAct = IA_NONE;
  if (m == MD_STUDY) {
    nextStudyMsgAt = now + STUDY_MSG_EVERY_MS;
    lonely = false;
    if (state == ST_SLEEPY || state == ST_SAD || state == ST_HAPPY || state == ST_SURPRISED) setState(ST_IDLE);
  }
  Out.printf("Mode: %s\n", modeName());
}

void printHelp() {
  Out.println(F("Commands (type, then press Enter):"));
  Out.println(F("  HELP              this list"));
  Out.println(F("  STATUS            current state, timers and sensor levels"));
  Out.println(F("  MODE NORMAL|STUDY|LOOK   switch pet mode (shortcuts: STUDY, LOOK)"));
  Out.println(F("  MOOD HAPPY|SURPRISED|IDLE|SLEEPY|SAD"));
  Out.println(F("  REMIND WATER|FOOD|MISS   show a reminder now (taps dismiss it)"));
  Out.println(F("  WATER <min> / FOOD <min>   how often those reminders come (default 45 / 60)"));
  Out.println(F("  MSG title|text    show a test message"));
  Out.println(F("  CONFUSED          play the confused look now (it also happens on its own)"));
  Out.println(F("  SAD AFTER <min>   minutes without petting before it turns sad (default 30)"));
  Out.println(F("  SLEEP / WAKE      go to sleep / wake up (with animation)"));
  Out.println(F("  PET               same as a long press (excited happy)"));
  Out.println(F("  TAP / DOUBLE / LONG   fake a touch gesture"));
  Out.println(F("  SOUND TEST        fake a clap"));
  Out.println(F("  MIC ON / MIC OFF  listen for claps / ignore them (shortcuts: MUTE, UNMUTE)"));
  Out.println(F("  MIC               mic monitor on/off (sound sensor tuning)"));
  Out.println(F("  MIC LEARN         clap ~5 times for 15 s and it sets its own clap limits"));
  Out.println(F("  MIC SET MAXMS|EDGES|QUIET <n>   set limits by hand; MIC RESET = defaults"));
  Out.println(F("  TOUCH DEBUG       touch timing output on/off"));
  Out.println(F("  POMODORO START|STOP|RESET   start/resume, pause, cancel"));
  Out.println(F("  POMODORO SET FOCUS|SHORT|LONG|CYCLES <n>   change lengths (minutes)"));
  Out.println(F("  POMODORO FAST     test speed: 1 minute = 1 second"));
}

void printStatus() {
  unsigned long now = millis();
  unsigned long idleFor = now - lastActivity;
  Out.printf("State: %s (for %lu s)   Mode: %s\n", stateName(), (now - stateStart) / 1000, modeName());
  {
    unsigned long since = (now - lastPetAt) / 1000UL;
    if (lonely) Out.printf("Last petted: %lu min ago (feeling lonely)\n", since / 60);
    else        Out.printf("Last petted: %lu min ago (turns sad at %lu min)\n", since / 60, sadAfterMs / 60000UL);
  }
  Out.printf("No activity for: %lu s", idleFor / 1000);
  if (state == ST_SLEEPY)
    Out.println();
  else if (pomoActive())
    Out.println(F("  (stays awake while the Pomodoro runs)"));
  else
    Out.printf("  (sleeps in %lu s)\n", idleFor >= SLEEP_AFTER_MS ? 0UL : (SLEEP_AFTER_MS - idleFor) / 1000);
  if (pomoPhase == PM_IDLE) Out.printf("Pomodoro: off (%d/%d focus sessions done)\n", pomoDone, pomoCycles);
  else {
    unsigned long el = pomoElapsed(now), left = pomoLen > el ? (pomoLen - el) / 1000 : 0;
    Out.printf("Pomodoro: %s%s, %lu:%02lu left (%d/%d focus sessions done)\n", pomoName(),
                  pomoPaused ? " (paused)" : "", left / 60, left % 60, pomoDone, pomoCycles);
  }
  Out.printf("Touch pin: %d   Mic pin: %d   Mic changes so far: %lu\n",
                digitalRead(TOUCH_PIN), digitalRead(SOUND_PIN), edgeCount);
  Out.printf("Mic noise: %lu changes in last 10 s (0 is ideal). Clap limits: %d changes, %lu ms\n",
             micNoise10s, clapMaxEdges, clapMaxMs);
  Out.printf("Phone link: %s\n", bleConnected ? "connected" : "advertising as CyberPet");
  Out.printf("Mic listening: %s\n", micOn ? "ON" : "OFF (muted)");
  Out.printf("Mic monitor: %s   Touch debug: %s   Uptime: %lu s\n",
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
  else if (line == "MUTE") line = "MIC OFF";
  else if (line == "UNMUTE") line = "MIC ON";

  unsigned long now = millis();
  if (line == "HELP" || line == "?") { printHelp(); return; }
  if (line == "STATUS")              { printStatus(); return; }

  if (line.startsWith("MODE ")) {
    String m = line.substring(5); m.trim();
    if      (m == "NORMAL") setMode(MD_NORMAL, now);
    else if (m == "STUDY")  setMode(MD_STUDY, now);
    else if (m == "LOOK")   setMode(MD_LOOK, now);
    else Out.println(F("Use: MODE NORMAL | STUDY | LOOK"));
    return;
  }
  if (line == "STUDY" || line == "STUDY ON")  { setMode(MD_STUDY, now); return; }
  if (line == "STUDY OFF")                    { setMode(MD_NORMAL, now); return; }
  if (line == "LOOK"  || line == "LOOK ON")   { setMode(MD_LOOK, now); return; }
  if (line == "LOOK OFF")                     { setMode(MD_NORMAL, now); return; }

  if (line.startsWith("MOOD ")) {
    String m = line.substring(5);
    m.trim();
    lastActivity = now;
    if      (m == "HAPPY")     startHappy(true);
    else if (m == "SURPRISED") setState(ST_SURPRISED);
    else if (m == "IDLE")      setState(ST_IDLE);
    else if (m == "SLEEPY")    setState(ST_SLEEPY);
    else if (m == "SAD")       { lonely = true; setState(ST_SAD); }
    else { Out.println(F("Unknown mood. Try HAPPY, SURPRISED, IDLE, SLEEPY or SAD.")); return; }
    if (m == "HAPPY" || m == "IDLE") petted();      // forcing a cheerful mood counts as petting
    Out.printf("Mood: %s\n", m.c_str());
    return;
  }

  if (line.startsWith("REMIND")) {
    String a = line.substring(6); a.trim();
    if (a == "WATER") remindNow(1, now); else if (a == "FOOD") remindNow(2, now); else if (a == "MISS") remindNow(3, now);
    else Out.println(F("Use: REMIND WATER|FOOD|MISS"));
    return;
  }
  if (line.startsWith("WATER ") || line.startsWith("FOOD ")) {
    bool w = line.startsWith("WATER ");
    long v = line.substring(w ? 6 : 5).toInt();
    if (v < 1 || v > 600) { Out.println(F("Use: WATER <min> or FOOD <min> (1-600)")); return; }
    if (w) { waterEveryMs = v * 60000UL; nextWaterAt = now + waterEveryMs; } else { foodEveryMs = v * 60000UL; nextFoodAt = now + foodEveryMs; }
    Out.printf("%s reminder every %ld min, next one in %ld min.\n", w ? "Water" : "Food", v, v);
    return;
  }
  if (line.startsWith("MSG")) {                    // MSG text   or   MSG title|text
    String body = line.substring(3);
    body.trim();
    if (body.length() == 0) { Out.println(F("Use: MSG title|text")); return; }
    int bar = body.indexOf('|');
    String title = bar >= 0 ? body.substring(0, bar) : String("Message");
    String text  = bar >= 0 ? body.substring(bar + 1) : body;
    title.trim(); text.trim();
    msgPush(title.c_str(), text.c_str());
    return;
  }

  if (line == "CONFUSED") {
    if (state != ST_IDLE || pomoPhase != PM_IDLE) { Out.println(F("Only works while the pet is idle (no Pomodoro running).")); return; }
    idleAct = IA_CONFUSED;
    idleActStart = now;
    return;
  }

  if (line.startsWith("SAD AFTER")) {
    long v = line.substring(9).toInt();
    if (v < 1 || v > 600) { Out.println(F("Use: SAD AFTER <1-600 minutes>")); return; }
    sadAfterMs = (unsigned long)v * 60000UL;
    Out.printf("It will turn sad after %ld min without petting.\n", v);
    return;
  }

  if (line == "SLEEP") {
    if (state == ST_SLEEPY) Out.println(F("Already asleep."));
    else { setState(ST_SLEEPY); Out.println(F("Going to sleep.")); }
  } else if (line == "WAKE") {
    if (state == ST_SLEEPY) { lastActivity = now; wakeUp(); Out.println(F("Waking up.")); }
    else Out.println(F("Already awake."));
  } else if (line == "PET" || line == "LONG") {
    onGesture(G_LONG);
  } else if (line == "TAP") {
    onGesture(G_TAP);
  } else if (line == "DOUBLE") {
    onGesture(G_DOUBLE);
  } else if (line == "SOUND TEST") {
    soundReadyAt = 0;
    soundFlag = true;
    Out.println(F("Fake clap sent."));
  } else if (line.startsWith("MIC ")) {
    String arg = line.substring(4);
    arg.trim();
    micCommand(arg);
  } else if (line == "MIC") {
    micMonitor = !micMonitor;
    Out.println(micMonitor ? F("Mic monitor ON") : F("Mic monitor OFF"));
  } else if (line == "TOUCH DEBUG") {
    gestureDebug = !gestureDebug;
    Out.println(gestureDebug ? F("Touch debug ON") : F("Touch debug OFF"));
  } else if (line.startsWith("POMODORO")) {
    String arg = line.substring(8);
    arg.trim();
    pomodoroCommand(arg);
  } else {
    Out.println(F("Unknown command. Type HELP."));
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

// Picks an extra now and then. Runs every loop; does nothing outside plain idle.
void idleExtras(unsigned long now) {
  if (state != ST_IDLE || pomoPhase != PM_IDLE || mode != MD_NORMAL) { idleAct = IA_NONE; return; }
  if (idleAct != IA_NONE || now - stateStart < 2000) return;
  IdleAct next = IA_NONE;
  if (now - lastActivity >= CONFUSED_AFTER_MS && confusedFor != lastActivity) { next = IA_CONFUSED; confusedFor = lastActivity; }
  if (next == IA_NONE) return;
  idleAct = next;
  idleActStart = now;
}

// ---------- BLE phone link (Nordic UART style) ----------
// The phone writes a command line to RX; replies and state changes come back on TX.
#define BLE_NAME   "CyberPet"
#define BLE_SVC    "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_RX     "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"   // phone -> pet (write)
#define BLE_TX     "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"   // pet -> phone (notify)
const size_t BLE_CHUNK = 20;                                // safe size with the default MTU

BLECharacteristic* bleTx = nullptr;
String blePending;                                          // commands from the phone, newline separated
portMUX_TYPE bleMux = portMUX_INITIALIZER_UNLOCKED;

class BleServerCb : public BLEServerCallbacks {
 public:
  void onConnect(BLEServer*) override { bleConnected = true; }
  void onDisconnect(BLEServer*) override {
    bleConnected = false;
    BLEDevice::startAdvertising();                          // stay discoverable
  }
};

class BleRxCb : public BLECharacteristicCallbacks {
 public:
  void onWrite(BLECharacteristic* c) override {
    String v = String(c->getValue().c_str());
    v.trim();
    if (v.length() == 0 || v.length() > 40) return;
    portENTER_CRITICAL(&bleMux);
    if (blePending.length() < 200) { blePending += v; blePending += '\n'; }
    portEXIT_CRITICAL(&bleMux);
  }
};

void bleBegin() {
  BLEDevice::init(BLE_NAME);
  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new BleServerCb());
  BLEService* svc = server->createService(BLE_SVC);

  bleTx = svc->createCharacteristic(BLE_TX, BLECharacteristic::PROPERTY_NOTIFY);
#if __has_include(<BLE2902.h>)
  bleTx->addDescriptor(new BLE2902());
#endif
  BLECharacteristic* rx = svc->createCharacteristic(
      BLE_RX, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  rx->setCallbacks(new BleRxCb());

  svc->start();
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(BLE_SVC);
  adv->setScanResponse(true);
  BLEDevice::startAdvertising();
}

// Queue a line for the phone (state changes etc.)
void bleSay(const String& msg) {
  if (bleConnected && Out.bleOut.length() < 1500) Out.bleOut += msg;
}

// Called every loop: run phone commands, announce changes, send one chunk.
void bleLoop() {
  static bool wasConnected = false;
  static int lastState = -1, lastPhase = -1, lastPaused = -1, lastMode = -1;
  static unsigned long connectedAt = 0;

  if (bleConnected && !wasConnected) {
    connectedAt = millis();
    lastState = lastPhase = lastPaused = lastMode = -1; // resend mood, mode and timer to the new connection
    Out.bleOut = "";
    bleSay(String("Cyber Pet connected. State: ") + stateName() + "\n");
  }
  if (!bleConnected && wasConnected) { Out.bleOut = ""; }
  wasConnected = bleConnected;

  if (bleConnected) {
    // commands from the phone
    String cmd;
    portENTER_CRITICAL(&bleMux);
    int nl = blePending.indexOf('\n');
    if (nl >= 0) { cmd = blePending.substring(0, nl); blePending = blePending.substring(nl + 1); }
    portEXIT_CRITICAL(&bleMux);
    if (cmd.length()) {
      Out.toBle = true;
      Out.printf("> %s\n", cmd.c_str());
      runCommand(cmd);
      Out.toBle = false;
    }

    // live updates
    if ((int)state != lastState)                                   bleSay(String("state: ") + stateName() + "\n");
    if ((int)mode != lastMode)                                     bleSay(String("mode: ") + modeName() + "\n");
    if ((int)pomoPhase != lastPhase || (int)pomoPaused != lastPaused)
      bleSay(String("pomodoro: ") + pomoName() + (pomoPaused ? " (paused)" : "") + "\n");

    // one chunk per loop keeps the animation smooth
    // wait 1.5 s after connecting so the phone has switched notifications on
    if (Out.bleOut.length() && bleTx && millis() - connectedAt > 1500) {
      String chunk = Out.bleOut.substring(0, BLE_CHUNK);
      Out.bleOut = Out.bleOut.substring(chunk.length());
      bleTx->setValue((uint8_t*)chunk.c_str(), chunk.length());
      bleTx->notify();
    }
  }
  lastState = state; lastPhase = pomoPhase; lastPaused = pomoPaused; lastMode = mode;
}

void setup() {
  Serial.begin(115200);
  Out.println(F("Cyber Pet online. Type HELP for commands."));
  pinMode(TOUCH_PIN, INPUT_PULLDOWN);
  pinMode(SOUND_PIN, INPUT_PULLDOWN);
  pinMode(BUZZER_PIN, OUTPUT);

  Wire.begin(SDA_PIN, SCL_PIN);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Out.println("OLED not found. Check wiring / try address 0x3D.");
    while (true) delay(100);
  }
  Wire.setClock(400000);
  bleBegin();

  // CHANGE catches a clap whether the module's DO is active-high or active-low
  lastEdge = millis();
  attachInterrupt(digitalPinToInterrupt(SOUND_PIN), onSound, CHANGE);

  lastActivity = lastPetAt = millis();
  nextWaterAt = lastPetAt + waterEveryMs;
  nextFoodAt  = lastPetAt + foodEveryMs;                  // asks after the pet has been on for an hour
  nextMissAt  = lastPetAt + random(1800000L, 5400000L);
  wakeUp();                               // power-up: wake animation + melody, then idle
}

void loop() {
  handleSerial();
  handleInputs(millis());
  pomoUpdate(millis());
  buzzerUpdate(millis());
  bleLoop();
  idleExtras(millis());
  studyUpdate(millis());
  reminderUpdate(millis());
  messageUpdate(millis());
  reportMic(millis());

  unsigned long t = millis() - stateStart;

  display.clearDisplay();
  switch (state) {
    case ST_IDLE:      if (pomoPhase != PM_IDLE) drawPomodoroScreen(millis()); else drawIdle(t); break;
    case ST_HAPPY:     drawHappy(t);     break;
    case ST_SURPRISED: drawSurprised(t); break;
    case ST_SLEEPY:    drawSleepy(t);    break;
    case ST_WAKING:    drawWaking(t);    break;
    case ST_SAD:       drawSad(t);       break;
    case ST_MESSAGE:   drawMessage(t);   break;
  }
  drawPomodoroBar(millis());
  display.display();
  delay(15);
}
