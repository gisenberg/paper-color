#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <M5Unified.h>
#include <M5PM1.h>

#include "generated/vivi_splash_image.h"

namespace {
M5Canvas canvas(&M5.Display);
M5PM1 pm1;

constexpr uint8_t kSdCsPin = 47;
constexpr uint8_t kSdSckPin = 15;
constexpr uint8_t kSdMosiPin = 13;
constexpr uint8_t kSdMisoPin = 14;
constexpr uint32_t kSdFrequency = 25000000;

constexpr char kAlbumRoot[] = "/papercolor/albums";
constexpr size_t kMaxAlbums = 24;
constexpr size_t kNameLen = 32;
constexpr size_t kPathLen = 128;
constexpr uint8_t kMusicChannel = 0;
constexpr uint8_t kSpeakerVolume = 255;
constexpr size_t kAudioBufferBytes = 8192;
constexpr size_t kSerialBufferBytes = 4096;
constexpr epd_mode_t kAlbumEpdMode = epd_mode_t::epd_fastest;
constexpr uint32_t kPlaybackPrimeTimeoutMs = 700;

struct Album {
    char name[kNameLen];
    char wavPath[kPathLen];
};

struct WavInfo {
    uint16_t channels = 0;
    uint16_t bitsPerSample = 0;
    uint32_t sampleRate = 0;
    uint32_t dataOffset = 0;
    uint32_t dataSize = 0;
    uint16_t blockAlign = 0;
};

Album albums[kMaxAlbums];
size_t albumCount = 0;
size_t currentAlbum = 0;
bool sdReady = false;

TaskHandle_t playbackTask = nullptr;
SemaphoreHandle_t sdMutex = nullptr;
volatile bool playbackStopRequested = false;
volatile bool playbackRunning = false;
volatile bool playbackPrimed = false;

uint8_t audioBuffers[3][kAudioBufferBytes];
uint8_t serialBuffer[kSerialBufferBytes];

void scanAlbums();
void stopPlayback();

class SdLock {
public:
    explicit SdLock(TickType_t timeout = portMAX_DELAY)
        : locked_(sdMutex == nullptr || xSemaphoreTake(sdMutex, timeout) == pdTRUE) {}

    ~SdLock() {
        if (sdMutex != nullptr && locked_) {
            xSemaphoreGive(sdMutex);
        }
    }

    bool locked() const {
        return locked_;
    }

private:
    bool locked_;
};

uint16_t readLe16(const uint8_t* bytes) {
    return static_cast<uint16_t>(bytes[0]) | (static_cast<uint16_t>(bytes[1]) << 8);
}

uint32_t readLe32(const uint8_t* bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) |
           (static_cast<uint32_t>(bytes[3]) << 24);
}

bool readExact(File& file, void* dest, size_t bytes) {
    return file.read(static_cast<uint8_t*>(dest), bytes) == bytes;
}

bool parseWavHeader(File& file, WavInfo& info) {
    uint8_t header[12];
    if (!readExact(file, header, sizeof(header))) {
        return false;
    }
    if (memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "WAVE", 4) != 0) {
        return false;
    }

    bool sawFmt = false;
    while (file.available()) {
        uint8_t chunkHeader[8];
        if (!readExact(file, chunkHeader, sizeof(chunkHeader))) {
            return false;
        }

        const uint32_t chunkSize = readLe32(chunkHeader + 4);
        const uint32_t chunkDataOffset = file.position();

        if (memcmp(chunkHeader, "fmt ", 4) == 0) {
            uint8_t fmt[16];
            if (chunkSize < sizeof(fmt) || !readExact(file, fmt, sizeof(fmt))) {
                return false;
            }

            const uint16_t audioFormat = readLe16(fmt);
            info.channels = readLe16(fmt + 2);
            info.sampleRate = readLe32(fmt + 4);
            info.blockAlign = readLe16(fmt + 12);
            info.bitsPerSample = readLe16(fmt + 14);
            sawFmt = audioFormat == 1 &&
                     (info.channels == 1 || info.channels == 2) &&
                     (info.bitsPerSample == 8 || info.bitsPerSample == 16) &&
                     info.sampleRate > 0 &&
                     info.blockAlign > 0;
        } else if (memcmp(chunkHeader, "data", 4) == 0) {
            if (!sawFmt) {
                return false;
            }
            info.dataOffset = chunkDataOffset;
            info.dataSize = chunkSize;
            return true;
        }

        uint32_t nextChunkOffset = chunkDataOffset + chunkSize + (chunkSize & 1);
        if (!file.seek(nextChunkOffset)) {
            return false;
        }
    }

    return false;
}

