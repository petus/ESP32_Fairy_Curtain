# ESP32 Fairy Curtain

[Česky](README.md) | **English**

Clock, nearby aircraft, weather forecast and precipitation radar on a **"Hello Fairy" Christmas LED curtain**
(20 strings × 20 RGB LEDs, 2 × 2 m, e.g. *Smart LED curtain lights* from Action).
The ESP32-S3 is **not wired** to the curtain: it talks to the original controller over Bluetooth LE,
just like the Hello Fairy app, and sends it complete 20 × 20 pictures.
Data sources (adsb.fi, ČHMÚ, RainViewer, Open-Meteo), WiFi setup and the web interface come from
the [LED_Matrix_Panel](https://github.com/petus/LED_Matrix_Panel) project.

![Screen preview](ESP32_Fairy_Curtain/docs/preview.png)

## What it shows

| Screen | On the curtain |
|--------|----------------|
| Clock | HH:MM in large digits, date below (optional), selectable colours |
| Aircraft | plane icon rotated to its heading (north up), colour by altitude: red < 1 km, orange, yellow, green, cyan > 9 km |
| Weather | icon (sun, moon, clouds, rain, snow, thunderstorm, fog) and temperature coloured by value |
| Radar | 20 × 20 crop around your location (about 120 × 120 km) in ČHMÚ colours, white dot = you, pink = Czech border. ČHMÚ for the Czech Republic, RainViewer for the rest of the world. **Boards with PSRAM only.** |
| Motif | Christmas motif from the library (tree, star, comet, snowflake, snowman, bell, advent wreath, gift, candy cane, bauble, gingerbread man, holly, Santa hat, carp, PF with year) or your own from the editor; one fixed, or the ticked ones in turn |
| Setup | blue WiFi + "AP" (setup network), yellow (connecting), green + "OK" (connected) |

![Christmas library](ESP32_Fairy_Curtain/docs/motifs.png)

**Motif editor** (Motifs tab): draw with finger or mouse on a 20 × 20 grid, 9 colours + off + custom hue,
flood fill, colour picker, "Show on the curtain" (60 s) and live preview. Up to 16 custom motifs can be saved
(flash, NVS), edited or deleted. Any Christmas motif can be used as a template ("Edit a copy").

**Motif movement** (Motifs tab): every motif, including your own, can have a movement (scrolling in four directions, blinking,
twinkle, snowfall, drawing line by line) and a speed. Scrolling and blinking are done by the curtain itself, the rest is sent step by step by the ESP32.

**Running text** (Motifs tab): a text of up to 60 characters, accents included, is saved as a custom motif and rotates with the others.
It always runs to its end. The ESP32 moves it step by step over Bluetooth, so it runs slowly.

**Alerts** (Display tab): an aircraft in range or rain interrupts whatever is shown, then the curtain goes back.
Each can be set separately: as long as it lasts, repeatedly, once or never. Boards without PSRAM show the weather
instead of the radar when it rains or snows.

Screen modes (automatic / rotation / motifs / fixed screen), night mode, viewing direction for aircraft
and the remaining settings work the same as in LED_Matrix_Panel.

**Curtain limitations:** each point can only show a colour (hue), white or off; brightness applies to the whole picture.
Pictures are uploaded over Bluetooth, that's why there are no seconds or smooth custom animations,
and the radar shows only the latest frame.

## Board and firmware upload

| Board | What works |
|---|---|
| [Seeed XIAO ESP32-S3](https://botland.cz/xiao/22878-seeed-xiao-esp32-s3-wifi-bluetooth-seeedstudio-113991114.html) (8 MB flash, 8 MB PSRAM), **recommended** | everything including the radar |
| Seeed XIAO ESP32-S3 Plus (16 MB flash, 8 MB PSRAM) | everything including the radar |
| LaskaKit ESP32-S3-DEVKit (has no PSRAM) | everything except the radar (the Radar option is greyed out on the web page) |

Bluetooth takes part of the internal RAM, so the radar needs PSRAM. The classic ESP32 and ESP32-C3 are not enough.

1. From [Releases](https://github.com/petus/ESP32_Fairy_Curtain/releases) download the `.merged.bin` **for your board**
   (`ESP32_Fairy_Curtain_XIAO-ESP32-S3_vX.Y.Z.merged.bin`, `…_XIAO-ESP32-S3-Plus_v…`, `…_LaskaKit-ESP32-S3-DEVKit_v…`; `X.Y.Z` is the version).
   A file built for a different flash size will not start.
2. Connect the board: the XIAO through its USB-C, the LaskaKit DEVKit through the USB-C marked **UART**.
3. Flash the file from address 0x0 at [esp32flasher.chiptron.cz](https://esp32flasher.chiptron.cz/), then press RESET.
   If the board does not connect or the upload does not start (more common on the XIAO): hold **BOOT** ("B" on the XIAO),
   briefly press **RESET** ("R") and release BOOT.

## First start

1. The ESP32 creates an open WiFi network **`ESP32-Fairy-Curtain-XXXX`**, the curtain shows a blue WiFi icon and "AP"
   (the curtain must be plugged in and switched on, a phone with the Hello Fairy app must be **disconnected**).
2. Connect with your phone, the page opens by itself (or go to `http://192.168.4.1`), choose your home network on the **WiFi** tab.
3. The curtain shows a green WiFi icon, the page is then at `http://esp32-fairy-curtain.local/`.
4. On the **Curtain** tab run the **Test picture**: a white row at the top and bottom, colours from left
   red → violet. If the picture is rotated or mirrored, fix it in the **Mounting** section.

The first curtain found with the name "Hello Fairy-…" is remembered (the address can be changed or forgotten).
The curtain accepts only one Bluetooth connection: to use the app, turn off
**Control the curtain** and the ESP32 releases the connection.

## Bluetooth and error handling

The connection runs in its own task (`fairy_ble.cpp`); the web server and data downloads never wait for the curtain.

| Situation | What the firmware does |
|-----------|------------------------|
| curtain not found (switched off, phone connected) | new scan after 2, 4, 8 … 60 s |
| connection lost (disconnect, power cut, interference) | detected by disconnect, write error or 3 unanswered status requests (every 20 s); reconnects and resends the **whole** picture |
| picture interrupted halfway | not treated as shown, sent again in full after reconnect |
| small MTU (picture does not fit into packets) | "MTU" error, nothing is sent, retry |
| different model (not 400 LEDs / 20 × 20) | warning on the web page, keeps sending |
| curtain switched to another effect with the remote | picture is resent after a set time (default 15 min, 0 = never) |
| night "off" | power-off command, in the morning power on and send the picture |
| brightness change | only a short command, the picture is not resent |

The **Curtain** tab shows state, address, signal strength, curtain firmware, picture counters and the last error.
Detailed log on the Serial Monitor (115200 Bd, keys `h` help, `t` test, `c` reconnect, `i` info).

WiFi must have power saving (modem sleep) enabled: WiFi and Bluetooth share one radio and ESP-IDF
crashes with sleep disabled and Bluetooth on. That's why `wifi_setup.cpp` calls `WiFi.setSleep(true)`.

## Building it yourself (Arduino IDE)

Tested with these versions:

| What | Version |
|---|---|
| Arduino IDE | 2.x |
| [esp32 by Espressif Systems](https://github.com/espressif/arduino-esp32) (Boards Manager) | **3.3.10** |
| [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) (h2zero) | **2.6.0** (must be 2.x) |
| [ArduinoJson](https://github.com/bblanchon/ArduinoJson) (Benoit Blanchon) | **7.4.3** |
| [PNGdec](https://github.com/bitbank2/PNGdec) (Larry Bank) | **1.1.6** |

**`build_opt.h` must stay in the sketch folder.** The Arduino IDE passes it to the sketch and the libraries. It sets
the PNGdec line buffer for the 680 px wide ČHMÚ image (without it the radar reports `PNG open error 7`) and a smaller Bluetooth stack.
After changing `build_opt.h` delete the build cache, otherwise the libraries are not rebuilt.

Board **ESP32S3 Dev Module**, in the *Tools* menu:

| Board | PSRAM | Flash Size | Partition Scheme |
|---|---|---|---|
| Seeed XIAO ESP32-S3 | OPI PSRAM | 8MB | 8M with spiffs (3MB APP/1.5MB SPIFFS) |
| Seeed XIAO ESP32-S3 Plus | OPI PSRAM | 16MB | 16M Flash (3MB APP/9.9MB FATFS) |
| LaskaKit ESP32-S3-DEVKit | Disabled (the board has no PSRAM) | 16MB | 16M Flash (3MB APP/9.9MB FATFS) |

Leave *USB CDC On Boot* **Disabled**; the log goes to both UART and native USB. The flash size must match the board:
firmware built for 16 MB does not start on an 8 MB board and keeps restarting (`Detected size(8192k) smaller than the size in the binary image header`).

Update over the web: *Sketch → Export Compiled Binary*, then upload the `.bin` on the web page under *System → Firmware update*.

## Custom motifs

Saved motifs live in NVS (namespace `fcmotifs`, keys `m0` to `m15`), each as a blob
with a name (max. 23 bytes UTF-8) and 400 colour bytes row by row. They take about 7 kB.
They survive a restart and a firmware update over the web (`.bin`). Flashing `.merged.bin` from address 0x0 or erasing flash deletes them together with the settings.

Web API (picture = 800 hex characters, 400 colour bytes row by row):

| Method | Path | What it does |
|--------|------|--------------|
| GET  | `/api/motifs` | list: `builtin`, `user` (`on` = selected for playback), `userMax`, `chosen`, `cycle` |
| GET  | `/api/motif?id=N` | one motif: `id`, `name`, `user`, `px` |
| POST | `/api/motif/save` | `{id?, name, px}`; without `id` creates a new motif, returns `id` |
| POST | `/api/motif/delete` | `{id}`, custom motifs only |
| POST | `/api/motif/show` | `{id}`, switches to the Motif screen |
| POST | `/api/motif/select` | `{id, on}` or `{all}`, motifs selected for playback |
| POST | `/api/motif/fx` | `{id, fx, speed}`, movement of a motif: `fx` 0 none, 1 left, 2 right, 3 up, 4 down, 5 blinking, 6 twinkle, 7 snowfall, 8 line by line; `speed` 0 to 2 |
| POST | `/api/motif/text` | `{id?, text, color, speed}`, running text (60 characters at most), saved as a custom motif |
| POST | `/api/motif/preview` | `{px}`, shows the picture for 60 s (editor preview) |

Ids 0 to 14 are Christmas motifs (14 = PF with year), ids 100 to 115 are custom.

## Protocol

Packet `AA cmd length data… checksum`. Picture = `D0(03) D0(00)`, 6× `DA` (79 points of
`indexH indexL colour`, index = x · 20 + y), 1.2 s pause, `D0(04) D0(01)`. Colour 0–180 = hue / 2,
254 off, 255 white. The protocol was reverse-engineered by
[nzrutman/hello_fairy_ble](https://github.com/nzrutman/hello_fairy_ble) (PROTOCOL_CURTAIN.md).

Movement: the first byte of `D0(01)` is the direction: 0 still, 5 blinking, 7 to 10 looped scrolling up / down / left / right,
the third byte is the speed 0 to 100. The picture is not uploaded again for that.

Redrawing speed (Curtain tab):

- **fastest**: only the points that changed, no clearing. A whole picture after connecting, power on, the regular refresh and use of the IR remote.
- **fast**: clear and send only the lit points.
- **slow**: all 400 points with the packets and pauses of the official app, about 3.2 s.

The first two go on as soon as the curtain answers, the app's pause is only the time-out. A packet never has more than 79 points (242 B), the curtain
cannot take longer ones. If the link is lost right after a fast redraw, the ESP32 switches to the slow one by itself.

## Project structure

```
ESP32_Fairy_Curtain.ino   setup() / loop()
build_opt.h         build switches for PNGdec and NimBLE (do not delete)
config.h            curtain size, colours, Bluetooth timing, defaults
fairy_ble.h/.cpp    Bluetooth connection to the curtain (own task, reconnect, keep-alive)
frame.h/.cpp        20×20 picture, colours, 3×5 and 3×7 fonts, rotation/mirroring
screens.h/.cpp      clock, aircraft, weather, radar, setup and test pictures
effects.h/.cpp      motif movement (twinkle, snowfall, line by line)
text_strip.h/.cpp   font of the running text (with accents)
motifs.h/.cpp       Christmas library (pixel art), custom motifs and texts in NVS
station.h/.cpp      which screen, night mode, brightness, curtain power
settings, wifi_setup, web, web_page, fetcher, net, time_sync, sun, adsb,
forecast, chmu, rainviewer, png_stream, radar_*  taken from LED_Matrix_Panel
```

Author: [chiptron.cz](https://chiptron.cz)

[Česky](README.md) | **English**
