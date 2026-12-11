#include "display.h"
#include "clock.h"
#include "condition_icon.h"
#include "version.h"

#include <Adafruit_ILI9341.h>
#include <Adafruit_ST7789.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <Fonts/FreeSansBold9pt7b.h>
#include <SPI.h>
#include <mbedtls/base64.h>
#include <cmath>

namespace {
constexpr int Clock = 14;
constexpr int Miso = 12;
constexpr int Mosi = 13;
constexpr int ChipSelect = 15;
constexpr int DataCommand = 2;
constexpr int Backlight = 21;
constexpr int ScreenWidth = 320;
constexpr int BacklightChannel = 0;
constexpr const char *PageLabels[] = {"Now", "History", "Moon", "Settings", "About"};
constexpr const char *PageDescriptions[] = {"Weather now", "24-hour graphs", "Lunar details", "Colors & light", "Device info"};
constexpr int MenuTileLeft = 12;
constexpr int MenuTileTop = 126;
constexpr int MenuTileWidth = 96;
constexpr int MenuTileHeight = 48;
constexpr int MenuTileStrideX = 100;
constexpr int MenuTileStrideY = 53;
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
    label(12, 45, "TIME ZONE", mutedColor());
    label(12, 58, state.timezone, palette.text);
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
    label(12, 208, "Custom colors are available in USB setup", mutedColor());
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
        lcd->setCursor(x + 8, y + 21);
        lcd->print(PageLabels[index]);
        label(x + 8, y + 31, PageDescriptions[index], active ? palette.text : mutedColor());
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
    lcd->fillRect(0, 0, ScreenWidth, 34, cardColor());
    label(12, 4, state.station, palette.accent, 2);
    drawClock(state.now);
    switch (state.page) {
        case Page::Now: drawNow(state); break;
        case Page::History: drawHistory(state); break;
        case Page::Moon: drawMoonPage(state.now); break;
        case Page::Settings: drawSettings(state); break;
        case Page::About: drawAbout(state); break;
        case Page::Count: break;
    }
    if (state.menuOpen) drawMenu(state.page);
    else lcd->fillRoundRect(138, 231, 44, 3, 1, mutedColor());
}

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
