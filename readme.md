# 🐟 Smart Fish Feeder (v3.3.4-htmx)

A robust, feature-rich automatic fish feeder powered by **ESP8266** and an **SG90 Servo**. 
This project provides a professional-grade solution for aquarium automation, focusing on long-term reliability, security, and a modern user experience.

## 🌟 Key Features
*   **Modern HTMX Web UI:** Ultra-lightweight dashboard with real-time "Out-of-Band" updates. Status and time refresh every 2 seconds without a full page reload.
    ![Web GUI Screenshot](Images/GUI.jpeg)
*   **Precision Scheduling:** Support for up to **5 independent daily feeding slots** with minute-level precision.
*   **Smart Timekeeping:** Automatic time synchronization via NTP (pool.ntp.org) with support for 16 timezones and automatic DST handling.
*   **Hardware Safety Watchdog:** A 60-second safety timeout stops the motor and detaches the servo if a cycle takes too long, preventing overfeeding or mechanical damage.
*   **Structured Persistence:** Configuration is stored in EEPROM with XOR checksums to detect and recover from data corruption.
*   **Security First:** 
    *   **CSRF Protection:** Anti-forgery tokens for all state-changing requests.
    *   **Brute-force Protection:** Exponential backoff on failed login attempts.
    *   **Safe Handling:** Secure memory management for passwords and inputs.
*   **Network Discovery:** 
    *   **mDNS:** Access via `http://fishfeeder.local`.
    *   **UDP Discovery:** Custom discovery protocol on port 8266 for integration with external scripts.
*   **Factory Reset:** A unique "triple-reboot" mechanism (reboot 3 times within 2 seconds) wipes settings and WiFi credentials.
*   **Multi-language:** Built-in support for English and Ukrainian.

---

## 🛠 Hardware Required
*   **Microcontroller:** Wemos D1 Mini (or any ESP8266).
*   **Actuator:** SG90 Servo Motor (180° standard or 360° continuous).
*   **Power:** 5V Micro USB. 
    *   *Tip:* Add a 470uF capacitor across 5V and GND if the ESP resets during motor startup.

### Wiring Diagram
| SG90 Servo | Wemos D1 Mini |
| :--- | :--- |
| Brown (GND) | GND |
| Red (VCC) | 5V / VIN |
| Orange (Signal) | D2 (GPIO4) |

---

## 🚀 Getting Started

### 1. Installation
1.  Install the **Arduino IDE**.
2.  Add ESP8266 Board support (File > Preferences > Additional Boards Manager URLs: `http://arduino.esp8266.com/stable/package_esp8266com_index.json`).
3.  Install libraries via Library Manager: `WiFiManager`, `Servo`.
4.  Open `fishfeeder.ino` and upload to your board.

### 2. Initial Setup
1.  On first boot, connect to the **"FishFeeder_AP"** WiFi network on your phone.
2.  Follow the portal instructions to connect the feeder to your home WiFi.
3.  Navigate to `http://fishfeeder.local` in your browser.
4.  **Default Password:** `admin`

---

## ⚙️ Technical Details
*   **Web Engine:** Uses `ESP8266WebServer` with manual chunked encoding management to support high-frequency HTMX polling without memory leaks.
*   **State Machine:** The feeder logic is strictly non-blocking. It uses a 3-step state machine (`START` -> `OPEN` -> `CLOSE`) synchronized with `millis()`, allowing the web server to handle requests while the fish are being fed.
*   **Memory Management:** Heavily optimized to prevent heap fragmentation. Most HTML fragments are served directly from PROGMEM using `sendContent_P`.

## 🐍 Debugging & Integration
A Python script `debug_feeder.py` is included to demonstrate automated device discovery on a local network.
```bash
python3 debug_feeder.py
```

---
**Happy Fish Keeping! 🐠**
