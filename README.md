# ESP-32-Bluetooth-Controller-Using-mobile
# SUBO Xbox Controller

Turn your phone into a wireless gamepad for Fire TV and Xbox Cloud Gaming using an ESP32-S3.

The ESP32-S3 creates its own Wi-Fi hotspot and serves a touch controller page to your phone. It then forwards your input to the TV as a Bluetooth Low Energy (BLE) HID gamepad. No phone app to install and no router needed.

```
Phone (browser)  --Wi-Fi / WebSocket-->  ESP32-S3  --BLE HID-->  Fire TV
```

## Features

- Two analog sticks with a radial dead-zone, plus L3 and R3
- A, B, X, Y, LB, RB, D-pad, Start, Back, Menu and Home
- LT and RT with selectable strength (100 / 75 / 50 / 25%)
- Phone and TV connection indicators
- Failsafe: all inputs return to neutral if the phone goes quiet for 700 ms
- Controller page stored in the firmware, so there are no extra files to upload

## Requirements

**Hardware**

- ESP32-S3 development board
- USB cable for flashing and power
- A phone with a modern browser
- Fire TV or another BLE gamepad host

**Software**

- Arduino IDE
- `esp32 by Espressif Systems` board package

| Library | Author | Version |
|---|---|---|
| [ESP32-BLE-Gamepad](https://github.com/lemmingDev/ESP32-BLE-Gamepad) | lemmingDev | v0.8.0 API (master) |
| [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) | h2zero | 2.x |
| [WebSockets](https://github.com/Links2004/arduinoWebSockets) | Markus Sattler | 2.6 or newer |

## Installation

1. Clone or download this repository.
2. Open the `.ino` file in Arduino IDE.
3. Install the board package and libraries listed above.
4. Under **Tools**, set:
   - Board: `ESP32S3 Dev Module`
   - USB CDC On Boot: `Enabled`
   - CPU Frequency: `240 MHz`
   - Flash Size: your board's actual flash size
5. Change `AP_PASS` in the sketch (see [Security](#security)).
6. Upload.

## Usage

1. Power the ESP32-S3.
2. On the Fire TV, open the Bluetooth game controller settings and pair **SUBO Xbox Controller**.
3. On your phone, join the Wi-Fi network **SUBO-XBOX** (default password `12345678`).
4. Open `http://192.168.4.1` in the browser and rotate to landscape.
5. Check that both the **Phone** and **TV** dots are green.

The phone has no internet access while connected to the hotspot. If it warns you about this, choose to stay connected.

Fullscreen works in Android Chrome. iPhone Safari does not allow it for web pages.

## Configuration

Edit these at the top of the sketch.

| Setting | Default | Purpose |
|---|---|---|
| `AP_SSID` / `AP_PASS` | `SUBO-XBOX` / `12345678` | Hotspot name and password |
| `AP_CHANNEL` | `11` | Wi-Fi channel |
| `BLE_NAME` | `SUBO Xbox Controller` | Name shown when pairing |
| `PULSE_MS` | `110` | Length of each digital button press |
| `FAILSAFE_MS` | `700` | Timeout before inputs reset |
| `STICK_DEADZONE` | `0.12` | Stick dead-zone (0.0 to 0.5) |

**Note:** A, B, X, Y, the D-pad and the other digital buttons send one fixed-length press per tap. Holding a button does not keep it held. LT, RT and the sticks are held for as long as you touch them.

## Compatibility switches

Different hosts read gamepad inputs differently. Test with a gamepad tester and change these if needed.

| Switch | Set to `1` if |
|---|---|
| `RIGHT_STICK_Y_ON_RX` | Right stick up/down does not respond |
| `SWAP_TRIGGERS` | LT and RT are reversed |
| `TRIGGERS_ALSO_PRESS_L2R2` | An app ignores the analog triggers |
| `HOME_AS_MODE_BUTTON` | Home should act as the Guide button |

`BACK_SENDS_SELECT` is `1` by default (Back acts as View). Set it to `0` to send the Android Back key.

## Troubleshooting

| Problem | Try |
|---|---|
| TV dot stays red | Remove the device from the TV's Bluetooth list and pair again |
| Page does not load | Confirm you are on `SUBO-XBOX` and turn off mobile data |
| Build errors | Check the library versions above |
| Need logs | Open Serial Monitor at 115200 baud |

## Security

The default password is public in this repository. Change `AP_PASS` before using the controller, using at least 8 characters.

## Contributing

Issues and pull requests are welcome. Please mention your board, TV model and library versions.

## Disclaimer

This is an independent hobby project. It is not affiliated with or endorsed by Microsoft or Amazon. Xbox is a trademark of Microsoft, and Fire TV is a trademark of Amazon.
