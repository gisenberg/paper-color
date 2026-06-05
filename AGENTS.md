# AGENTS.md

Context for developing firmware in this repository for the M5Stack PaperColor / M5Paper Color ESP32S3 Dev Kit.

## Device

- Product: M5Stack PaperColor, SKU C151, also referred to as M5Paper Color ESP32S3 Dev Kit.
- MCU: ESP32-S3R8, dual-core Xtensa LX7 up to 240 MHz.
- Memory: 16 MB flash, 8 MB PSRAM.
- Wireless: 2.4 GHz Wi-Fi.
- Display: 4 inch E6 full-color e-paper, ED2208-DOA / EL040EF1, 400 x 600.
- Audio: ES8311 codec at I2C address `0x18`, ES7210 ADC at `0x40`, MEMS mic, AW8737A speaker amp.
- Sensors/peripherals: SHT40 at `0x44`, RX8130CE RTC at `0x32`, microSD, IR emitter, two RGB LEDs, HY2.0-4P Grove port.
- User keys: GPIO 1, 9, and 10.
- Local USB serial observed on this machine: `/dev/cu.usbmodem1101`.

## Current Stack

Use PlatformIO with Arduino framework. This follows M5Stack's documented PlatformIO configuration for PaperColor:

- `platform = espressif32 @ 6.12.0`
- `board = esp32s3box`
- `framework = arduino`
- `board_build.partitions = default_16MB.csv`
- `board_upload.flash_size = 16MB`
- `board_build.arduino.memory_type = qio_opi`
- USB CDC enabled with `ARDUINO_USB_CDC_ON_BOOT=1` and `ARDUINO_USB_MODE=1`

Driver libraries:

- `M5Unified`: board/display/buttons/power/audio abstractions.
- `M5GFX`: drawing and e-paper support, including the ED2208 panel code.
- `M5PM1`: PMIC support for peripheral power and low-power work.

Installed during setup:

- PlatformIO CLI installed at `/Users/gisenberg/Library/Python/3.9/bin/platformio`.
- Initial successful dependency versions were `M5Unified 0.2.17`, `M5GFX 0.2.22`, and `M5PM1 1.0.7`.

## Common Commands

Build:

```sh
/Users/gisenberg/Library/Python/3.9/bin/platformio run -e m5stack-papercolor
```

Upload:

```sh
/Users/gisenberg/Library/Python/3.9/bin/platformio run -e m5stack-papercolor -t upload --upload-port /dev/cu.usbmodem1101
```

Serial monitor:

```sh
/Users/gisenberg/Library/Python/3.9/bin/platformio device monitor -e m5stack-papercolor -p /dev/cu.usbmodem1101
```

If upload does not auto-enter download mode, connect USB-C and press/hold the side reset button while the flash command starts.

For reliable boot-log capture on this machine, pyserial with an RTS reset pulse worked better than PlatformIO monitor:

```sh
python3 - <<'PY'
import serial, time

ser = serial.Serial('/dev/cu.usbmodem1101', 115200, timeout=0.2)
ser.dtr = False
ser.rts = True
time.sleep(0.2)
ser.rts = False
start = time.time()
while time.time() - start < 35:
    data = ser.read(512)
    if data:
        print(data.decode('utf-8', errors='replace'), end='', flush=True)
ser.close()
PY
```

## Wi-Fi Credentials

Do not commit Wi-Fi credentials. Create `include/wifi_config.h` locally:

```cpp
#pragma once

#define WIFI_SSID "your-ssid"
#define WIFI_PASSWORD "your-password"
```

`include/wifi_config.h` is ignored by git. The firmware builds without it and displays `Wi-Fi: not configured`.

## Current Firmware Behavior

- `src/main.cpp` is an SD-backed album player.
- It mounts the microSD card using SPI pins CS `47`, SCK `15`, MOSI `13`, MISO `14`, with card power/detect controlled through M5PM1.
- Albums live under `/papercolor/albums/<album-id>/` on the SD card.
- Each album needs `track.wav`; optional `title.txt` provides album metadata for serial logs.
- The display uses the embedded Vivi-inspired splash from `include/generated/vivi_splash_image.h`; SD-card `cover.png` files are no longer required or drawn.
- `track.wav` is streamed from SD in chunks with `M5.Speaker.playRaw(...)` and loops by default until stopped or another album is selected; WAV data no longer needs to be embedded in flash.
- Speaker master volume is `kSpeakerVolume = 255` on M5Unified's `0-255` scale.
- GPIO 9 / `M5.BtnB` cycles to the previous album and starts playback.
- GPIO 10 / `M5.BtnA` cycles to the next album and starts playback.
- GPIO 1 / `M5.BtnC` toggles playback for the selected album.
- The firmware exposes a USB-serial `PAPERPUT` protocol for writing files to SD while the card stays in the device.
- The firmware also exposes `PAPERPING`, `PAPERSCAN`, `PAPERLIST`, `PAPERSTAT`, and `PAPERSELECT`.
- `PAPERLIST` prints each album's index, title, and track path; `PAPERSELECT <index>` displays the embedded splash and selects an album by its zero-based index.
- The device does not expose the SD card as a USB mass-storage drive.
- Verified on 2026-06-05: on-device format succeeded, a 256 GB card mounted, and boot logs showed `Found album: Doom E1M1`, `Found album: E1M1 Style`, `Found album: Ragdoll`, `Album scan complete: 3 album(s)`.

## Album And WAV Asset Workflow

SD-card album layout:

```text
/papercolor/albums/my-album/
  track.wav
  title.txt   # optional, first line is used as metadata
```

Target WAV format:

- RIFF/WAVE PCM.
- 22,050 Hz sample rate is the known-good default.
- Unsigned 8-bit mono is recommended for smaller files and reliable throughput.
- 16-bit and stereo are supported by the current streaming path, but use more SD bandwidth.
- A 22.05 kHz 8-bit mono WAV uses about 22,050 bytes/second plus a small header.

Splash art:

- Use a `400 x 600` dithered grayscale-style PNG as the source for the firmware splash.
- The current source is `assets/vivi-inspired-splash-papercolor.png`.
- Regenerate `include/generated/vivi_splash_image.h` with `tools/pack_image.py` when changing the splash:

  ```sh
  python3 tools/pack_image.py \
    assets/vivi-inspired-splash-papercolor.png \
    include/generated/vivi_splash_image.h \
    --symbol kViviSplash \
    --fill
  ```

- The firmware uses `epd_fastest` when drawing the splash.

Recommended process to add one album:

1. Produce or obtain a legal source audio file.
2. Convert it to the target WAV format:

   ```sh
   ffmpeg -i source-audio.ext -ar 22050 -ac 1 -sample_fmt u8 assets/my-audio-22050-8bit-mono.wav
   ```

   If `ffmpeg` is unavailable, use any audio tool that can export unsigned 8-bit PCM WAV at 22.05 kHz mono.

3. Validate the WAV:

   ```sh
   python3 - <<'PY'
   import wave
   p = 'assets/my-audio-22050-8bit-mono.wav'
   with wave.open(p, 'rb') as w:
       print('channels', w.getnchannels())
       print('sample_width_bytes', w.getsampwidth())
       print('sample_rate', w.getframerate())
       print('frames', w.getnframes())
       print('seconds', w.getnframes() / w.getframerate())
   PY
   ```

4. Stage the album tree locally:

   ```sh
   mkdir -p /tmp/papercolor-sd/papercolor/albums/my-album
   cp assets/my-audio-22050-8bit-mono.wav /tmp/papercolor-sd/papercolor/albums/my-album/track.wav
   printf 'My Album\n' > /tmp/papercolor-sd/papercolor/albums/my-album/title.txt
   ```

5. Upload the prepared tree over USB serial:

   ```sh
   python3 tools/upload_sd_tree.py /tmp/papercolor-sd/papercolor \
     --dest /papercolor \
     --port /dev/cu.usbmodem1101 \
     --chunk-size 256 \
     --chunk-delay 0.03
   ```

6. If the card needs to be erased/reformatted on-device, use:

   ```sh
   python3 tools/upload_sd_tree.py /tmp/papercolor-sd/papercolor \
     --dest /papercolor \
     --port /dev/cu.usbmodem1101 \
     --force-format \
     --chunk-size 256 \
     --chunk-delay 0.03
   ```

   This erases the SD card before upload.

7. Verify boot logs and button behavior:

   ```sh
   python3 - <<'PY'
   import serial, time

   ser = serial.Serial('/dev/cu.usbmodem1101', 115200, timeout=0.2)
   ser.dtr = False
   ser.rts = True
   time.sleep(0.2)
   ser.rts = False
   start = time.time()
   while time.time() - start < 35:
       data = ser.read(512)
       if data:
           print(data.decode('utf-8', errors='replace'), end='', flush=True)
   ser.close()
   PY
   ```

Notes:

- `tools/prepare_sd_card.py` stages the repo's demo albums into a target directory or mounted card.
- `tools/upload_sd_tree.py` uploads any prepared file tree to the SD card via USB serial and triggers `PAPERSCAN`.
- Use `PYTHONUNBUFFERED=1` when you want immediate upload progress in long transfers.
- The validated reliable serial upload settings are `--chunk-size 256 --chunk-delay 0.03`.
- `--force-format` erases the card. Use it only when replacing all albums or recovering from a bad filesystem.
- Keep inspectable source WAVs and splash art under `assets/`.
- Generated C audio headers are no longer needed for normal album playback.

## Development Notes

- E-paper refreshes are slow, especially in quality mode. Avoid redrawing continuously in `loop()`.
- Initialize the board with `auto cfg = M5.config(); cfg.clear_display = false; M5.begin(cfg);`.
- Use `M5.Display.setEpdMode(...)` before drawing. `epd_quality` looks best; `epd_fast` or `epd_fastest` is better for iteration.
- Use an `M5Canvas` sprite for full-screen updates, then call `pushSprite(0, 0)`.
- The SHT40 uses SDA GPIO 3 and SCL GPIO 2 in M5Stack's examples.
- Audio codec power is on GPIO 45 and speaker amp enable is GPIO 46 per the pin map; prefer M5Unified audio APIs before touching those pins directly.
- RGB LED data pin is GPIO 21; power is managed through M5PM1.
- microSD uses CS GPIO 47, SPI CLK GPIO 15, MOSI GPIO 13, MISO GPIO 14; power and card detect are routed through M5PM1.
- Button labels in M5Stack docs map GPIO 1 to Button C, GPIO 9 to Button B, and GPIO 10 to Button A.

## Sources Checked

- M5Stack PaperColor product page: https://docs.m5stack.com/en/core/PaperColor
- M5Stack PaperColor Arduino quick start and examples: https://docs.m5stack.com/en/arduino/papercolor/program
- M5Stack PaperColor display example: https://docs.m5stack.com/en/arduino/papercolor/display
- M5Stack PaperColor SHT40 example: https://docs.m5stack.com/en/arduino/papercolor/sht40
- M5Stack PaperColor M5PM1 notes: https://docs.m5stack.com/en/arduino/papercolor/m5pm1
