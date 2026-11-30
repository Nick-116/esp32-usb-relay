# ESP32 USB Relay (NW3D)

![ESP32 USB Relay PCB](hardware/ESP32-USB-Relay.png)

A smart USB power switch built on the ESP32-C3-12-N4. It switches a USB-A port (up to 3 A) on and off, measures current draw, and has a physical button. It runs **ESPHome**, so Home Assistant finds it on its own. I have a 4-channel unit in the works. Claude helped build the firmware and case.

---

## Quick start (ESPHome + Home Assistant)

### 1. Flash it from your browser

**👉 [nick-116.github.io/esp32-usb-relay](https://nick-116.github.io/esp32-usb-relay/)**

Plug the relay in over USB-C, open that page in Chrome or Edge, and click **Install**. Nothing to install on your computer. If the port doesn't show up, hold **BOOT**, tap **RESET**, then let go of **BOOT**.

### 2. Connect it to Wi-Fi

Use whichever is easiest:

- The installer asks for your Wi-Fi right after flashing (Improv serial).
- The **Home Assistant phone app** finds it over Bluetooth and offers to set it up (Improv BLE).
- Join the `ESP32 USB Relay` hotspot and enter your Wi-Fi in the page that opens.

### 3. It shows up in Home Assistant

Go to **Settings → Devices & Services**. **ESP32 USB Relay (NW3D)** appears under *Discovered*. Click **Configure**, and you're done. There's no YAML and no MQTT broker to set up. Each unit gets the last 6 characters of its MAC added to its name, so several can share one network.

| Entity | What it does |
|---|---|
| **USB Power** (switch) | Turns the USB-A port on/off. Remembers its state after power loss |
| **USB Current** (mA) | Live current from the INA180 + 10 mΩ shunt |
| **USB Power Draw** (W) | Current × 5 V |
| **USB Energy Today** (kWh) | Ready for the Energy dashboard |
| **Over-Current Fault** | On when the SY6288 trips |
| **Button** | The front button: press to toggle the port, hold 10 s to factory reset |
| **Status LED** (config) | Turns the status light on/off |
| **Firmware** (update) | New GitHub releases show up as one-click updates in HA |
| Wi-Fi Signal, Uptime, IP, Restart, Factory Reset | Diagnostics |

### Status LED

| LED | Meaning |
|---|---|
| Solid green | USB port on |
| Off | USB port off and connected |
| Fast red blink | USB over-current fault |
| Slow red blink | Wi-Fi not connected / failed to connect |

### Customising / building it yourself

The config is in [`esphome/esp32-usb-relay.yaml`](esphome/esp32-usb-relay.yaml). If you adopt the device in the ESPHome Dashboard add-on, it pulls this config automatically (`dashboard_import`). To build it locally:

```bash
pip install esphome
esphome run esphome/esp32-usb-relay.yaml
```

Every push to `main` builds the firmware with GitHub Actions and republishes the web installer. Publishing a GitHub Release also attaches the `.bin` files to the release and sends Home Assistant an update notification.

---

## Case (3D printable)

| | |
|---|---|
| ![Assembled](case/renders/case-assembled.png) | ![Inside](case/renders/case-interior.png) |
| ![Lid underside](case/renders/lid-underside.png) | ![PCB clips and light pipe](case/renders/pcb-clips-lightpipe.png) |

Files in [`case/`](case/): `Base`, `Lid`, `Button` and `LightPipe` STLs, a STEP of all four, and the SolidCraft source (`.sc`).

- **Snap-fit lid**: two long flexible lips (44 mm × 5 mm) with hooked ridges that snap 0.7 mm into grooves in the base walls. The top of each hook is flat, so the lid stays put until you pry it open from the notch on the side.
- **Captive button**: the big orange button drops into the lid from the inside. Its flange keeps it from falling out. Its stem stops about 1 mm above the STATUS switch, so the switch isn't held down and you get a clean click. The hole has 0.4 mm of clearance on each side so the cap doesn't bind. Once the lid snaps shut it can't come loose.
- **Screw tabs**: wide tabs on both long sides with countersunk 5 mm holes (#8 / M4 wood screws), for mounting under a desk or shelf.
- Cutouts for USB-C (power in) and USB-A (switched out), an LED window, and pin-holes for BOOT/RESET.
- **PCB snap clips**: four flexible fingers in the base walls click over the edge of the board, so it stays in place with the lid off. They sit at spots along the board edge that are clear of components. To release the board, push the fingers outward with a small screwdriver.
- **Light pipe**: print `LightPipe` in clear PLA/PETG. It drops into the lid from the inside like the button, sits just above the status LED, and carries the light up to the top of the black case.
- Three posts on the lid also press the PCB onto ledges in the base.

**Printing:** PLA or PETG, 0.2 mm layers, no supports. Print the base open side up and the lid flat face down (flip it in your slicer). Print the button and light pipe cap face down. Use clear filament for the light pipe and 100% infill for the best glow.

**Assembly:** tilt the board USB-C end first into the base, then lower the USB-A end. Press the board down until all four clips click. Drop the button and light pipe into their holes from the inside of the lid, then snap the lid on.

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

---

## Legacy Arduino firmware (MQTT)

The original PlatformIO/Arduino firmware is still in [`src/`](src/) if you'd rather use MQTT discovery and a built-in web page than ESPHome.

### Features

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

### Building & flashing

#### Requirements

- [PlatformIO](https://platformio.org/) (CLI or VS Code extension)
- No external USB-to-UART adapter needed — the ESP32-C3 has a built-in USB Serial/JTAG controller

#### Flash

```bash
pio run --target upload   # from the repo root
```

The ESP32-C3-12-N4 must be in download mode before flashing. Hold the **BOOT** button, press and release **RESET**, then release **BOOT**. The device will re-enumerate as `/dev/cu.usbmodem*` (macOS) or `COM*` (Windows).

---

### First-time setup

1. Power on the device. It will broadcast an open WiFi AP: `ESP32-USB-Relay-XXXX`
2. Connect to it — a captive portal will open automatically (or navigate to `192.168.4.1`)
3. Enter your WiFi SSID and password
4. Optionally enter your MQTT broker address, port, and credentials
5. Click **Save & Connect** — the device will join your network and the AP will disappear

---

### Home Assistant MQTT setup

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

### Web API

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

### Dependencies

Managed automatically by PlatformIO:

- [FastLED](https://github.com/FastLED/FastLED) `^3.9.0`
- [PubSubClient](https://github.com/knolleary/pubsubclient) `^2.8`
