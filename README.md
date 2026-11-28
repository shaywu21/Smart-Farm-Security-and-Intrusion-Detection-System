# Smart Pantry Monitor

An ESP32-based pantry monitoring and intrusion alert system developed for **CSE216L: Microprocessor, Interfacing and Assembly Language Lab**.

The project uses environmental sensors and motion detection to monitor a pantry area. It can detect activity, monitor temperature and humidity, and send alerts through Telegram. An automatic day/night mode uses network time and ambient light readings to determine when the monitoring system should be armed.

## Table of Contents

- [Project Overview](#project-overview)
- [Features](#features)
- [Hardware Requirements](#hardware-requirements)
- [Pin Configuration](#pin-configuration)
- [Software Requirements](#software-requirements)
- [Installation and Setup](#installation-and-setup)
- [Configuration](#configuration)
- [How It Works](#how-it-works)
- [Telegram Commands](#telegram-commands)
- [Debug Mode](#debug-mode)
- [Known Limitations](#known-limitations)
- [Possible Improvements](#possible-improvements)
- [Course Information](#course-information)
- [References](#references)

## Project Overview

The Smart Pantry Monitor is designed to provide basic monitoring and intrusion detection for a pantry or similar enclosed storage area.

An ESP32 acts as the main controller and receives input from a PIR motion sensor, an ultrasonic distance sensor, an LDR, and a DHT11 temperature and humidity sensor. Based on these readings and the configured operating schedule, the system controls its alarm indicators and communicates relevant events through a Telegram bot.

The system supports both manual and automatic arming. Its armed state is saved in the ESP32's non-volatile storage, allowing the system to restore that state after a restart.

This project is a proof of concept intended for laboratory demonstration. It is not designed to replace a commercial security system.

## Features

- **Motion detection:** Uses a PIR sensor to detect movement within the monitored area.
- **Distance detection:** Uses an ultrasonic sensor to detect objects within a configured distance.
- **Environmental monitoring:** Reads temperature and relative humidity through a DHT11 sensor.
- **Automatic day/night mode:** Combines NTP time and LDR readings to determine the operating mode.
- **Manual control:** Supports arming and disarming through Telegram and the physical button.
- **Alarm indicators:** Uses red and green LEDs and a buzzer to indicate system states.
- **Telegram notifications:** Sends system alerts and allows remote status checks.
- **Persistent armed state:** Uses ESP32 Preferences to retain the armed/disarmed state after a restart.
- **Event logging:** Maintains a limited event history in RAM.
- **Debug mode:** Provides serial commands for testing system behaviour without relying on every sensor input.

## Hardware Requirements

| Component | Purpose |
|---|---|
| ESP32 development board | Main microcontroller |
| PIR motion sensor | Detects movement |
| HC-SR04 ultrasonic sensor | Measures distance |
| LDR | Measures ambient light |
| DHT11 sensor | Measures temperature and humidity |
| Buzzer | Provides audible alerts |
| Red LED | Indicates alarm or warning states |
| Green LED | Indicates normal system states |
| Push button | Physical system control |
| Resistors | LED current limiting and voltage division |
| Breadboard and jumper wires | Circuit assembly |
| USB cable | Programming and power |

### Hardware Notes

The ESP32 GPIO pins are not 5V tolerant. The HC-SR04's Echo pin can output 5V, so a voltage divider or suitable level shifter must be used before connecting it to the ESP32.

Use current-limiting resistors with the LEDs. Depending on the buzzer's current requirements, a transistor driver may also be necessary.

Ensure that the sensors and ESP32 share a common ground. The power supply must also be capable of handling the ESP32's current requirements, particularly during Wi-Fi transmission.

## Pin Configuration

The current firmware uses the following GPIO assignments:

| Component | ESP32 GPIO |
|---|---:|
| PIR sensor | 27 |
| Ultrasonic Trigger | 22 |
| Ultrasonic Echo | 21 |
| LDR | 35 |
| Buzzer | 25 |
| Red LED | 26 |
| Green LED | 33 |
| Push button | 13 |
| DHT11 data | 14 |

If the circuit uses different pins, update the corresponding definitions in the firmware.

## Software Requirements

### Development Environment

- [Arduino IDE 2.x](https://www.arduino.cc/en/software)
- [ESP32 Arduino Core](https://github.com/espressif/arduino-esp32)
- USB-to-serial driver compatible with the development board

For the ESP32 board used in this project, the **CH341SER driver** is required on Windows. It provides USB-to-serial communication for boards that use the CH340/CH341 interface chip.

Download it from the [official WCH website](https://www.wch-ic.com/downloads/ch341ser_exe.html).

### Arduino Libraries

Install the following libraries through the Arduino IDE Library Manager:

| Library | Author | Purpose |
|---|---|---|
| DHT sensor library | Adafruit | DHT11 readings |
| Adafruit Unified Sensor | Adafruit | Sensor support dependency |
| UniversalTelegramBot | Brian Lough | Telegram bot communication |
| ArduinoJson 6.x | Benoit Blanchon | JSON parsing |

The project also uses headers included with the ESP32 Arduino Core:

- `WiFi.h`
- `WiFiClientSecure.h`
- `Preferences.h`
- `time.h`
- `sys/time.h`
- `math.h`

These do not need to be installed separately.

## Installation and Setup

### 1. Install the ESP32 Board Package

Open Arduino IDE and navigate to **File > Preferences**.

Add the following URL to the Additional Boards Manager URLs field:

```text
https://espressif.github.io/arduino-esp32/package_esp32_index.json
```

Open **Tools > Board > Boards Manager**, search for ESP32, and install the package published by Espressif Systems.

For additional information, refer to the [ESP32 Arduino Core documentation](https://docs.espressif.com/projects/arduino-esp32/en/latest/).

### 2. Install the USB-to-Serial Driver

Install the CH341SER driver if your development board uses a CH340/CH341 USB-to-serial chip.

After installation, connect the ESP32 and check Device Manager on Windows to confirm that a COM port appears.

### 3. Install the Required Libraries

Open the Arduino IDE Library Manager and install the libraries listed in the [Software Requirements](#software-requirements) section.

Make sure to use ArduinoJson 6.x for compatibility with the project.

### 4. Configure Credentials

The firmware keeps Wi-Fi and Telegram credentials separate from the main source code.

Locate `secrets.example.h` in the repository and create a copy named:

```text
secrets.h
```

Open the new file and enter your own credentials:

```cpp
#define WIFI_SSID "YOUR_WIFI_NAME"
#define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

#define BOT_TOKEN "YOUR_TELEGRAM_BOT_TOKEN"
#define CHAT_ID "YOUR_TELEGRAM_CHAT_ID"
```

Use the exact variable names and structure provided in the repository's `secrets.example.h` file if they differ from this example.

**Do not upload `secrets.h` to a public repository.** It contains private credentials. Keep it out of version control.

### 5. Configure the Telegram Bot

Create a Telegram bot through [BotFather](https://t.me/BotFather) and obtain its bot token.

Start a conversation with your bot and obtain your Telegram chat ID. Enter both values in `secrets.h`.

The bot uses the configured chat ID to restrict access to commands.

### 6. Upload the Firmware

Open `SmartPantryMonitor_v2.ino` in Arduino IDE.

Select the appropriate ESP32 board and COM port from the Tools menu. Connect the board and upload the firmware.

Open Serial Monitor at **115200 baud** to view startup messages, sensor readings, connection status, and debug output.

Some ESP32 development boards may require you to hold the BOOT button while the upload process begins.

## Configuration

The firmware contains several configurable thresholds and operating parameters.

| Parameter | Default behaviour |
|---|---|
| Time zone | Bangladesh Standard Time (UTC+6) |
| Core night period | 21:00 to 04:00 |
| Core day period | 09:00 to 16:00 |
| LDR dark threshold | 2800 |
| LDR light threshold | 2000 |
| Ultrasonic activation distance | 70 cm |
| Ultrasonic release distance | 80 cm |
| High-temperature alert | Above 30°C |
| High-humidity alert | Above 70% RH |
| Alarm frequency | 2500 Hz |

The LDR thresholds use hysteresis to reduce unnecessary switching when the ambient light level is close to the transition point. The readings may need adjustment depending on the sensor, wiring, and surrounding light conditions.

## How It Works

### Automatic Day/Night Mode

The system uses NTP to obtain the current time. It applies a fixed daily schedule for the core day and night periods and uses LDR readings during the transition periods.

If network time is unavailable, the system falls back to LDR-based detection.

### Intrusion Detection

The PIR and ultrasonic sensors operate as independent detection inputs.

The PIR sensor detects movement, while the ultrasonic sensor checks whether an object is within the configured distance. The ultrasonic readings include range validation and a timeout to avoid waiting indefinitely for a response.

The system uses separate activation and release distances to reduce rapid state changes near the detection threshold.

### Alarm Behaviour

The system uses the LEDs and buzzer to indicate different states.

During the entry period, the LEDs alternate and the buzzer produces intermittent tones. During a full alarm, the LEDs alternate more quickly and the buzzer produces a continuous 2.5 kHz tone.

### Environmental Monitoring

The DHT11 sensor provides temperature and humidity readings. The system generates alerts when either value exceeds its configured threshold.

Invalid sensor readings are rejected, and the system retains the last valid readings rather than treating failed measurements as new data.

### Persistent State

The armed/disarmed state is stored using the ESP32 Preferences library. This allows the system to restore its previous armed state after a restart.

Temporary alarm and entry states are not restored. The system starts those states from an idle condition after boot.

### Event Log

The system maintains a circular event log containing up to 20 recent events. This log is stored in RAM, so it is cleared when the ESP32 restarts.

## Telegram Commands

The Telegram bot provides remote control and monitoring functions.

The available commands are defined in the firmware. They include the following functions:

| Command | Purpose |
|---|---|
| `/start` | Starts interaction with the bot |
| `/help` | Displays command information |
| `/arm` | Arms the monitoring system |
| `/disarm` | Disarms the monitoring system |
| `/status` | Requests the current system status |
| `/log` | Requests recent event history |

Only the configured Telegram chat ID is allowed to issue commands.

## Debug Mode

The firmware includes a serial debug mode for testing system behaviour.

It allows selected operating conditions to be overridden so that features can be tested without waiting for natural sensor changes or specific times of day.

Debug overrides are temporary. They are cleared when debug mode is exited or when the designated reset option is used.

Refer to the serial output and debug menu in the firmware for the available test options.

## Known Limitations

This project is a laboratory prototype, and several limitations remain.

- The HC-SR04 provides distance measurements, not reliable directional tracking. The system cannot determine a person's exact direction of movement.
- A single PIR sensor cannot distinguish between different types of movement or identify a person.
- The DHT11 has limited accuracy compared with more advanced environmental sensors.
- LDR readings depend on the sensor's placement, surrounding light, and calibration.
- Automatic day/night mode uses fixed time periods rather than sunrise and sunset calculations.
- The event log is stored in RAM and does not survive a restart.
- Wi-Fi and Telegram communication depend on network availability.
- Telegram communication uses `setInsecure()` for TLS in this proof of concept. HTTPS is used, but the server certificate is not verified. This should be replaced with certificate verification before deployment in a security-sensitive environment.
- The system does not include battery backup, so a power interruption will stop monitoring.

## Possible Improvements

Future versions could include:

- Inventory tracking using load cells and HX711 modules.
- Expiry-date monitoring and notifications.
- Persistent event storage using non-volatile memory or an SD card.
- An OLED display for local status information.
- A web dashboard for remote monitoring.
- Two-beam IR detection for more reliable direction tracking.
- More accurate temperature and humidity sensors.
- Ventilation control based on environmental readings.
- Smoke or gas detection.
- Battery backup and power-failure notifications.
- Improved network handling and certificate-based TLS verification.

These features are not part of the current implementation.

## Course Information

**Course:** CSE216L  
**Course Title:** Microprocessor, Interfacing and Assembly Language Lab  
**Project:** Smart Pantry Monitor  
**Platform:** ESP32  
**Development Environment:** Arduino IDE

This project was developed as part of the CSE216L laboratory coursework to demonstrate microcontroller-based sensor interfacing, input processing, output control, network communication, and automation.

## References

- [Espressif Arduino-ESP32 Documentation](https://docs.espressif.com/projects/arduino-esp32/en/latest/)
- [Espressif Arduino-ESP32 GitHub Repository](https://github.com/espressif/arduino-esp32)
- [Adafruit DHT Sensor Library](https://github.com/adafruit/DHT-sensor-library)
- [Adafruit Unified Sensor Library](https://github.com/adafruit/Adafruit_Sensor)
- [Universal Telegram Bot Library](https://github.com/witnessmenow/Universal-Arduino-Telegram-Bot)
- [ArduinoJson Documentation](https://arduinojson.org/)
- [WCH CH341SER Driver](https://www.wch-ic.com/downloads/ch341ser_exe.html)
- [Arduino IDE](https://www.arduino.cc/en/software)

---

**Note:** This repository contains a proof-of-concept implementation developed for academic purposes. Hardware behaviour may vary depending on the components, wiring, and environmental conditions. The firmware should be tested with the actual circuit before use.
