# 🐟 Smart Fish Feeder (ESP8266 + SG90)

A universal, standalone automatic fish feeder based on the **Wemos D1 Mini (ESP8266)** and **SG90 Servo**. 
This project is designed to work both with and without an internet connection, featuring a web-based GUI for configuration.

## 🌟 Features
* **WiFiManager:** No need to hardcode WiFi credentials. Connect via a captive portal.
* **Offline Mode:** Works without internet using internal `millis()` timers.
* **Web Interface:** Configure feeding intervals and portion sizes from any browser.
* **Persistence:** Saves your schedule to EEPROM so it survives power outages.
* **Universal Rotation:** Supports 360° continuous rotation or standard 180° servos.
* **Manual Override:** "Feed Now" button in the web UI.

---

## 🛠 Hardware Required
* **Microcontroller:** Wemos D1 Mini (or any ESP8266).
* **Actuator:** SG90 Servo Motor.
* **Power:** 5V Micro USB power supply.
* **Optional:** 100uF - 470uF Capacitor (to prevent brownouts during servo movement).



### Wiring Diagram
| SG90 Servo | Wemos D1 Mini |
| :--- | :--- |
| Brown (GND) | GND |
| Red (VCC) | 5V / VIN |
| Orange (Signal) | D4 (GPIO2) |

---

## 🚀 How to Use

### 1. Initial Setup (First Run)
1. Power on the device.
2. Search for a WiFi network named **"FishFeeder_Setup"** on your smartphone.
3. Connect (Default password: none, or as set in code).
4. A configuration page will pop up. Select your home WiFi and enter the password. 
   * *Note: If you want to use it strictly offline, wait 3 minutes or click "Exit" in the portal.*

### 2. Configuring the Schedule
1. Open your browser and go to the device's IP address (e.g., `192.168.1.50` or `192.168.4.1` if in AP mode).
2. Set the **Feeding Interval** (e.g., every 3, 6, 12, or 24 hours).
3. Set the **Portions** (number of rotations/cycles).
4. Click **Save**. The timer starts counting from the moment you hit save.

### 3. Changing WiFi Networks
If you move the feeder or change your router:
* The device will automatically open the Setup Portal if it can't find the old network.
* Alternatively, click the **"Reset WiFi"** button at the bottom of the web interface.

---

## 💻 Software Installation
1. Install **Arduino IDE**.
2. Add ESP8266 Board support (File > Preferences > Additional Boards Manager URLs).
3. Install the following libraries via **Library Manager**:
   * `WiFiManager` (by Tablatronix)
   * `Servo`
4. Copy the provided code, select **Lolin (Wemos) D1 R2 & mini**, and click **Upload**.

---

## ⚙️ Logic Explained
* **Timekeeping:** Instead of an RTC module, the system uses the internal `millis()` counter. It calculates the difference between the current time and the last feeding time.
* **Servo Control:** * `servo.write(180)` starts the rotation.
    * `delay(1000)` determines the duration of one rotation (adjust this based on your feeder's physical design).
    * `servo.write(90)` stops the motor.
* **EEPROM:** Configuration is stored in addresses 0 (Interval), 1 (Portions), and 2 (WiFi Config).

---

## ⚠️ Important Notes
* **Power:** Servo motors can cause voltage spikes. If the ESP8266 restarts every time it tries to feed, add a capacitor across the 5V and GND pins.
* **Precision:** Internal clocks may drift by a few seconds per day. For fish feeding, this is negligible.

---

**Happy Fish Keeping! 🐠**
