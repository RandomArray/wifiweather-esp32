#include "display.h"
#include "solar_cache.h"
#include "clock.h"
#include "condition_icon.h"
#include "version.h"
#include "gif_decoder.h"

#include <Adafruit_ILI9341.h>
#include <Adafruit_ST7789.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <SPI.h>
#include <TJpg_Decoder.h>
#include <mbedtls/base64.h>
#include <cmath>
#include <new>

namespace {
constexpr int Clock = 14;
constexpr int Miso = 12;
constexpr int Mosi = 13;
constexpr int ChipSelect = 15;
constexpr int DataCommand = 2;
constexpr int Backlight = 21;
constexpr int ScreenWidth = 320;
constexpr int BacklightChannel = 0;
constexpr const char *PageLabels[] = {"Now", "History", "Moon", "Solar", "Satellite", "Radar", "Settings", "About"};
constexpr const char *PageDescriptions[] = {"Weather now", "24-hour graphs", "Lunar details", "Sun & Kp", "Local clouds",
                                            "Rain & storms", "Network & UI", "Device info"};
static_assert(sizeof(PageLabels) / sizeof(PageLabels[0]) == PageCount, "menu labels");
static_assert(sizeof(PageDescriptions) / sizeof(PageDescriptions[0]) == PageCount, "menu descriptions");
constexpr int MenuTileLeft = 12;
constexpr int MenuTileTop = 126;
constexpr int MenuTileWidth = 96;
constexpr int MenuTileHeight = 32;
constexpr int MenuTileStrideX = 100;
constexpr int MenuTileStrideY = 34;
constexpr int SolarImageX = SolarImageLeft;
constexpr int SolarImageY = SolarImageTop;
constexpr int SolarImageSize = SolarImageSide;
constexpr int SolarSourceSize = 256;
constexpr const char *ThemeNames[] = {"Ocean", "Slate", "Forest", "Paper"};
Appearance palette{};

SPIClass lcdSpi(HSPI);
Adafruit_ILI9341 ili9341(&lcdSpi, DataCommand, ChipSelect, -1);
Adafruit_ST7789 st7789(&lcdSpi, ChipSelect, DataCommand, -1);
Adafruit_SPITFT *lcd = &ili9341;
int screenshotRow = -1;

void setReadRange(uint8_t command, uint16_t first, uint16_t last) {
    uint8_t bounds[] = {uint8_t(first >> 8), uint8_t(first), uint8_t(last >> 8), uint8_t(last)};
    ili9341.sendCommand(command, bounds, sizeof(bounds));
}

void readPixelRow(uint8_t *rgb, int row) {
    setReadRange(ILI9341_PASET, row, row);
    lcdSpi.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
    digitalWrite(ChipSelect, LOW);
    digitalWrite(DataCommand, LOW);
    lcdSpi.transfer(ILI9341_RAMRD);
    digitalWrite(DataCommand, HIGH);
    lcdSpi.transfer(0);  // The controller returns one dummy byte before RGB666 data.
    lcdSpi.transferBytes(nullptr, rgb, ScreenWidth * 3);
    digitalWrite(ChipSelect, HIGH);
    lcdSpi.endTransaction();
}

bool clockBit() {
    delayMicroseconds(2);
    digitalWrite(Clock, HIGH);
    delayMicroseconds(2);
    bool bit = digitalRead(Miso);
    digitalWrite(Clock, LOW);
    return bit;
}

void writeByte(uint8_t byte, bool data) {
    digitalWrite(DataCommand, data);
    for (int bit = 7; bit >= 0; --bit) {
        digitalWrite(Mosi, (byte >> bit) & 1);
        clockBit();
    }
}

uint8_t readByte() {
    uint8_t value = 0;
    for (int bit = 0; bit < 8; ++bit) {
        value = (value << 1) | clockBit();
    }
    return value;
}

uint8_t readIlitekIndex(uint8_t index) {
    digitalWrite(ChipSelect, LOW);
    writeByte(0xD9, false);
    writeByte(0x10 + index, true);
    digitalWrite(ChipSelect, HIGH);
    digitalWrite(ChipSelect, LOW);
    writeByte(0xD3, false);
    digitalWrite(DataCommand, HIGH);
    uint8_t value = readByte();
    digitalWrite(ChipSelect, HIGH);
    return value;
}

uint32_t readPanelId() {
    digitalWrite(ChipSelect, LOW);
    writeByte(0x04, false);
    digitalWrite(DataCommand, HIGH);
    clockBit();
    uint32_t value = 0;
    for (int byte = 0; byte < 3; ++byte) {
        value = (value << 8) | readByte();
    }
    digitalWrite(ChipSelect, HIGH);
    return value;
}

bool detectSitronix() {
    pinMode(ChipSelect, OUTPUT);
    digitalWrite(ChipSelect, HIGH);
    pinMode(DataCommand, OUTPUT);
    pinMode(Clock, OUTPUT);
    digitalWrite(Clock, LOW);
    pinMode(Mosi, OUTPUT);
    delay(120);
    auto readIlitek = []() -> uint16_t {
        uint8_t high = readIlitekIndex(2);
        return (high << 8) | readIlitekIndex(3);
    };
    pinMode(Miso, INPUT_PULLUP);
    uint16_t iliUp = readIlitek();
    uint32_t idUp = readPanelId();
    pinMode(Miso, INPUT_PULLDOWN);
    uint16_t iliDown = readIlitek();
    uint32_t idDown = readPanelId();
    Serial.printf("LCD ID %06lX/%06lX; ILI %04X/%04X\n", idUp, idDown, iliUp, iliDown);
    if (iliUp == 0x9341 && iliDown == 0x9341) {
        return false;
    }
    return idUp == idDown && (idUp == 0x8181B3 || idUp == 0x858552);
}

void label(int x, int y, const char *text, uint16_t color, uint8_t scale = 1) {
    lcd->setFont();
    lcd->setTextSize(scale);
    lcd->setTextColor(color);
    lcd->setCursor(x, y);
    lcd->print(text);
}

uint16_t mix(uint16_t base, uint16_t other, unsigned amount) {
    unsigned red = ((base >> 11) * (100 - amount) + (other >> 11) * amount) / 100;
    unsigned green = (((base >> 5) & 63) * (100 - amount) + ((other >> 5) & 63) * amount) / 100;
    unsigned blue = ((base & 31) * (100 - amount) + (other & 31) * amount) / 100;
    return (red << 11) | (green << 5) | blue;
}

uint16_t cardColor() { return mix(palette.background, palette.text, 9); }
uint16_t mutedColor() { return mix(palette.background, palette.text, 70); }

void centerLabel(int x, int y, const char *text, uint16_t color) {
    label(x - 3 * strlen(text), y, text, color);
}

void tile(int x, int y, const char *title, const char *value) {
    lcd->fillRoundRect(x, y, 144, 36, 5, cardColor());
    label(x + 8, y + 5, title, mutedColor());
    label(x + 8, y + 16, value, palette.text, strlen(value) <= 10 ? 2 : 1);
}

void drawPhaseDisc(int x, int y, int radius, double phase) {
    constexpr double Tau = 6.283185307179586;
    double boundary = cos(Tau * phase);
    lcd->fillCircle(x, y, radius, cardColor());
    for (int row = -radius; row <= radius; ++row) {
        int edge = sqrt(radius * radius - row * row);
        int terminator = lround(edge * boundary);
        if (phase < 0.5 && edge > terminator) {
            lcd->drawFastHLine(x + terminator, y + row, edge - terminator, palette.accent);
        } else if (phase >= 0.5 && edge > terminator) {
            lcd->drawFastHLine(x - edge, y + row, edge - terminator, palette.accent);
        }
    }
    lcd->drawCircle(x, y, radius, mutedColor());
}

void drawMoonPage(time_t now) {
    label(12, 47, "Moon", palette.text, 2);
    if (now < EarliestValidTime) {
        label(12, 91, "Waiting for the clock", mutedColor());
        return;
    }

    constexpr double Tau = 6.283185307179586;
    const double phase = moonPhase(now);
    drawPhaseDisc(72, 120, 41, phase);
    label(138, 79, moonPhaseName(phase), palette.accent);
    char illuminated[16];
    snprintf(illuminated, sizeof(illuminated), "%ld%% lit", lround(50 * (1 - cos(Tau * phase))));
    label(138, 95, illuminated, palette.text, 2);
    char age[24];
    snprintf(age, sizeof(age), "Age %.1f days", phase * SynodicDays);
    label(138, 123, age, mutedColor());
    label(138, 140, phase < 0.5 ? "Waxing" : "Waning", mutedColor());

    char nextNew[16], nextFull[16];
    formatLocalTime(nextNew, sizeof(nextNew), nextMoonPhase(now, phase, 0), "%m/%d/%Y");
    formatLocalTime(nextFull, sizeof(nextFull), nextMoonPhase(now, phase, 0.5), "%m/%d/%Y");
    tile(12, 173, "NEXT NEW MOON", nextNew);
    tile(164, 173, "NEXT FULL MOON", nextFull);
    label(12, 216, "Estimated dates in your local time zone", mutedColor());
}

void drawNow(const DisplayState &state) {
    if (!state.weather) {
        label(12, 65, "Waiting for weather", palette.text);
        label(12, 196, state.status, palette.accent);
        return;
    }
    const Weather &weather = *state.weather;
    drawConditionIcon(*lcd, weather.conditions, 258, 79, mutedColor(), palette.accent);
    char mainTemp[22];
    snprintf(mainTemp, sizeof(mainTemp), "%s", weather.temperature);
    if (char *separator = strstr(mainTemp, " (")) *separator = '\0';
    lcd->setFont(&FreeSansBold24pt7b);
    lcd->setTextSize(1);
    lcd->setTextColor(palette.text);
    lcd->setCursor(12, 76);
    lcd->print(mainTemp);

    char conditions[32];
    snprintf(conditions, sizeof(conditions), "%.29s%s", weather.conditions, strlen(weather.conditions) > 29 ? ".." : "");
    label(12, 90, conditions, palette.accent, strlen(conditions) <= 16 ? 2 : 1);
    tile(12, 113, "HUMIDITY", weather.humidity);
    tile(164, 113, "DEW POINT", weather.dewpoint);
    char wind[24];
    snprintf(wind, sizeof(wind), "%s %s", weather.windDirection, weather.windSpeed);
    tile(12, 155, "WIND", strcmp(weather.windDirection, "Calm") == 0 ? "Calm" : wind);
    tile(164, 155, "VISIBILITY", weather.visibility);

    char when[48];
    formatLocalTime(when, sizeof(when), weather.sample.observed, "Observed %m/%d/%Y %I:%M %p %Z");
    label(12, 201, when, mutedColor());
    label(12, 214, state.status, palette.accent);
}

void drawGraph(const WeatherHistory &history, time_t now, int top, bool humidity) {
    constexpr int Left = 47, Right = 305, Height = 56;
    const time_t start = now - HistorySeconds;
    int low = INT16_MAX, high = INT16_MIN;
    for (const auto &sample : history.samples) {
        int value = humidity ? sample.humidity : sample.temperature;
        if (sample.observed && sample.observed >= start && sample.observed <= now && value != MissingReading) {
            low = min(low, value);
            high = max(high, value);
        }
    }
    label(12, top - 14, humidity ? "HUMIDITY (%)" : "TEMPERATURE (F)", palette.text);
    lcd->fillRect(Left, top, Right - Left + 1, Height + 1, cardColor());
    if (high < low) {
        label(Left + 10, top + 19, "Waiting for NOAA readings", mutedColor());
        return;
    }
    if (high == low) {
        low = humidity ? max(0, low - 10) : low - 10;
        high = humidity ? min(1000, high + 10) : high + 10;
    }
    char limit[13];
    snprintf(limit, sizeof(limit), "%.1f", high / 10.0);
    label(12, top, limit, mutedColor());
    snprintf(limit, sizeof(limit), "%.1f", low / 10.0);
    label(12, top + Height - 7, limit, mutedColor());
    lcd->drawFastHLine(Left, top + Height / 2, Right - Left + 1, mix(palette.background, palette.text, 20));
    lcd->drawFastVLine((Left + Right) / 2, top, Height + 1, mix(palette.background, palette.text, 20));

    int previousX = 0, previousY = 0;
    time_t previous = 0;
    for (time_t bucket = start / HistoryInterval; bucket <= now / HistoryInterval; ++bucket) {
        const auto &sample = history.samples[bucket % HistorySlots];
        int value = humidity ? sample.humidity : sample.temperature;
        if (sample.observed < start || sample.observed > now || sample.observed / HistoryInterval != bucket || value == MissingReading) continue;
        int x = map(sample.observed, start, now, Left, Right);
        int y = map(value, low, high, top + Height, top);
        if (previous && sample.observed - previous <= 3 * 3600) lcd->drawLine(previousX, previousY, x, y, palette.accent);
        lcd->fillCircle(x, y, 2, palette.accent);
        previousX = x;
        previousY = y;
        previous = sample.observed;
    }
}

void drawHistory(const DisplayState &state) {
    if (state.now < EarliestValidTime) {
        label(12, 56, "Waiting for the clock", palette.text);
        return;
    }
    drawGraph(state.history, state.now, 55, false);
    drawGraph(state.history, state.now, 143, true);
    label(47, 208, "24h ago", mutedColor());
    centerLabel(176, 208, "12h ago", mutedColor());
    label(287, 208, "Now", mutedColor());
}

void drawSettings(const DisplayState &state) {
    label(12, 59, state.setup.notice ? state.setup.notice : "Theme, brightness, and manual refresh", mutedColor());
    label(12, ThemesTop - 10, "COLORS", mutedColor());
    for (unsigned i = 0; i < ThemeCount; ++i) {
        const int x = 12 + 76 * i;
        const auto preview = theme(i, palette.brightness);
        lcd->fillRoundRect(x, ThemesTop, 68, 32, 4, preview.background);
        lcd->drawRoundRect(x, ThemesTop, 68, 32, 4, preview.accent);
        centerLabel(x + 34, ThemesTop + 12, ThemeNames[i], preview.text);
    }
    const auto brightness = state.appearance.brightness;
    char percent[12];
    snprintf(percent, sizeof(percent), "%u%%", (brightness * 100 + 127) / 255);
    label(12, BrightnessTop - 10, "BACKLIGHT", mutedColor());
    lcd->fillRoundRect(12, BrightnessTop, 144, 28, 4, cardColor());
    centerLabel(84, BrightnessTop + 10, "- Dim", palette.text);
    lcd->fillRoundRect(164, BrightnessTop, 144, 28, 4, cardColor());
    centerLabel(236, BrightnessTop + 10, "+ Brighten", palette.text);
    label(276, BrightnessTop - 10, percent, mutedColor());
    lcd->fillRoundRect(12, RefreshTop, 296, 26, 4, cardColor());
    centerLabel(160, RefreshTop + 9, "Refresh weather", palette.accent);
    lcd->fillRoundRect(12, SlideshowLinkTop, 296, 24, 4, cardColor());
    centerLabel(160, SlideshowLinkTop + 8, "Slideshow  >", palette.accent);
}

void drawSlideshow(const DisplayState &state) {
    label(12, 59, state.setup.notice ? state.setup.notice : "Your own little observatory.", mutedColor());
    lcd->fillRoundRect(12, SlideshowToggleTop, 296, 36, 5, cardColor());
    label(24, SlideshowToggleTop + 10, "AUTO CYCLE", palette.text, 2);
    label(260, SlideshowToggleTop + 13, state.slideshow.enabled ? "ON" : "OFF", palette.accent);
    label(12, 108, "SECONDS PER SCREEN", mutedColor());
    lcd->fillRoundRect(12, SlideshowIntervalTop, 68, 34, 5, cardColor());
    centerLabel(46, SlideshowIntervalTop + 13, "- 5", palette.accent);
    lcd->fillRoundRect(240, SlideshowIntervalTop, 68, 34, 5, cardColor());
    centerLabel(274, SlideshowIntervalTop + 13, "+ 5", palette.accent);
    char seconds[12];
    snprintf(seconds, sizeof(seconds), "%u sec", state.slideshow.seconds);
    label(160 - 6 * strlen(seconds), SlideshowIntervalTop + 10, seconds, palette.text, 2);
    unsigned selected = 0;
    for (unsigned i = 0; i < SlideCount; ++i) selected += bool(state.slideshow.screens & (1U << i));
    char choices[24];
    snprintf(choices, sizeof(choices), "Screens %u/%u  >", selected, SlideCount);
    lcd->fillRoundRect(12, SlideshowScreensTop, SlideshowBarLeft - 20, 26, 4, cardColor());
    centerLabel((12 + SlideshowBarLeft - 8) / 2, SlideshowScreensTop + 9, choices, palette.accent);
    lcd->fillRoundRect(SlideshowBarLeft, SlideshowScreensTop, 308 - SlideshowBarLeft, 26, 4, cardColor());
    centerLabel((SlideshowBarLeft + 308) / 2, SlideshowScreensTop + 9,
                state.slideshow.bar ? "Timer bar ON" : "Timer bar OFF",
                state.slideshow.bar ? palette.accent : mutedColor());
    lcd->fillRoundRect(12, SlideshowStartTop, 296, 34, 5, cardColor());
    centerLabel(160, SlideshowStartTop + 13, "Start tour  >", palette.accent);
}

void drawSlideChoices(const DisplayState &state) {
    label(12, 59, state.setup.notice ? state.setup.notice : "Tap to include or skip. Keep at least one.", mutedColor());
    for (unsigned row = 0; row < 4 && row + state.setup.offset < SlideCount; ++row) {
        unsigned index = row + state.setup.offset;
        int y = 69 + row * 32;
        bool selected = state.slideshow.screens & (1U << index);
        lcd->fillRoundRect(12, y, 296, 29, 4, cardColor());
        label(22, y + 7, selected ? "[x]" : "[ ]", selected ? palette.accent : mutedColor(), 2);
        label(68, y + 10, SlideViews[index].name, palette.text);
    }
    if (state.setup.offset) {
        lcd->fillRoundRect(12, 199, 62, 24, 4, cardColor());
        centerLabel(43, 207, "< Prev", palette.accent);
    }
    if (state.setup.offset + 4 < SlideCount) {
        lcd->fillRoundRect(79, 199, 71, 24, 4, cardColor());
        centerLabel(114, 207, "Next >", palette.accent);
    }
}
ImageLayout jpegLayout{};
int jpegSize = 0;

bool imagePixels(int16_t x, int16_t y, uint16_t width, uint16_t height, uint16_t *pixels) {
    ImageLayout paint{};
    uint16_t block[24 * 24];
    if (!scaleImageBlock(jpegLayout, jpegSize, {x, y, width, height}, pixels, block, 576, paint)) {
        Serial.println("JPEG image block scaling failed");
        return false;
    }
    if (paint.width && paint.height) lcd->drawRGBBitmap(paint.x, paint.y, block, paint.width, paint.height);
    return true;
}

void drawSolar(const DisplayState &state) {
    const SolarFrame &frame = state.solar;
    const bool ready = frame.jpeg && frame.band == state.solarBand;
    if (state.solarFull) {
        // Full screen: the 256 px source shrinks slightly to 240 px so the whole disc stays visible.
        lcd->fillScreen(0);
        if (ready) {
            jpegLayout = {40, 0, 240, 240};
            jpegSize = SolarSourceSize;
            if (TJpgDec.drawJpg(0, 0, frame.jpeg, frame.size) != JDR_OK) label(100, 115, "Image decode failed", 0xffff);
        } else {
            label(90, 115, state.solarStatus ? state.solarStatus : "Loading image...", 0xffff);
        }
        char text[26];
        snprintf(text, sizeof(text), "SDO %s", solarBandName(state.solarBand));
        label(3, 3, text, 0xffff);
        label(3, 14, solarBandDetail(state.solarBand), 0xbdf7);
        snprintf(text, sizeof(text), "Kp %.2f", frame.kp);
        if (frame.kpTime) label(317 - 6 * strlen(text), 3, text, 0xffff);
        label(317 - 6 * 9, 14, "tap: back", 0xbdf7);
        if (ready) {
            formatLocalTime(text, sizeof(text), frame.fetched, "%I:%M %p");
            label(317 - 6 * strlen(text), 229, text, 0xbdf7);
        }
        return;
    }
    lcd->fillRect(SolarImageX, SolarImageY, SolarImageSize, SolarImageSize, 0);
    if (ready) {
        jpegLayout = {SolarImageX, SolarImageY, SolarImageSize, SolarImageSize};
        jpegSize = SolarSourceSize;
        uint16_t width = 0, height = 0;
        TJpgDec.getJpgSize(&width, &height, frame.jpeg, frame.size);
        if (width != SolarSourceSize || height != SolarSourceSize ||
            TJpgDec.drawJpg(0, 0, frame.jpeg, frame.size) != JDR_OK) {
            label(20, 103, "Image decode failed", 0xffff);
        }
    } else {
        const char *status = state.solarStatus ? state.solarStatus : "Loading image...";
        label(18, 103, status, 0xffff);
    }
    label(174, 42, "NASA SDO", palette.accent);
    label(174, 56, solarBandDetail(state.solarBand), palette.text);
    if (frame.jpeg && frame.band == state.solarBand) {
        char age[25];
        formatLocalTime(age, sizeof(age), frame.fetched, "Fetched %I:%M %p");
        label(174, 68, age, mutedColor());
    }
    label(174, 87, "NOAA SWPC", palette.accent);
    char reading[26];
    snprintf(reading, sizeof(reading), "Est. Kp %.2f", frame.kp);
    label(174, 101, frame.kpTime ? reading : "Est. Kp unavailable", palette.text);
    if (frame.kpTime) {
        formatLocalTime(reading, sizeof(reading), frame.kpTime, "%m/%d/%Y %I:%M %p");
        label(174, 113, reading, mutedColor());
    }
    snprintf(reading, sizeof(reading), "Latest flare %s", frame.flare);
    label(174, 132, frame.flare[0] ? reading : "Flare unavailable", palette.text);
    if (frame.flare[0]) {
        formatLocalTime(reading, sizeof(reading), frame.flareTime, "%m/%d/%Y %I:%M %p");
        label(174, 144, reading, mutedColor());
    }
    label(174, 172, state.solarStatus ? state.solarStatus : "Cached / 15m refresh", mutedColor());
    label(174, 184, "Tap sun to enlarge", mutedColor());
    for (unsigned i = 0; i < SolarBandCount; ++i) {
        int x = 12 + i * 76;
        const bool selected = i == state.solarBand;
        lcd->fillRoundRect(x, SolarFiltersTop, 68, 22, 4,
                           selected ? mix(cardColor(), palette.accent, 24) : cardColor());
        centerLabel(x + 34, SolarFiltersTop + 7, solarBandName(i), selected ? palette.accent : palette.text);
    }
}

void drawSatellite(const DisplayState &state) {
    const auto &frame = state.satellite;
    lcd->fillScreen(0);
    if (frame.size && frame.region >= 0 && frame.region < int(SatelliteRegionCount)) {
        jpegLayout = imageLayout(frame.pixels, frame.pixels, state.satelliteFit);
        jpegSize = frame.pixels;
        File file = openSatelliteImage(frame);
        if (!file || TJpgDec.drawFsJpg(0, 0, file) != JDR_OK) {
            label(50, 110, "Satellite cache/decode failed", 0xffff);
        }
        const auto &region = SatelliteRegions[frame.region];
        char title[55], timestamp[64], fetched[16];
        snprintf(title, sizeof(title), "NOAA GOES-%u / %s", region.goes, region.name);
        lcd->fillRect(0, 0, 320, 12, 0);
        label(4, 2, title, 0xffff);
        formatLocalTime(fetched, sizeof(fetched), frame.fetched, "%I:%M%p");
        if (strlen(frame.imageTime) >= 25) {
            snprintf(timestamp, sizeof(timestamp), "File %.2s%.3s %.5sZ / fetched %s / tap:%s",
                     frame.imageTime + 5, frame.imageTime + 8, frame.imageTime + 17, fetched,
                     state.satelliteFit ? "fill" : "fit");
        } else {
            snprintf(timestamp, sizeof(timestamp), "Fetched %s / tap to %s", fetched, state.satelliteFit ? "fill" : "fit");
        }
        lcd->fillRect(0, 213, 320, 12, 0);
        label(4, 215, timestamp, 0xffff);
        if (state.satelliteStatus) {
            lcd->fillRect(0, 201, 320, 12, 0);
            label(4, 203, state.satelliteStatus, 0xffff);
        }
    } else {
        label(20, 90, "NOAA regional satellite", 0xffff, 2);
        label(20, 119, state.satelliteStatus ? state.satelliteStatus : "Loading image...", 0xffff);
        label(20, 138, "Uses the weather station's location", 0xffff);
    }
}

struct FileGif : GifSource {
    File &file;
    explicit FileGif(File &value) : file(value) {}
    int read(uint8_t *data, size_t size) override { return int(file.read(data, size)); }
};

struct RadarPaint {
    RadarView view;
    uint16_t line[320];
};

void paintRadarRow(void *context, const GifInfo &info, unsigned y, const uint8_t *indices) {
    auto &paint = *static_cast<RadarPaint *>(context);
    int line = radarRow(paint.view, y, indices, info, paint.line);
    if (line >= 0) lcd->drawRGBBitmap(paint.view.x, line, paint.line, paint.view.width, 1);
}

void drawRadar(const DisplayState &state) {
    const auto &frame = state.radar;
    lcd->fillScreen(0);
    if (!frame.size) {
        label(20, 90, "NWS rain radar", 0xffff, 2);
        label(20, 119, state.radarStatus ? state.radarStatus : "Loading radar...", 0xffff);
        label(20, 138, "Nearest NEXRAD to the weather station", 0xffff);
        return;
    }
    File file = openRadarImage(frame);
    auto *paint = new (std::nothrow) RadarPaint{radarView(frame.width, frame.height, state.radarZoom), {}};
    GifStatus result = GifStatus::Io;
    if (file && paint) {
        FileGif source(file);
        result = decodeGif(source, paintRadarRow, paint);
    } else if (!paint) {
        result = GifStatus::Memory;
    }
    delete paint;
    if (result != GifStatus::Ok) {
        Serial.printf("Radar decode failed (%d)\n", int(result));
        lcd->fillRect(40, 108, 240, 22, 0);
        label(50, 115, "Radar cache/decode failed", 0xffff);
    }
    char title[48], timestamp[64], fetched[16];
    snprintf(title, sizeof(title), "NWS radar %s / tap: %s", frame.site, state.radarZoom ? "wide" : "zoom");
    lcd->fillRect(0, 0, 320, 12, 0);
    label(4, 2, title, 0xffff);
    formatLocalTime(fetched, sizeof(fetched), frame.fetched, "%I:%M%p");
    if (strlen(frame.imageTime) >= 25) {
        snprintf(timestamp, sizeof(timestamp), "Sweep %.2s%.3s %.5sZ / fetched %s",
                 frame.imageTime + 5, frame.imageTime + 8, frame.imageTime + 17, fetched);
    } else {
        snprintf(timestamp, sizeof(timestamp), "Fetched %s", fetched);
    }
    lcd->fillRect(0, 213, 320, 12, 0);
    label(4, 215, timestamp, 0xffff);
    if (state.radarStatus) {
        lcd->fillRect(0, 201, 320, 12, 0);
        label(4, 203, state.radarStatus, 0xffff);
    }
}

void drawAbout(const DisplayState &state) {
    label(12, 48, "WiFiWeather", palette.text, 2);
    char version[24];
    snprintf(version, sizeof(version), "Firmware v%s", FirmwareVersion);
    label(12, 71, version, palette.accent);
    label(12, 92, "ESP32-32E / 320 x 240 resistive touchscreen", palette.text);
    label(12, 105, lcd == &ili9341 ? "ILI9341 LCD" : "ST7789 LCD", mutedColor());
    char station[40];
    snprintf(station, sizeof(station), "NOAA station: %s", state.station);
    label(12, 125, station, palette.text);
    label(12, 143, state.timezone, mutedColor());
    label(12, 162, state.status, palette.accent);
    label(12, 184, "github.com/RandomArray/wifiweather-esp32", mutedColor());
    label(12, 208, "Swipe for pages or pull up for the menu", mutedColor());
}

void drawMenu(Page selected) {
    const uint16_t surface = mix(palette.background, palette.text, 12);
    lcd->fillRoundRect(0, MenuTop, ScreenWidth, 240 - MenuTop, 12, surface);
    lcd->fillRect(0, MenuTop + 17, ScreenWidth, 240 - MenuTop - 17, surface);
    lcd->fillRoundRect(142, MenuTop + 6, 36, 3, 1, mutedColor());
    label(12, MenuTop + 12, "Pages", palette.text, 2);
    lcd->fillRoundRect(272, MenuTop + 10, 36, 22, 5, cardColor());
    centerLabel(290, MenuTop + 17, "X", palette.text);
    for (int index = 0; index < PageCount; ++index) {
        const int x = MenuTileLeft + (index % 3) * MenuTileStrideX;
        const int y = MenuTileTop + (index / 3) * MenuTileStrideY;
        bool active = index == static_cast<int>(selected);
        lcd->fillRoundRect(x, y, MenuTileWidth, MenuTileHeight, 6,
                           active ? mix(surface, palette.accent, 24) : mix(surface, palette.text, 8));
        if (active) lcd->drawRoundRect(x, y, MenuTileWidth, MenuTileHeight, 6, palette.accent);
        lcd->setFont(&FreeSansBold9pt7b);
        lcd->setTextSize(1);
        lcd->setTextColor(palette.text);
        lcd->setCursor(x + 8, y + 15);
        lcd->print(PageLabels[index]);
        label(x + 8, y + 21, PageDescriptions[index], active ? palette.text : mutedColor());
    }
}
}