const char* basenameOf(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

void setStatusText(const char* line1, const char* line2 = nullptr) {
    canvas.fillScreen(WHITE);
    canvas.setTextDatum(middle_center);
    canvas.setTextColor(BLACK);
    canvas.setFont(&fonts::Font4);
    canvas.drawString(line1, canvas.width() / 2, canvas.height() / 2 - 12);
    if (line2) {
        canvas.setFont(&fonts::Font2);
        canvas.drawString(line2, canvas.width() / 2, canvas.height() / 2 + 24);
    }
    canvas.pushSprite(0, 0);
}

uint8_t packedPixelAt(const uint8_t* packed, size_t pixelIndex) {
    const size_t bitIndex = pixelIndex * 3;
    const size_t byteIndex = bitIndex / 8;
    const uint8_t bitOffset = bitIndex % 8;
    uint16_t value = pgm_read_byte(packed + byteIndex) >> bitOffset;
    if (bitOffset > 5 && byteIndex + 1 < kViviSplashPackedSize) {
        value |= static_cast<uint16_t>(pgm_read_byte(packed + byteIndex + 1)) << (8 - bitOffset);
    }
    return value & 0x07;
}

void renderViviSplash() {
    M5.Display.setEpdMode(kAlbumEpdMode);
    for (int y = 0; y < kViviSplashHeight; ++y) {
        for (int x = 0; x < kViviSplashWidth; ++x) {
            const size_t pixelIndex = static_cast<size_t>(y) * kViviSplashWidth + x;
            const uint8_t paletteIndex = packedPixelAt(kViviSplashPacked, pixelIndex);
            const uint16_t color = pgm_read_word(kViviSplashPalette + paletteIndex);
            canvas.drawPixel(x, y, color);
        }
    }
    canvas.pushSprite(0, 0);
    Serial.println("Displayed embedded Vivi splash.");
}

void renderCurrentAlbum() {
    renderViviSplash();
}

bool mountSd(bool formatIfMountFailed) {
    const uint32_t speeds[] = {25000000, 10000000, 4000000};
    for (uint32_t speed : speeds) {
        SD.end();
        delay(20);
        SPI.begin(kSdSckPin, kSdMisoPin, kSdMosiPin, kSdCsPin);
        Serial.printf("Mounting SD at %u Hz%s...\n",
                      static_cast<unsigned>(speed),
                      formatIfMountFailed ? " with format-if-needed" : "");
        if (SD.begin(kSdCsPin, SPI, speed, "/sd", 5, formatIfMountFailed)) {
            Serial.printf("SD card mounted at %u Hz. Size: %llu bytes\n",
                          static_cast<unsigned>(speed),
                          static_cast<unsigned long long>(SD.cardSize()));
            return true;
        }
    }
    return false;
}

bool initPowerAndSd(bool formatIfMountFailed = false) {
    if (pm1.begin(&M5.In_I2C) != M5PM1_OK) {
        Serial.println("PM1 init failed.");
        setStatusText("PM1 init failed");
        return false;
    }

    pm1.setLdoEnable(true);
    pm1.pinMode(M5PM1_GPIO_NUM_0, OUTPUT);
    pm1.digitalWrite(M5PM1_GPIO_NUM_0, HIGH);  // PY_EPD_EN
    pm1.pinMode(M5PM1_GPIO_NUM_4, OUTPUT);
    pm1.digitalWrite(M5PM1_GPIO_NUM_4, HIGH);  // PY_SD_DET_EN
    pm1.pinMode(M5PM1_GPIO_NUM_3, OUTPUT);
    pm1.digitalWrite(M5PM1_GPIO_NUM_3, HIGH);  // PY_SD_PWR_EN
    pm1.pinMode(M5PM1_GPIO_NUM_1, INPUT_PULLUP);  // CARD_DEC

    delay(100);
    if (pm1.digitalRead(M5PM1_GPIO_NUM_1) != LOW) {
        Serial.println("SD card not inserted.");
        setStatusText("Card not inserted");
        return false;
    }

    if (!mountSd(formatIfMountFailed)) {
        Serial.println("SD card initialization failed.");
        setStatusText("SD init failed", "format FAT32 or use PAPERFORMAT");
        return false;
    }

    Serial.println("SD card initialized.");
    return true;
}

bool isSafeSdPath(const char* path) {
    if (!path || path[0] != '/' || strlen(path) >= kPathLen) {
        return false;
    }
    return strstr(path, "..") == nullptr;
}

bool mkdirParents(const char* path) {
    char partial[kPathLen];
    snprintf(partial, sizeof(partial), "%s", path);

    for (char* p = partial + 1; *p; ++p) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        if (strlen(partial) > 0 && !SD.exists(partial) && !SD.mkdir(partial)) {
            Serial.printf("PAPERERR mkdir %s\n", partial);
            *p = '/';
            return false;
        }
        *p = '/';
    }

    return true;
}

