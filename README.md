# Desk Bunny (Cyber Pet)
 
A small desk companion built on an ESP32. It shows big animated eyes on a 0.96" OLED, reacts to touch and claps, runs a Pomodoro timer, reminds you to drink water and eat, plays little melodies on a buzzer, and can be controlled from a phone over Bluetooth LE.
 
Everything lives in one sketch: `desk-bunny-buzzer/desk-bunny-buzzer.ino`.
 
## Contents
 
- [Features](#features)
- [Hardware](#hardware)
- [Wiring](#wiring)
- [Build and upload](#build-and-upload)
- [How to use it](#how-to-use-it)
- [Modes](#modes)
- [Pomodoro timer](#pomodoro-timer)
- [Reminders](#reminders)
- [Buzzer sounds](#buzzer-sounds)
- [Commands](#commands)
- [Phone control (BLE)](#phone-control-ble)
- [Settings you can change in the code](#settings-you-can-change-in-the-code)
- [Troubleshooting](#troubleshooting)
- [Project notes](#project-notes)
 
## Features
 
- Expressive eyes: idle (blink, glance, breathe), happy, surprised, sleepy, sad (with tears) and a wake-up animation with a typed greeting and a beating heart
- Touch gestures: single tap, double tap, long press
- Clap detection that ignores speech and music, with tuning commands
- Pomodoro timer shown full screen instead of the eyes
- Three modes: Normal, Study (glasses, no distractions) and Look (stares at you, tiny natural wobble)
- Reminders for water, food and a random "miss you" that stay on screen until you touch the pet
- Sad eyes after 30 minutes without petting
- Buzzer melodies for waking up, Pomodoro, mic on/off, happy, sad and the water reminder
- Serial command interface and the same commands over BLE
- Everything is non-blocking (`millis()` based), so animations never freeze while sounds play
 
## Hardware
 
| Part | Notes |
|---|---|
| ESP32 dev board | Tested with a 30-pin DevKit V1 (board `esp32:esp32:esp32`) |
| 0.96" OLED, 128x64, I2C | SSD1306 controller, address `0x3C` |
| Touch sensor | TTP223 module, digital output |
| Sound sensor | KY-037 / KY-038 style module, digital output (`DO`) |
| Buzzer | Passive buzzer recommended (see [Buzzer sounds](#buzzer-sounds)) |
| Android phone (optional) | For BLE control |
 
Everything runs from 3.3 V with a common ground.
 
## Wiring
 
| Module pin | ESP32 pin |
|---|---|
| OLED SDA | GPIO 21 |
| OLED SCL | GPIO 22 |
| Touch sensor OUT | GPIO 27 |
| Sound sensor DO | GPIO 26 |
| Buzzer + | GPIO 25 |
| Buzzer - | GND |
| All module VCC | 3V3 |
| All module GND | GND |
 
To use other pins, change the `#define` lines under `// ---------- Hardware ----------` near the top of the sketch.
 
## Build and upload
 
### Arduino IDE
 
1. Install the ESP32 board package (Boards Manager, "esp32 by Espressif Systems"). The sketch was developed against core 3.3.6.
2. Install these libraries from the Library Manager (the versions in `libraries_lock.json`):
   - Adafruit GFX Library 2.0.1
   - Adafruit BusIO 1.17.4
   - Adafruit SSD1306 2.5.18
3. The BLE library ships with the ESP32 core, nothing to install.
4. Select **Tools > Board > ESP32 Dev Module**.
5. If you get "Sketch too big", select **Tools > Partition Scheme > Huge APP (3MB No OTA/1MB SPIFFS)**. BLE makes the sketch larger than the default partition allows.
6. Upload, then open the Serial Monitor at **115200 baud** with line ending **Newline**.
 
### arduino-cli
 
```bash
arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app desk-bunny-buzzer
arduino-cli upload  --fqbn esp32:esp32:esp32 -p <your-port> desk-bunny-buzzer
```
 
## How to use it
 
### Touch
 
| Gesture | What happens |
|---|---|
| Single tap | Happy eyes (and a short happy chirp). If asleep, wakes up |
| Double tap | Toggles sleep and wake |
| Long press (3 s or more) | Excited happy with floating hearts. Stays happy while you keep petting |
| Any tap while a message or reminder is showing | Dismisses it |
 
### Sound
 
A loud clap startles the pet (surprised eyes). A clap while it sleeps wakes it up. The sensor is digital, so it cannot measure loudness. Instead the sketch checks the shape of the sound: it must follow a quiet moment, be short, and have few pin changes. Speech and music are ignored.
 
### Automatic behaviour in Normal mode
 
| After | What happens |
|---|---|
| 3 min with no touch or clap | A one-off confused look with a question mark |
| 5 min with no touch or clap | Falls asleep (never during a running Pomodoro) |
| 30 min without being petted | Sad eyes, tears. After 10 min of sadness it dozes off, still sad. A touch cheers it up |
| Power-up or waking from sleep | Wake-up animation, then a greeting |
 
## Modes
 
Switch with `MODE NORMAL|STUDY|LOOK`, or the shortcuts `STUDY`, `STUDY OFF`, `LOOK`, `LOOK OFF`.
 
### Normal
 
Everything described above.
 
### Study
 
For focused work. The pet wears round glasses and stays quiet.
 
- Never goes to sleep
- Ignores claps (no surprise) and touch (no happy, no sleep gestures)
- Touch still dismisses reminders, so those work as usual
- Every 30 minutes it shows "good work jaan, keep going" for 15 seconds, then returns to the glasses
- Counts as company, so it never turns sad
- The confused look is switched off
 
### Look
 
The pet just looks at you.
 
- No glancing around, only blinking and a small, slow wobble so it feels alive
- Everything else works as in Normal mode (touch, claps, reminders, sad eyes, Pomodoro)
- Sleeps after 1 hour without touch or clap instead of 5 minutes (`LOOK_SLEEP_AFTER_MS`)
- The confused look is switched off
 
## Pomodoro timer
 
While a session runs, the timer replaces the eyes: phase name, session counter, a big `mm:ss` countdown, a progress bar and one dot per focus session. Touch and claps still show the eyes briefly, then the timer returns. A running session keeps the pet awake and counts as company.
 
Defaults: 25 min focus, 5 min short break, 15 min long break, long break after every 4 focus sessions.
 
| Command | Effect |
|---|---|
| `POMODORO START` | Start, or resume if paused |
| `POMODORO STOP` | Pause |
| `POMODORO RESET` | Cancel and reset the counter |
| `POMODORO SET FOCUS\|SHORT\|LONG\|CYCLES <n>` | Change lengths in minutes (1-180), applied to the next phase |
| `POMODORO FAST` | Test speed, 1 minute = 1 second. Run again to go back to normal |
 
The pet celebrates when a focus session ends, and wakes up with a perky cue when a break ends. 
 
## Reminders
 
Each reminder takes over the screen with big text and stays until you touch the pet, even if it is asleep.
 
| Reminder | Default timing | Text |
|---|---|---|
| Water | Every 45 min | "Drink water bunnie" with a water drop |
| Food | Every 60 min after power-on | "Bhookh toh ni lgi?" |
| Miss you | Random, every 30-90 min | "Miss You Jaan" with a beating heart |
 
Only one shows at a time, with at least 3 quiet minutes between them. Change the water and food intervals with `WATER <min>` and `FOOD <min>`, or test with `REMIND WATER|FOOD|MISS`. The texts are in `remindNow()`; use `/` to split lines (3 lines of up to 10 characters fit).
Reminders do not work when clock or pomodoro modes are going on; this is done so that the focus is on the mode and not the reminders
 
## Buzzer sounds
 
Melodies are played without blocking, one note at a time, using `tone()` on GPIO 25.
 
| Event | Melody |
|---|---|
| Waking up from sleep | Ascending three notes (C5, E5, G5) |
| Pomodoro start or resume | Two rising notes |
| Focus session finished | Four rising notes |
| Break over | Wake-up melody (the dedicated three-note break-over tune is started first, but the wake-up that follows replaces it straight away) |
| Mic turned on (`MIC ON` / `UNMUTE`) | Two notes, rising |
| Mic muted (`MIC OFF` / `MUTE`) | Two notes, falling |
| Single tap (happy) | Short two-note chirp |
| Turning sad | Two low falling notes |
| Water reminder | Three rising notes |
 
Notes:
 
- A **passive** buzzer plays the real melodies. An **active** buzzer has a fixed tone and will only beep in the same rhythm.
- The mic sounds play for commands from both the Serial Monitor and the phone.
- Power-up shows the wake-up animation but does not play the wake-up melody. Only waking from sleep does.
- To edit a melody, change its `MEL_*` array near the top of the sketch. Each entry is `{frequency in Hz, length in ms}`; frequency `0` is a pause.
 
## Commands
 
Type these in the Serial Monitor, or send them over BLE. They are not case sensitive. `HELP` prints this list on the device.
 
| Command | Effect |
|---|---|
| `HELP` | Command list |
| `STATUS` | State, mode, timers, pins and sensor levels |
| `MODE NORMAL\|STUDY\|LOOK` | Switch mode (shortcuts: `STUDY`, `STUDY OFF`, `LOOK`, `LOOK OFF`) |
| `MOOD HAPPY\|SURPRISED\|IDLE\|SLEEPY\|SAD` | Force a mood |
| `SLEEP` / `WAKE` | Go to sleep / wake up |
| `PET` | Same as a long press |
| `TAP` / `DOUBLE` / `LONG` | Fake a touch gesture |
| `SOUND TEST` | Fake a clap |
| `MIC ON` / `MIC OFF` | Listen for claps / ignore them (shortcuts: `UNMUTE`, `MUTE`) |
| `MIC` | Mic monitor on/off, prints every sound burst |
| `MIC LEARN` | Clap about 5 times in 15 s and it sets its own clap limits |
| `MIC SET MAXMS\|EDGES\|QUIET <n>` | Set clap limits by hand. `MIC RESET` restores the defaults |
| `TOUCH DEBUG` | Touch timing output on/off |
| `REMIND WATER\|FOOD\|MISS` | Show a reminder now |
| `WATER <min>` / `FOOD <min>` | Reminder intervals in minutes |
| `MSG title\|text` | Show a test message |
| `CONFUSED` | Play the confused look now |
| `SAD AFTER <min>` | Minutes without petting before it turns sad (default 30) |
| `POMODORO ...` | See [Pomodoro timer](#pomodoro-timer) |
 
Single-letter shortcuts: `h` happy, `s` surprised, `z` sleep, `i` idle, `t` tap, `d` double, `l` long, `w` wake, `m` mic monitor.
 
## Phone control (BLE)
 
The pet advertises as **CyberPet** using a Nordic UART style service. Any app or page that speaks it can send the commands above and show the replies; the pet also reports `state:`, `mode:` and `pomodoro:` changes.
 
| Item | UUID |
|---|---|
| Service | `6E400001-B5A3-F393-E0A9-E50E24DCCA9E` |
| RX (phone writes commands) | `6E400002-B5A3-F393-E0A9-E50E24DCCA9E` |
| TX (pet notifies replies) | `6E400003-B5A3-F393-E0A9-E50E24DCCA9E` |
 
Commands are limited to 40 characters. Web Bluetooth works in Chrome on Android and desktop, and needs the page to be served over HTTPS. The pet works fine with no phone connected.
 
## Settings you can change in the code
 
| Setting | Default | Where |
|---|---|---|
| `SLEEP_AFTER_MS` | 5 min | Timing block (use `15000` while testing) |
| `LOOK_SLEEP_AFTER_MS` | 1 hour | Timing block |
| `STUDY_MSG_EVERY_MS` / `STUDY_MSG_SHOW_MS` | 30 min / 15 s | Timing block |
| `sadAfterMs` | 30 min | Timing block, or `SAD AFTER <min>` |
| `SAD_SHOW_MS` | 10 min | Timing block |
| `CONFUSED_AFTER_MS` | 3 min | Idle extra section |
| `TAP_MAX_MS`, `DOUBLE_GAP_MS`, `PET_HOLD_MS` | 600 / 550 / 3000 ms | Timing block, for gesture feel |
| Clap limits | 400 ms quiet, 300 ms, 8 changes | `DEF_QUIET_MS`, `DEF_CLAP_MAX_MS`, `DEF_CLAP_MAX_EDGES` |
| `GREET_1`, `GREET_2` | "hello" / "vanshika" | Wake-up greeting section. Keep `GREET_2` to 8 characters or less so it fits with the heart |
| `gestureDebug` | `true` | Prints touch timings, set `false` once you are happy |
 
## Troubleshooting
 
**Compile error: "Sketch too big" / "text section exceeds available space"**
Choose the Huge APP partition scheme (see [Build and upload](#build-and-upload)).
 
**Compile error: `conflicting declaration 'const int RX'`**
The ESP32 core already defines `RX` and `TX`. This sketch uses `LX_EYE` and `RX_EYE` for the eye positions; do not rename them back.
 
**Compile error about a type "was not declared in this scope" in a function signature**
The Arduino IDE generates function prototypes before the first function, so a custom `enum` or `struct` used in a signature must be declared above it (the sketch does this with a forward declaration for the buzzer notes).
 
**OLED stays blank, Serial says "OLED not found"**
Check SDA/SCL wiring and power. Some modules use address `0x3D`; change `OLED_ADDR`.
 
**Buzzer is silent**
Check `+` on GPIO 25 and `-` on GND. Test with `MIC OFF` (plays a falling pair) or `MOOD SAD`. An active buzzer with the wrong polarity stays silent.
 
**Pet is constantly surprised**
The sound sensor is too sensitive. Turn its pot counter-clockwise until `STATUS` shows `Mic noise: 0 changes` in a quiet room. The sketch also warns you over Serial and BLE.
 
**Claps only work sometimes**
Run `MIC` and clap about 10 times. Each burst prints as `-> CLAP` or `-> ignored`. Then either run `MIC LEARN`, or loosen the limits with `MIC SET QUIET <ms>` (shorter) and `MIC SET EDGES <n>` (higher). A recent noise before the clap resets the quiet window, which is the most common cause. Muting with `MIC OFF` makes it ignore everything.
 
**Double tap acts like a single tap**
Run `TOUCH DEBUG` and read the timings it prints, then adjust `TAP_MAX_MS` and `DOUBLE_GAP_MS`.
 
**Phone cannot connect**
The page must be opened over HTTPS in Chrome. Check that Bluetooth and location are on, and that nothing else (Serial Monitor does not matter) is already connected to the pet.
 
## Project notes
 
- Single sketch, about 1,400 lines, no Wi-Fi.
- State machine: `ST_IDLE`, `ST_HAPPY`, `ST_SURPRISED`, `ST_SLEEPY`, `ST_WAKING`, `ST_SAD`, `ST_MESSAGE`, plus a separate mode (`MD_NORMAL`, `MD_STUDY`, `MD_LOOK`) and Pomodoro phase.
- Settings are not saved, so everything returns to the defaults after a power cycle.
- Not included: a speaker/Bluetooth audio output, phone notification mirroring and an enclosure design.
 