bool pageAtMenuPosition(int x, int y, Page &page) {
    int col = (x - MenuTileLeft) / MenuTileStrideX;
    int row = (y - MenuTileTop) / MenuTileStrideY;
    int index = row * 3 + col;
    if (x < MenuTileLeft || y < MenuTileTop || col >= 3 || index >= PageCount ||
        (x - MenuTileLeft) % MenuTileStrideX >= MenuTileWidth ||
        (y - MenuTileTop) % MenuTileStrideY >= MenuTileHeight) return false;
    page = static_cast<Page>(index);
    return true;
}

Appearance theme(unsigned index, uint8_t brightness) {
    constexpr uint16_t presets[][3] = {{0x090D, 0xEF7F, 0x5EFC}, {0x18E3, 0xFFFF, 0x7DFF},
                                      {0x09A6, 0xEF9D, 0x9F49}, {0xF7BE, 0x18E3, 0x0253}};
    const auto &colors = presets[index % ThemeCount];
    return {colors[0], colors[1], colors[2], brightness};
}

void beginDisplay() {
    pinMode(Backlight, OUTPUT);
    digitalWrite(Backlight, LOW);
    bool sitronix = detectSitronix();
    lcdSpi.begin(Clock, Miso, Mosi, ChipSelect);
    if (sitronix) {
        st7789.init(240, 320);
        lcd = &st7789;
    } else {
        ili9341.begin(40000000);
    }
    lcd->setRotation(1);
    if (sitronix) {
        uint8_t orientation = 0x60;  // Landscape with the same orientation as the ILI9341.
        st7789.sendCommand(0x36, &orientation, 1);
        st7789.invertDisplay(false);
    }
    lcd->setTextWrap(false);
    lcd->fillScreen(theme(0, 255).background);
    ledcSetup(BacklightChannel, 12000, 8);
    ledcAttachPin(Backlight, BacklightChannel);
    setDisplayBrightness(255);
    TJpgDec.setJpgScale(1);
    TJpgDec.setSwapBytes(false);
    TJpgDec.setCallback(imagePixels);
    Serial.printf("LCD ready (%s, %dx%d)\n", sitronix ? "ST7789" : "ILI9341", lcd->width(), lcd->height());
}

