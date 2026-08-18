# ESP32 USB Relay

![ESP32 USB Relay PCB](hardware/ESP32-USB-Relay.png)

A smart USB power switch based on the ESP32-C3-12-N4. Controls a USB port on/off via a physical button or web interface, monitors current draw, and integrates natively with Home Assistant via MQTT auto-discovery. I have a 4 channel unit in the works. Claude was used to build the firmware.

---

## Hardware

| Component | Part |
|---|---|
| MCU | ESP32-C3-12-N4 |
| USB power switch | SY6288F1ABC |
| Current sense amplifier | INA180A1IDBVT |
| Status LED | WS2812B (addressable RGB) |
| Shunt resistor | 10mΩ, 2512 package (R010) |

### Pin assignments

| GPIO | Function |
|---|---|
| 0 | INA180A1 output (ADC1_CH0) |
| 2 | Pushbutton (active LOW, internal pull-up) |
| 3 | SY6288F EN (HIGH = USB on) |
| 5 | WS2812B data |
| 10 | SY6288F OCB (pulled HIGH via 10kΩ) |

---

## Features

- **WiFi captive portal** — on first boot (or if saved WiFi is unavailable) the device broadcasts an open AP named `ESP32-USB-Relay-XXXX` where XXXX is the last 4 hex digits of the MAC address. Connect to it and enter your WiFi credentials.
- **Web control interface** — once on WiFi, access the device by hostname (`ESP32-USB-Relay-XXXX`) or its IP. Toggle the USB port, view live current draw in mA.
- **Physical button** — toggles USB power on/off regardless of WiFi state.
- **Home Assistant MQTT discovery** — configure a broker IP in settings and the device auto-registers as a switch + current sensor entity in HA. No manual YAML required.
- **Status LED**

| LED state | Meaning |
|---|---|
| Solid green | USB on, WiFi connected |
| Off | USB off, WiFi connected |
| Green + red flash every 5s | USB on, no WiFi |
| Red flash every 5s | USB off, no WiFi |
| 3 blue flashes | Just connected to WiFi |

---

## Building & flashing

### Requirements

- [PlatformIO](https://platformio.org/) (CLI or VS Code extension)
- No external USB-to-UART adapter needed — the ESP32-C3 has a built-in USB Serial/JTAG controller

### Flash

```bash
pio run --target upload
```

The ESP32-C3-12-N4 must be in download mode before flashing. Hold the **BOOT** button, press and release **RESET**, then release **BOOT**. The device will re-enumerate as `/dev/cu.usbmodem*` (macOS) or `COM*` (Windows).

---

## First-time setup

1. Power on the device. It will broadcast an open WiFi AP: `ESP32-USB-Relay-XXXX`
2. Connect to it — a captive portal will open automatically (or navigate to `192.168.4.1`)
3. Enter your WiFi SSID and password
4. Optionally enter your MQTT broker address, port, and credentials
5. Click **Save & Connect** — the device will join your network and the AP will disappear

---

## Home Assistant MQTT setup

1. Make sure the [Mosquitto broker add-on](https://github.com/home-assistant/addons/blob/master/mosquitto/DOCS.md) (or any MQTT broker) is running in Home Assistant
2. In the device's settings page (`/settings`), enter:
   - **Broker address** — the IP or hostname of your MQTT broker
   - **Port** — default 1883
   - **Username / Password** — if your broker requires authentication
3. Save. The device connects and publishes discovery payloads automatically.
4. In Home Assistant go to **Settings → Devices & Services → MQTT** — the device will appear as `ESP32 USB Relay XXXX` with two entities:
   - **USB Switch** — toggle USB power from HA
   - **USB Current** — live current draw in mA (updates every 5s)

---

## Web API

The device exposes a simple REST API on port 80:

| Endpoint | Method | Description |
|---|---|---|
| `/` | GET | Control page (or settings page if not on WiFi) |
| `/settings` | GET | WiFi & MQTT settings page |
| `/save` | POST | Save settings (`ssid`, `pass`, `mqtt_broker`, `mqtt_port`, `mqtt_user`, `mqtt_pass`) |
| `/reset` | GET | Clear saved WiFi credentials and return to AP mode |
| `/api/status` | GET | JSON status (`usb_on`, `wifi`, `current_ma`, `ina_mv`, `ssid`, `ip`, `rssi`) |
| `/api/usb` | POST | Set USB state (`state=1` for on, `state=0` for off) |

---

## Dependencies

Managed automatically by PlatformIO:

- [FastLED](https://github.com/FastLED/FastLED) `^3.9.0`
- [PubSubClient](https://github.com/knolleary/pubsubclient) `^2.8`