bool receiveSerialFile(const char* path, uint32_t size) {
    if (!sdReady) {
        Serial.println("PAPERERR sd-not-ready");
        return false;
    }
    if (!isSafeSdPath(path)) {
        Serial.printf("PAPERERR unsafe-path %s\n", path ? path : "(null)");
        return false;
    }
    if (!mkdirParents(path)) {
        return false;
    }

    stopPlayback();
    if (SD.exists(path) && !SD.remove(path)) {
        Serial.printf("PAPERERR remove %s\n", path);
        return false;
    }

    File output = SD.open(path, FILE_WRITE);
    if (!output) {
        Serial.printf("PAPERERR open %s\n", path);
        return false;
    }

    uint32_t remaining = size;
    uint32_t written = 0;
    const uint32_t start = millis();
    Serial.printf("PAPERREADY %s %u\n", path, static_cast<unsigned>(size));

    while (remaining > 0) {
        const size_t want = min(static_cast<size_t>(remaining), sizeof(serialBuffer));
        size_t got = 0;
        const uint32_t chunkStart = millis();
        while (got < want && millis() - chunkStart < 10000) {
            if (Serial.available() > 0) {
                const int value = Serial.read();
                if (value >= 0) {
                    serialBuffer[got++] = static_cast<uint8_t>(value);
                }
            } else {
                delay(1);
            }
        }

        if (got == 0) {
            output.close();
            Serial.printf("PAPERERR timeout %s %u\n", path, static_cast<unsigned>(written));
            return false;
        }

        const size_t justWritten = output.write(serialBuffer, got);
        written += justWritten;
        remaining -= got;
        if (justWritten != got) {
            output.close();
            Serial.printf("PAPERERR write %s %u\n", path, static_cast<unsigned>(written));
            return false;
        }
    }

    output.flush();
    output.close();
    Serial.printf("PAPEROK %s %u %u\n",
                  path,
                  static_cast<unsigned>(written),
                  static_cast<unsigned>(millis() - start));
    return true;
}