void setDisplayBrightness(uint8_t brightness) {
    ledcWrite(BacklightChannel, brightness);
}

void drawClock(time_t now) {
    lcd->fillRect(208, 0, ScreenWidth - 208, 34, cardColor());
    lcd->fillRect(0, 22, 200, 12, cardColor());
    if (now < EarliestValidTime) {
        label(230, 12, "Clock syncing", mutedColor());
        return;
    }
    char date[16], clock[16], zone[16];
    formatLocalTime(date, sizeof(date), now, "%m/%d/%Y");
    formatLocalTime(clock, sizeof(clock), now, "%I:%M %p");
    formatLocalTime(zone, sizeof(zone), now, "%Z");
    label(12, 23, date, mutedColor());
    label(308 - 12 * strlen(clock), 4, clock, palette.text, 2);
    label(308 - 6 * strlen(zone), 23, zone, mutedColor());
}

void drawDisplay(const DisplayState &state) {
    palette = state.appearance;
    lcd->fillScreen(palette.background);
    if (!fullImagePage(state.page, state.solarFull)) {
        lcd->fillRect(0, 0, ScreenWidth, 34, cardColor());
        label(12, 4, state.station, palette.accent, 2);
        drawClock(state.now);
    }
    switch (state.page) {
        case Page::Now: drawNow(state); break;
        case Page::History: drawHistory(state); break;
        case Page::Moon: drawMoonPage(state.now); break;
        case Page::Solar: drawSolar(state); break;
        case Page::Satellite: drawSatellite(state); break;
        case Page::Radar: drawRadar(state); break;
        case Page::Settings:
            drawDeviceSetup(*lcd, state.setup, state.station, state.timezone, state.connected, cardColor(), palette.text, palette.accent);
            if (state.setup.panel == SetupPanel::Display) drawSettings(state);
            else if (state.setup.panel == SetupPanel::Slideshow) drawSlideshow(state);
            else if (state.setup.panel == SetupPanel::Slides) drawSlideChoices(state);
            break;
        case Page::About: drawAbout(state); break;
        case Page::Count: break;
    }
    if (state.menuOpen) drawMenu(state.page);
    else lcd->fillRoundRect(138, 231, 44, 3, 1, mutedColor());
}

