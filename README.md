# Paper Color Firmware

Custom firmware for the M5Paper Color ESP32S3 Dev Kit / PaperColor (SKU C151).

## Hardware Notes

- ESP32-S3R8, 16 MB flash, 8 MB PSRAM, 2.4 GHz Wi-Fi
- 4 inch ED2208-DOA / EL040EF1 E6 full-color e-paper display, 400 x 600
- ES8311 codec, ES7210 ADC, MEMS microphone, speaker and AW8737A amplifier
- SHT40 temperature/humidity sensor, RX8130CE RTC, microSD, IR, two RGB LEDs
- Buttons: GPIO 1, 9, and 10

## Toolchain

This project uses PlatformIO with the Arduino framework and M5Stack's current driver libraries:

- `M5Unified` for board initialization, display, buttons, power, speaker, and mic abstractions
- `M5GFX` for drawing to the color e-paper panel
- `M5PM1` for board power-management support as the project grows

## Wi-Fi Setup

Create `include/wifi_config.h` from the example:

```cpp
#pragma once

#define WIFI_SSID "your-ssid"
#define WIFI_PASSWORD "your-password"
```

The file is intentionally ignored by git.

## Current Demo

- Scans albums from the microSD card under `/papercolor/albums`.
- Displays a built-in Vivi-inspired splash image from firmware flash.
- Streams each album's `track.wav` from the SD card and loops it until playback is stopped or another album is selected.
- GPIO 9 / `BtnB` cycles up, GPIO 10 / `BtnA` cycles down, and GPIO 1 / `BtnC` toggles playback.
- Speaker master volume is set to `255` on M5Unified's `0-255` scale.

## microSD Album Setup

Each album is a directory with this shape:

```text
/papercolor/albums/example-album/
  track.wav
  title.txt   # optional album metadata, first line only
```

The current WAV playback path supports RIFF/WAVE PCM, 8-bit or 16-bit, mono or stereo. The known-good format is 22.05 kHz, unsigned 8-bit mono PCM:

```sh
ffmpeg -i source-audio.ext -ar 22050 -ac 1 -sample_fmt u8 assets/my-track-22050-8bit-mono.wav
```

The on-device splash is embedded in firmware from `assets/vivi-inspired-splash-papercolor.png` via `include/generated/vivi_splash_image.h`. SD-card album directories no longer need `cover.png`.

Splash art ingest notes:

- Keep original source art in `assets/`.
- Use portrait 400 x 600 art for the firmware splash.
- The display only receives the six PaperColor palette colors, but dithering gives the appearance of grayscale.
- Regenerate `include/generated/vivi_splash_image.h` after changing `assets/vivi-inspired-splash-papercolor.png`.
- The current command is:

  ```sh
  python3 tools/pack_image.py \
    assets/vivi-inspired-splash-papercolor.png \
    include/generated/vivi_splash_image.h \
    --symbol kViviSplash \
    --fill
  ```

To add one album manually:

```sh
mkdir -p /tmp/papercolor-sd/papercolor/albums/my-album
cp assets/my-track-22050-8bit-mono.wav /tmp/papercolor-sd/papercolor/albums/my-album/track.wav
printf 'My Album\n' > /tmp/papercolor-sd/papercolor/albums/my-album/title.txt
```

To stage the repo's current demo assets onto a mounted SD card:

```sh
python3 tools/prepare_sd_card.py "/Volumes/NO NAME"
```

Replace `/Volumes/NO NAME` with the SD card's actual mount point.
The staging tool may still create `cover.png` files for compatibility, but this firmware ignores them.

If the SD card is already in the PaperColor, flash firmware with the USB-serial upload protocol, then stage locally and upload over USB:

```sh
rm -rf /tmp/papercolor-sd
mkdir -p /tmp/papercolor-sd
python3 tools/prepare_sd_card.py /tmp/papercolor-sd
python3 tools/upload_sd_tree.py /tmp/papercolor-sd/papercolor --dest /papercolor --port /dev/cu.usbmodem1101
```

The device does not expose the SD card as a USB mass-storage drive. `tools/upload_sd_tree.py` uses the firmware's `PAPERPUT` serial protocol to write files to SD.

Useful USB-serial commands:

- `PAPERPING`: reports whether SD is mounted and how many albums are loaded.
- `PAPERSCAN`: rescans `/papercolor/albums`, redraws the first album, and reports the album count.
- `PAPERLIST`: prints each loaded album's index, title, and track path.
- `PAPERSTAT /path`: prints the file size for a path on SD.
- `PAPERSELECT index`: displays the album at the zero-based index from `PAPERLIST`.
- `PAPERPUT /path size`: writes one file to SD; normally use `tools/upload_sd_tree.py` instead of typing this manually.

To upload a prepared album tree while the card stays in the device:

```sh
python3 tools/upload_sd_tree.py /tmp/papercolor-sd/papercolor \
  --dest /papercolor \
  --port /dev/cu.usbmodem1101 \
  --chunk-size 256 \
  --chunk-delay 0.03
```

To erase and reformat the card on-device before uploading:

```sh
python3 tools/upload_sd_tree.py /tmp/papercolor-sd/papercolor \
  --dest /papercolor \
  --port /dev/cu.usbmodem1101 \
  --force-format \
  --chunk-size 256 \
  --chunk-delay 0.03
```

## Build And Upload

```sh
platformio run -e m5stack-papercolor
platformio run -e m5stack-papercolor -t upload --upload-port /dev/cu.usbmodem1101
platformio device monitor -e m5stack-papercolor -p /dev/cu.usbmodem1101
```

If upload does not auto-enter bootloader mode, press and hold the side reset button while the flash command is starting.