void handleSerialCommands() {
    if (!Serial.available()) {
        return;
    }

    char line[192];
    const size_t len = Serial.readBytesUntil('\n', line, sizeof(line) - 1);
    if (len == 0) {
        return;
    }
    line[len] = '\0';
    if (len > 0 && line[len - 1] == '\r') {
        line[len - 1] = '\0';
    }

    if (strcmp(line, "PAPERPING") == 0) {
        Serial.printf("PAPERPONG sd=%u albums=%u\n",
                      sdReady ? 1 : 0,
                      static_cast<unsigned>(albumCount));
        return;
    }

    if (strcmp(line, "PAPERSCAN") == 0) {
        if (sdReady) {
            scanAlbums();
            currentAlbum = 0;
            renderCurrentAlbum();
            Serial.printf("PAPEROK scan %u\n", static_cast<unsigned>(albumCount));
        } else {
            Serial.println("PAPERERR sd-not-ready");
        }
        return;
    }

    if (strcmp(line, "PAPERLIST") == 0) {
        if (sdReady) {
            for (size_t i = 0; i < albumCount; ++i) {
                Serial.printf("PAPERALBUM %u\t%s\t%s\n",
                              static_cast<unsigned>(i),
                              albums[i].name,
                              albums[i].wavPath);
            }
            Serial.printf("PAPEROK list %u\n", static_cast<unsigned>(albumCount));
        } else {
            Serial.println("PAPERERR sd-not-ready");
        }
        return;
    }

    if (strncmp(line, "PAPERSTAT ", 10) == 0) {
        const char* path = line + 10;
        if (!sdReady) {
            Serial.println("PAPERERR sd-not-ready");
            return;
        }
        if (!isSafeSdPath(path)) {
            Serial.printf("PAPERERR unsafe-path %s\n", path ? path : "(null)");
            return;
        }

        File file = SD.open(path, FILE_READ);
        if (!file) {
            Serial.printf("PAPERERR open %s\n", path);
            return;
        }
        Serial.printf("PAPERSTAT %s %u\n", path, static_cast<unsigned>(file.size()));
        file.close();
        return;
    }

    if (strncmp(line, "PAPERSELECT ", 12) == 0) {
        if (!sdReady) {
            Serial.println("PAPERERR sd-not-ready");
            return;
        }
        char* end = nullptr;
        const unsigned long index = strtoul(line + 12, &end, 10);
        if (end == line + 12 || index >= albumCount) {
            Serial.printf("PAPERERR select-range %u\n", static_cast<unsigned>(albumCount));
            return;
        }

        stopPlayback();
        currentAlbum = static_cast<size_t>(index);
        renderCurrentAlbum();
        Serial.printf("PAPEROK select %u %s\n",
                      static_cast<unsigned>(currentAlbum),
                      albums[currentAlbum].name);
        return;
    }

    if (strcmp(line, "PAPERFORMAT") == 0) {
        stopPlayback();
        Serial.println("PAPERREADY format");
        sdReady = initPowerAndSd(true);
        if (sdReady) {
            albumCount = 0;
            currentAlbum = 0;
            Serial.println("PAPEROK format");
        } else {
            Serial.println("PAPERERR format-failed");
        }
        return;
    }

    if (strncmp(line, "PAPERPUT ", 9) == 0) {
        char* path = line + 9;
        char* sizeText = strrchr(path, ' ');
        if (!sizeText) {
            Serial.println("PAPERERR usage PAPERPUT /path size");
            return;
        }

        *sizeText++ = '\0';
        const uint32_t size = strtoul(sizeText, nullptr, 10);
        if (!receiveSerialFile(path, size)) {
            return;
        }
        return;
    }

    Serial.printf("PAPERERR unknown %s\n", line);
}

void addAlbum(const char* name) {
    if (albumCount >= kMaxAlbums) {
        Serial.println("Album limit reached; skipping extra album.");
        return;
    }

    Album& album = albums[albumCount];
    snprintf(album.name, sizeof(album.name), "%s", name);
    snprintf(album.wavPath, sizeof(album.wavPath), "%s/%s/track.wav", kAlbumRoot, name);

    if (SD.exists(album.wavPath)) {
        char titlePath[kPathLen];
        snprintf(titlePath, sizeof(titlePath), "%s/%s/title.txt", kAlbumRoot, name);
        File titleFile = SD.open(titlePath, FILE_READ);
        if (titleFile) {
            const size_t len = titleFile.readBytesUntil('\n', album.name, sizeof(album.name) - 1);
            album.name[len] = '\0';
            titleFile.close();
            if (len == 0) {
                snprintf(album.name, sizeof(album.name), "%s", name);
            }
        }
        Serial.printf("Found album: %s\n", album.name);
        ++albumCount;
    } else {
        Serial.printf("Skipping %s; expected track.wav\n", name);
    }
}

void scanAlbums() {
    albumCount = 0;
    File root = SD.open(kAlbumRoot);
    if (!root || !root.isDirectory()) {
        Serial.printf("Album root missing: %s\n", kAlbumRoot);
        return;
    }

    while (true) {
        File entry = root.openNextFile();
        if (!entry) {
            break;
        }
        if (entry.isDirectory()) {
            addAlbum(basenameOf(entry.name()));
        }
        entry.close();
    }
    root.close();

    Serial.printf("Album scan complete: %u album(s)\n", static_cast<unsigned>(albumCount));
}

