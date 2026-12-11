#pragma once

#include "weather.h"

enum class Page { Now, History, Moon, Settings, About, Count };

constexpr int PageCount = static_cast<int>(Page::Count);
constexpr int MenuTop = 91;
constexpr int MenuEdgeTop = 218;

struct Appearance {
    uint16_t background;
    uint16_t text;
    uint16_t accent;
    uint8_t brightness;
};

constexpr unsigned ThemeCount = 4;
constexpr int ThemesTop = 82;
constexpr int BrightnessTop = 133;
constexpr int RefreshTop = 171;

struct DisplayState {
    const char *station;
    const char *timezone;
    const Weather *weather;
    const WeatherHistory &history;
    const Appearance &appearance;
    const char *status;
    time_t now;
    Page page;
    bool menuOpen;
};

Appearance theme(unsigned index, uint8_t brightness);
void beginDisplay();
void setDisplayBrightness(uint8_t brightness);
void drawDisplay(const DisplayState &state);
void drawClock(time_t now);
bool pageAtMenuPosition(int x, int y, Page &page);
void beginScreenshot();
bool streamScreenshot();
