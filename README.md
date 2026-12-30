# P1S Live

A small touch status screen for the Bambu Lab P1S, built on the ESP32-2432S028R "Cheap Yellow Display".

Unofficial project, not affiliated with or endorsed by Bambu Lab.

## What it does

- Live progress, time left, layer, temperatures and AMS slot
- File name and model preview
- Chamber light on and off
- A web page on your own network
- Setup from your phone, with no code editing
- Works with the printer in cloud mode, so Bambu Handy keeps working

**Known limit:** in cloud mode the printer refuses Pause and Stop from this display. The buttons are there, but use Bambu Handy or the printer for those. Printer firmware updates may change what works.

## What you need

- ESP32-2432S028R display (tested on one board only; versions differ)
- A USB cable that carries data
- A 2.4 GHz Wi-Fi network that the printer is also on
- The printer's IP address, serial number and LAN access code
- Optional: the printed case from MakerWorld below
https://makerworld.com/en/models/3969577-p1s-live-touch-status-screen-case-for-esp32#profileId-4629706

## Program the board

1. Install the [Arduino IDE](https://www.arduino.cc/en/software).
2. In **Boards Manager**, install **esp32 by Espressif Systems**, version 4.0.0.
3. In **Library Manager**, install **Adafruit GFX Library**, **Adafruit BusIO**, **PubSubClient** (2.8) and **ArduinoJson** (version 7).
4. Download this repository (**Code > Download ZIP**) and unzip it.
5. Open `P1S_Live_CYD/P1S_Live_CYD.ino`.
6. Choose **Tools > Board > ESP32 Dev Module**.
7. Choose **Tools > Partition Scheme > Huge APP (3MB No OTA/1MB SPIFFS)**.
8. Plug in the display, choose its port under **Tools > Port**, then select **Upload**. The first build can take several minutes.

If no port appears, install the CH340 USB driver.

## First start

1. Tap the three crosses to calibrate touch.
2. The screen shows **Setup mode** and a password. On your phone, join **P1S-Display** with that password.
3. Open `http://192.168.4.1`, enter your Wi-Fi and printer details, then save.
4. When the screen shows **USB PAIRING**, open **Tools > Serial Monitor**, set 115200 baud, type `TRUST` and press Enter within 30 seconds. Check the printer IP is right and you are on your own network first. This remembers your printer's certificate.

## Using it

- Tap the top-left corner to see the web page address and password (user `admin`).
- Hold the top-left corner for 3 seconds to open setup mode again.
- Send `CAL` in Serial Monitor to recalibrate touch, or `FORGET` to pair with a different printer.

## Troubleshooting

| Problem | Try |
|---|---|
| Mirrored or upside-down picture | In `Cyd.h`, change `TFT_MADCTL` to `0x28`, `0xE8` or `0x68` |
| Colours look like a negative | In `Cyd.h`, set `TFT_INVERT` to `true` |
| TLS or MQTT failed | Check the printer IP, serial number and access code |
| Web page will not load | Some guest networks stop devices seeing each other |

## Security

- The web page is not encrypted. Use it only on a network you trust.
- Anyone who can touch the display can see the web page password.
- Settings, including your Wi-Fi password, are stored unencrypted on the board. Reflash with **Erase All Flash Before Sketch Upload** enabled before giving it away.

## Credits

- Large digits use the DejaVu fonts. See `P1S_Live_CYD/FontLicence.txt`.
- Other text uses the fonts bundled with the Adafruit GFX Library.