void stopPlayback() {
    if (!playbackRunning && playbackTask == nullptr && !M5.Speaker.isPlaying(kMusicChannel)) {
        return;
    }

    playbackStopRequested = true;
    M5.Speaker.stop(kMusicChannel);

    const uint32_t start = millis();
    while (playbackTask != nullptr && millis() - start < 1500) {
        delay(10);
    }

    playbackRunning = false;
    playbackPrimed = false;
    playbackStopRequested = false;
}

void playbackTaskMain(void* arg) {
    const size_t albumIndex = reinterpret_cast<size_t>(arg);
    File wavFile;
    WavInfo wav;
    {
        SdLock openLock;
        if (!openLock.locked()) {
            Serial.println("Timed out waiting for SD to open WAV.");
            playbackRunning = false;
            playbackPrimed = false;
            playbackTask = nullptr;
            vTaskDelete(nullptr);
            return;
        }

        wavFile = SD.open(albums[albumIndex].wavPath, FILE_READ);
        if (!wavFile) {
            Serial.printf("Failed to open WAV: %s\n", albums[albumIndex].wavPath);
            playbackRunning = false;
            playbackPrimed = false;
            playbackTask = nullptr;
            vTaskDelete(nullptr);
            return;
        }

        if (!parseWavHeader(wavFile, wav)) {
            Serial.printf("Unsupported WAV: %s\n", albums[albumIndex].wavPath);
            wavFile.close();
            playbackRunning = false;
            playbackPrimed = false;
            playbackTask = nullptr;
            vTaskDelete(nullptr);
            return;
        }
    }

    Serial.printf("Playing %s: %u Hz, %u-bit, %u ch, %u bytes\n",
                  albums[albumIndex].wavPath,
                  static_cast<unsigned>(wav.sampleRate),
                  static_cast<unsigned>(wav.bitsPerSample),
                  static_cast<unsigned>(wav.channels),
                  static_cast<unsigned>(wav.dataSize));

    size_t bufferIndex = 0;
    const bool stereo = wav.channels == 2;
    const bool is16Bit = wav.bitsPerSample == 16;
    const size_t maxAlignedRead = kAudioBufferBytes - (kAudioBufferBytes % wav.blockAlign);

    while (!playbackStopRequested) {
        {
            SdLock seekLock(pdMS_TO_TICKS(1500));
            if (!seekLock.locked() || !wavFile.seek(wav.dataOffset)) {
                Serial.printf("Failed to seek WAV data: %s\n", albums[albumIndex].wavPath);
                break;
            }
        }
        uint32_t remaining = wav.dataSize;

        while (!playbackStopRequested && remaining > 0) {
            size_t bytesToRead = remaining < maxAlignedRead ? remaining : maxAlignedRead;
            bytesToRead -= bytesToRead % wav.blockAlign;
            if (bytesToRead == 0) {
                break;
            }

            size_t bytesRead = 0;
            {
                SdLock readLock(pdMS_TO_TICKS(1500));
                if (!readLock.locked()) {
                    Serial.println("Timed out waiting for SD audio read.");
                    break;
                }
                bytesRead = wavFile.read(audioBuffers[bufferIndex], bytesToRead);
            }
            if (bytesRead == 0) {
                break;
            }

            const size_t elements = is16Bit ? bytesRead / sizeof(int16_t) : bytesRead;
            bool queued = false;
            if (is16Bit) {
                queued = M5.Speaker.playRaw(reinterpret_cast<int16_t*>(audioBuffers[bufferIndex]),
                                            elements,
                                            wav.sampleRate,
                                            stereo,
                                            1,
                                            kMusicChannel,
                                            false);
            } else {
                queued = M5.Speaker.playRaw(audioBuffers[bufferIndex],
                                            elements,
                                            wav.sampleRate,
                                            stereo,
                                            1,
                                            kMusicChannel,
                                            false);
            }

            if (!queued) {
                Serial.println("Speaker queue rejected audio buffer.");
                playbackStopRequested = true;
                break;
            }

            playbackPrimed = true;
            remaining -= bytesRead;
            bufferIndex = (bufferIndex + 1) % (sizeof(audioBuffers) / sizeof(audioBuffers[0]));
        }

        if (!playbackStopRequested && remaining == 0) {
            Serial.println("Playback loop restarting.");
        }
    }

    {
        SdLock closeLock(pdMS_TO_TICKS(1500));
        wavFile.close();
    }
    while (!playbackStopRequested && M5.Speaker.isPlaying(kMusicChannel)) {
        delay(20);
    }
    M5.Speaker.stop(kMusicChannel);

    const bool stopped = playbackStopRequested;
    Serial.println(stopped ? "Playback stopped." : "Playback ended.");
    playbackRunning = false;
    playbackPrimed = false;
    playbackTask = nullptr;
    playbackStopRequested = false;
    vTaskDelete(nullptr);
}

