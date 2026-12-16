# 🐰 Bunny: Your Mini Cyber Desk Companion

**Bunny** is an ESP32-powered cyber pet that lives on your desk. It has an animated OLED face, reacts to touch and sound, and shows moods through expressive eyes. Less gadget, more tiny companion.

<!-- Add a demo GIF or photo here -->
<!-- ![Bunny demo](docs/demo.gif) -->

---

## ✨ Features

### 🤖 Interactive Cyber Buddy
- Animated eyes with **12 expressions**, including Happy, Excited, Curious, Sleepy, Surprised, Confused, and Thinking
- Random idle animations so Bunny always feels alive
- Mood-based personality and reactions

### 🐾 Virtual Pet Mechanics
- Reacts to **touch** and **sound** (claps)
- Gets excited when petted
- **Double-tap** to put Bunny to sleep or wake it up
- Falls asleep automatically after **5 minutes** of inactivity (any interaction resets the timer)

### 📱 Smart Connectivity *(Planned)*
- Android connection over Bluetooth
- Wi-Fi notifications
- Remote interaction and customization

### ⏱️ Productivity *(Planned)*
- Built-in Pomodoro timer
- Focus and break reminders
- Desk companion notifications

---

## 🛠️ Hardware

| Component | Purpose |
|---|---|
| ESP32 development board | Main controller |
| 0.96" OLED display (I2C) | Animated facial expressions |
| Touch sensor module | Touch interaction |
| Digital sound sensor module | Clap and sound reactions |
| Android smartphone | Future Bluetooth connectivity *(planned)* |

### 🔌 Wiring

> Fill in the pins you used in your firmware.

| Module | Module Pin | ESP32 Pin |
|---|---|---|
| OLED | VCC | 3V3 |
| OLED | GND | GND |
| OLED | SDA | GPIO __ |
| OLED | SCL | GPIO __ |
| Touch sensor | OUT | GPIO __ |
| Sound sensor | DO | GPIO __ |

---

## 🧠 How It Works

The ESP32 is Bunny's brain. It reads the sensors, runs the interaction logic, and draws to the display.

1. **Display:** the OLED shows Bunny's animated eyes and expressions.
2. **Touch:** the touch sensor detects taps and petting and triggers reactions.
3. **Sound:** the sound sensor picks up claps and other loud noises.
4. **Sleep timer:** an inactivity timer puts Bunny to sleep after 5 minutes.
5. **Mood engine:** the ESP32 manages expressions, moods, and interaction logic.

---

## 💻 Tech Stack

| Area | Details |
|---|---|
| Microcontroller | ESP32 |
| Language | C++ |
| Display | OLED over I2C |
| Interfaces | GPIO, I2C |
| Wireless | Wi-Fi and Bluetooth *(planned)* |
| Tooling | Arduino IDE or VS Code |

---

## 🚀 Getting Started

### Prerequisites

- ESP32 development board
- 0.96" I2C OLED display
- Touch sensor module
- Digital sound sensor module
- USB cable for programming
- Arduino IDE (or a compatible environment) with ESP32 board support installed

### Installation

1. **Clone the repository**
   ```bash
   git clone https://github.com/420bunny69/bunny.git
   cd bunny
   ```
2. **Open the project** in Arduino IDE or VS Code.
3. **Install the required libraries** listed in the source code (for example, an SSD1306-compatible OLED library).
4. **Wire the hardware** as described in the [Wiring](#-wiring) section.
5. **Select your board and port**: choose your ESP32 board and its COM port.
6. **Upload the firmware.**
7. **Open the Serial Monitor** to see sensor readings and debug output.

---

## 🎮 Interactions

| Action | Bunny's reaction |
|---|---|
| Single touch / petting | Gets excited |
| Double-tap | Goes to sleep or wakes up |
| Clap / loud sound | Reacts to the noise |
| No interaction for 5 minutes | Falls asleep automatically |

---

## 🗺️ Roadmap

- [x] ESP32 project foundation
- [x] OLED display integration
- [x] Multiple facial expressions
- [x] Touch interaction
- [x] Sound-triggered interaction
- [x] Inactivity-based sleep mode
- [ ] Bluetooth connectivity with an Android app
- [ ] Wi-Fi notifications
- [ ] Pomodoro timer with focus and break reminders
- [ ] Remote customization

---

## 🤝 Contributing

Ideas, bug reports, and pull requests are welcome. Open an issue to start a discussion.

## 📄 License

Add your license here (for example, MIT) and include a `LICENSE` file in the repo.

---

<p align="center">Made with 💙 and a lot of blinking pixels.</p>
