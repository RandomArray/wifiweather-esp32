#include "display.h"

#include <Adafruit_ILI9341.h>
#include <Adafruit_ST7789.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <SPI.h>
#include <mbedtls/base64.h>

namespace {
constexpr int Clock = 14;
constexpr int Miso = 12;
constexpr int Mosi = 13;
constexpr int ChipSelect = 15;
constexpr int DataCommand = 2;
constexpr int Backlight = 21;
constexpr int ScreenWidth = 320;
constexpr uint16_t Background = 0x090D;
constexpr uint16_t Card = 0x112F;
constexpr uint16_t White = 0xEF7F;
constexpr uint16_t Muted = 0x9DB6;
constexpr uint16_t Accent = 0x5EFC;
constexpr uint16_t Warning = 0xFE4A;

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

void tile(int x, int y, const char *title, const char *value) {
    lcd->fillRoundRect(x, y, 144, 38, 5, Card);
    label(x + 8, y + 5, title, Muted);
    label(x + 8, y + 17, value, White, strlen(value) <= 10 ? 2 : 1);
}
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
    lcd->fillScreen(Background);
    digitalWrite(Backlight, HIGH);
    Serial.printf("LCD ready (%s, %dx%d)\n", sitronix ? "ST7789" : "ILI9341", lcd->width(), lcd->height());
}

void drawDisplay(const char *station, const Weather *weather, const char *status, bool ready) {
    lcd->fillScreen(Background);
    lcd->fillRect(0, 0, ScreenWidth, 29, Card);
    label(12, 7, "WiFiWeather", White, 2);
    label(ScreenWidth - 12 - 6 * strlen(station), 10, station, Accent);

    if (weather) {
        char mainTemp[22];
        snprintf(mainTemp, sizeof(mainTemp), "%s", weather->temperature);
        if (char *separator = strstr(mainTemp, " (")) {
            *separator = '\0';
        }
        lcd->setFont(&FreeSansBold24pt7b);
        lcd->setTextSize(1);
        lcd->setTextColor(White);
        lcd->setCursor(12, 76);
        lcd->print(mainTemp);

        char conditions[52];
        snprintf(conditions, sizeof(conditions), "%.49s%s", weather->conditions,
                 strlen(weather->conditions) > 49 ? ".." : "");
        label(12, 87, conditions, Accent, strlen(conditions) <= 25 ? 2 : 1);
        tile(12, 109, "HUMIDITY", weather->humidity);
        tile(164, 109, "DEW POINT", weather->dewpoint);
        char wind[24];
        snprintf(wind, sizeof(wind), "%s %s", weather->windDirection, weather->windSpeed);
        tile(12, 154, "WIND", strcmp(weather->windDirection, "Calm") == 0 ? "Calm" : wind);
        tile(164, 154, "VISIBILITY", weather->visibility);
        char when[46];
        snprintf(when, sizeof(when), "Observed %.10s %.5s %s", weather->observed, weather->observed + 11,
                 strlen(weather->observed) == 25 ? weather->observed + 19 : "UTC");
        label(12, 201, when, Muted);
    } else {
        label(12, 68, "Waiting for weather", White, 2);
    }

    lcd->fillRect(0, 218, ScreenWidth, 22, Card);
    label(12, 225, status, ready ? Accent : Warning);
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