bool startPlayback(bool waitForPrime) {
    if (albumCount == 0) {
        return false;
    }
    if (playbackRunning || playbackTask != nullptr || M5.Speaker.isPlaying(kMusicChannel)) {
        return false;
    }

    playbackStopRequested = false;
    playbackPrimed = false;
    playbackRunning = true;
    const BaseType_t created = xTaskCreatePinnedToCore(playbackTaskMain,
                                                       "sd_wav_playback",
                                                       8192,
                                                       reinterpret_cast<void*>(currentAlbum),
                                                       2,
                                                       &playbackTask,
                                                       1);
    if (created != pdPASS) {
        playbackRunning = false;
        playbackPrimed = false;
        playbackTask = nullptr;
        Serial.println("Failed to create playback task.");
        return false;
    }

    if (waitForPrime) {
        const uint32_t start = millis();
        while (playbackRunning &&
               playbackTask != nullptr &&
               !playbackPrimed &&
               millis() - start < kPlaybackPrimeTimeoutMs) {
            delay(5);
        }
    }

    return playbackRunning || playbackPrimed || M5.Speaker.isPlaying(kMusicChannel);
}

void togglePlayback() {
    if (albumCount == 0) {
        return;
    }

    if (playbackRunning || playbackTask != nullptr || M5.Speaker.isPlaying(kMusicChannel)) {
        stopPlayback();
        Serial.println("Playback toggled off.");
        return;
    }

    if (startPlayback(false)) {
        Serial.println("Playback toggled on.");
    }
}

void selectAlbum(int delta) {
    if (albumCount == 0) {
        return;
    }

    stopPlayback();
    const int count = static_cast<int>(albumCount);
    currentAlbum = static_cast<size_t>((static_cast<int>(currentAlbum) + delta + count) % count);
    Serial.printf("Selected album %u/%u: %s\n",
                  static_cast<unsigned>(currentAlbum + 1),
                  static_cast<unsigned>(albumCount),
                  albums[currentAlbum].name);
    if (startPlayback(true)) {
        Serial.println("Album switch playback started.");
    }
}

void handleButtons() {
    if (M5.BtnB.wasPressed()) {  // GPIO 9, upper side button.
        selectAlbum(-1);
    }
    if (M5.BtnA.wasPressed()) {  // GPIO 10, lower side button.
        selectAlbum(1);
    }
    if (M5.BtnC.wasPressed()) {  // GPIO 1, top button.
        togglePlayback();
    }
}
}  // namespace

void setup() {
    Serial.begin(115200);
    Serial.setRxBufferSize(32768);
    delay(200);

    auto cfg = M5.config();
    cfg.clear_display = false;
    M5.begin(cfg);
    M5.Speaker.setVolume(kSpeakerVolume);
    sdMutex = xSemaphoreCreateMutex();

    M5.Display.setEpdMode(kAlbumEpdMode);
    M5.Display.setRotation(0);
    canvas.createSprite(M5.Display.width(), M5.Display.height());

    Serial.println();
    Serial.println("PaperColor SD album player starting.");
    Serial.printf("Display: %d x %d\n", M5.Display.width(), M5.Display.height());

    sdReady = initPowerAndSd();
    if (!sdReady) {
        return;
    }

    scanAlbums();
    renderCurrentAlbum();
    Serial.println("GPIO 9 cycles up, GPIO 10 cycles down, GPIO 1 toggles playback.");
}

void loop() {
    M5.update();
    handleButtons();
    handleSerialCommands();
    delay(50);
}