void drawSlideshowIndicator(bool enabled, bool paused, unsigned remaining, unsigned seconds, bool fullImage, bool showBar) {
    if (fullImage) {
        if (enabled && showBar) {
            char countdown[20];
            snprintf(countdown, sizeof(countdown), "AUTO %us", remaining);
            lcd->fillRect(4, 228, 90, 10, 0);
            label(6, 229, paused ? "AUTO / PAUSED" : countdown, 0xffff);
        }
        return;
    }
    lcd->fillRect(0, MenuEdgeTop, ScreenWidth, 240 - MenuEdgeTop, palette.background);
    lcd->fillRoundRect(138, 231, 44, 3, 1, mutedColor());
    if (!enabled || !showBar) return;
    label(12, 228, paused ? "AUTO / PAUSED" : "AUTO", paused ? mutedColor() : palette.accent);
    if (!paused) {
        char countdown[12];
        snprintf(countdown, sizeof(countdown), "%us", remaining);
        label(308 - 6 * strlen(countdown), 228, countdown, palette.accent);
        lcd->fillRect(12, 238, 296, 2, cardColor());
        unsigned progress = seconds - min(remaining, seconds);
        lcd->fillRect(12, 238, 296 * progress / seconds, 2, palette.accent);
    }
}

bool screenshotInProgress() { return screenshotRow >= 0; }

