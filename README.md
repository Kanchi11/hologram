# ESP32 Hologram Display ✈️

A tiny "floating" hologram display for your desk, built on an ESP32 and a 0.96" OLED inside a
Pepper's-ghost box. It cycles through:

| Screen | What it shows |
|---|---|
| **Clock** | Time and date, synced from the internet |
| **Room** | Temperature and humidity from a DHT11 sensor |
| **Flight radar** | Live aircraft around your location: tiny plane icons pointing where they fly, sweeping radar line |
| **Flight card** | Nearest airline flight: airline, flight number, route (e.g. `RDU → ATL`), aircraft type, altitude, animated jet |
| **Hologram photo** | A picture with the background faded to black, plus a beating heart |
| **Framed photo** | The same picture as a normal photo in a frame |

Only airline flights with a known, *plausible* route are shown, so there are no private planes and no wrong routes.

## Hardware

- ESP32 dev board (built with the ELEGOO ESP-32 starter kit board)
- 0.96" SSD1306 OLED, 128×64, I2C
- DHT11 temperature/humidity module (optional)
- Push button (optional: short press = next screen, hold = change mirror mode)
- A small clear box with a sheet of acrylic/acetate at 45° above (or below) the OLED, which makes the image float

### Wiring

| Part | Pin | ESP32 |
|---|---|---|
| OLED | GND / VCC / SCL / SDA | GND / 3V3 / GPIO 22 / GPIO 21 |
| DHT11 | S / + / − | GPIO 4 / 3V3 / GND |
| Button | one leg / opposite leg | GPIO 32 / GND |

## Setup

1. **Arduino IDE**: add the board package *esp32 by Espressif Systems*, select **ESP32 Dev Module**.
2. **Libraries** (Library Manager): `Adafruit SSD1306`, `Adafruit GFX`, `DHT sensor library`,
   `Adafruit Unified Sensor`, `ArduinoJson` (v7).
3. **Wi-Fi**: copy `secrets.example.h` to `secrets.h` and fill in your 2.4 GHz Wi-Fi.
   `secrets.h` is in `.gitignore`, so your password never gets committed.
4. **Location**: set `HOME_LAT` / `HOME_LON` and `RADAR_RANGE_NM` near the top of `hologram.ino`.
5. **Your own photo (optional)**:
   ```bash
   pip install pillow
   python3 tools/photo_to_oled.py my_photo.jpg > photos.h
   ```
   `photos.h` is also ignored by git. Without it, placeholder pictures from `photos.example.h` are used.
6. **Hologram orientation**: set `SCREEN_ORIENTATION` (0 normal, 1 mirror, 2 flip, 3 rotate 180)
   until it reads correctly in the reflection.
7. Upload. Serial Monitor at 115200 baud shows what the flight lookups are doing.

## How the flight data works

- **Positions** come from free community ADS-B networks: [adsb.fi](https://adsb.fi) first (streamed,
  so it uses very little memory), with [adsb.lol](https://adsb.lol) and [airplanes.live](https://airplanes.live) as backups.
  They're refreshed every 60 s, and planes are dead-reckoned between updates so they move smoothly.
- **Routes** come from adsb.lol's route service. Each plane's callsign *and* current position are
  sent, and only routes adsb.lol marks as **plausible** are shown.
- **Airline names and flight numbers** (e.g. `DAL1234` → Delta, `DL1234`) come from a small table in the sketch.
- The download runs on the ESP32's second core, so the display never freezes.

Please respect these free services: keep the refresh at 60 s or more, for non-commercial use only.

## Project files

| File | Purpose |
|---|---|
| `hologram.ino` | The sketch |
| `secrets.example.h` | Template for your Wi-Fi details |
| `photos.example.h` | Placeholder pictures |
| `tools/photo_to_oled.py` | Converts any photo into the two OLED pictures |
