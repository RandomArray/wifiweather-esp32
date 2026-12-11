#include "condition_icon.h"

#include <Adafruit_GFX.h>
#include <ctype.h>
#include <initializer_list>
#include <string.h>

namespace {
enum class Condition { Clear, PartialCloud, Cloud, Rain, Storm, Snow, Fog, Wind, Unknown };

Condition iconFor(const char *conditions) {
    char text[96];
    size_t length = 0;
    for (; length + 1 < sizeof(text) && conditions[length]; ++length) {
        text[length] = tolower(static_cast<unsigned char>(conditions[length]));
    }
    text[length] = '\0';
    auto has = [&](const char *word) { return strstr(text, word) != nullptr; };
    if (has("thunder") || has("lightning")) return Condition::Storm;
    if (has("snow") || has("sleet") || has("freezing") || has("ice") || has("hail")) return Condition::Snow;
    if (has("rain") || has("shower") || has("drizzle")) return Condition::Rain;
    if (has("fog") || has("mist") || has("haze") || has("smoke") || has("dust")) return Condition::Fog;
    if (has("partly") || has("mostly sunny") || has("mostly clear") || has("few clouds") || has("scattered")) return Condition::PartialCloud;
    if (has("cloud") || has("overcast")) return Condition::Cloud;
    if (has("wind") || has("breezy")) return Condition::Wind;
    if (has("clear") || has("sunny") || has("fair")) return Condition::Clear;
    return Condition::Unknown;
}

void sun(Adafruit_GFX &lcd, int x, int y, uint16_t color) {
    lcd.fillCircle(x, y, 13, color);
    const int direction[][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const auto &ray : direction) {
        lcd.drawLine(x + ray[0] * 17, y + ray[1] * 17, x + ray[0] * 24, y + ray[1] * 24, color);
    }
    for (int dx : {-1, 1}) {
        for (int dy : {-1, 1}) lcd.drawLine(x + dx * 13, y + dy * 13, x + dx * 18, y + dy * 18, color);
    }
}

void cloud(Adafruit_GFX &lcd, int x, int y, uint16_t color) {
    lcd.fillRoundRect(x - 24, y - 1, 48, 13, 6, color);
    lcd.fillCircle(x - 14, y, 9, color);
    lcd.fillCircle(x - 1, y - 7, 13, color);
    lcd.fillCircle(x + 13, y - 3, 9, color);
}
}

void drawConditionIcon(Adafruit_GFX &lcd, const char *conditions, int x, int y, uint16_t cloudColor, uint16_t accent) {
    switch (iconFor(conditions)) {
        case Condition::Clear:
            sun(lcd, x, y, accent);
            break;
        case Condition::PartialCloud:
            sun(lcd, x - 12, y - 8, accent);
            cloud(lcd, x + 8, y + 6, cloudColor);
            break;
        case Condition::Cloud:
            cloud(lcd, x, y, cloudColor);
            break;
        case Condition::Rain:
            cloud(lcd, x, y - 8, cloudColor);
            for (int drop : {-13, 0, 13}) {
                lcd.drawLine(x + drop + 2, y + 10, x + drop - 2, y + 20, accent);
                lcd.drawLine(x + drop + 3, y + 10, x + drop - 1, y + 20, accent);
            }
            break;
        case Condition::Storm:
            cloud(lcd, x, y - 8, cloudColor);
            lcd.fillTriangle(x + 4, y + 4, x - 7, y + 15, x + 2, y + 15, accent);
            lcd.fillTriangle(x + 9, y + 13, x + 1, y + 13, x - 3, y + 26, accent);
            break;
        case Condition::Snow:
            cloud(lcd, x, y - 8, cloudColor);
            for (int flake : {-14, 0, 14}) {
                int px = x + flake, py = y + (flake ? 13 : 20);
                lcd.drawFastHLine(px - 4, py, 9, accent);
                lcd.drawLine(px - 2, py - 4, px + 2, py + 4, accent);
                lcd.drawLine(px + 2, py - 4, px - 2, py + 4, accent);
            }
            break;
        case Condition::Fog:
            cloud(lcd, x, y - 10, cloudColor);
            lcd.drawFastHLine(x - 25, y + 8, 45, accent);
            lcd.drawFastHLine(x - 19, y + 14, 44, accent);
            lcd.drawFastHLine(x - 24, y + 20, 35, accent);
            break;
        case Condition::Wind:
            for (int row = -1; row <= 1; ++row) {
                int px = x + (row == 0 ? 17 : 7), py = y + row * 11;
                lcd.drawFastHLine(x - 23, py, px - x + 23, accent);
                lcd.drawLine(px, py, px + 5, py - 3, accent);
                lcd.drawLine(px + 5, py - 3, px + 3, py - 8, accent);
            }
            break;
        case Condition::Unknown:
            lcd.drawCircle(x, y, 17, cloudColor);
            for (int dot : {-7, 0, 7}) lcd.fillCircle(x + dot, y, 1, accent);
            break;
    }
}