void beginScreenshot() {
    if (lcd != &ili9341) {
        Serial.println("FIELD ERROR: LCD readback is supported on the ILI9341 only");
        return;
    }
    if (screenshotRow >= 0) {
        Serial.println("FIELD ERROR: LCD capture already in progress");
        return;
    }
    setReadRange(ILI9341_CASET, 0, ScreenWidth - 1);
    screenshotRow = 0;
    Serial.printf("SCREEN %d %d RGB565\n", ScreenWidth, lcd->height());
}

bool streamScreenshot() {
    if (screenshotRow < 0) {
        return false;
    }

    constexpr size_t RowBytes = ScreenWidth * 2;
    char line[20 + ((RowBytes + 2) / 3) * 4];
    if (Serial.availableForWrite() < int(sizeof(line))) {
        return true;
    }

    uint8_t pixels[ScreenWidth * 3];
    readPixelRow(pixels, screenshotRow);
    for (int x = 0; x < ScreenWidth; ++x) {
        uint16_t color = ((pixels[x * 3] & 0xf8) << 8) |
                         ((pixels[x * 3 + 1] & 0xfc) << 3) |
                         (pixels[x * 3 + 2] >> 3);
        pixels[x * 2] = color >> 8;
        pixels[x * 2 + 1] = color;
    }

    size_t prefix = snprintf(line, sizeof(line), "SCREEN_ROW %d ", screenshotRow);
    size_t encoded = 0;
    mbedtls_base64_encode(reinterpret_cast<unsigned char *>(line + prefix), sizeof(line) - prefix,
                          &encoded, pixels, RowBytes);
    line[prefix + encoded] = '\n';
    Serial.write(reinterpret_cast<const uint8_t *>(line), prefix + encoded + 1);
    if (++screenshotRow == lcd->height()) {
        setReadRange(ILI9341_PASET, 0, lcd->height() - 1);
        screenshotRow = -1;
        return false;
    }
    return true;
}
