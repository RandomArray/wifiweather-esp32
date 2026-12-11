#pragma once

#include "weather.h"
#include "setup_ui.h"
#include "view_policy.h"

constexpr int PageCount = static_cast<int>(Page::Count);
constexpr int MenuTop = 91;
constexpr int MenuEdgeTop = 225;

struct Appearance {
    uint16_t background;
    uint16_t text;
    uint16_t accent;
    uint8_t brightness;
};

constexpr int SlideshowToggleTop = 73;
constexpr int SlideshowIntervalTop = 119;
constexpr int SlideshowScreensTop = 155;
constexpr int SlideshowStartTop = 189;
constexpr int SlideshowLinkTop = 199;
constexpr int SlideshowBarLeft = 204;
constexpr int SolarImageLeft = 12;
constexpr int SolarImageTop = 40;
constexpr int SolarImageSide = 148;

constexpr unsigned ThemeCount = 4;
constexpr int ThemesTop = 82;
constexpr int BrightnessTop = 133;
constexpr int RefreshTop = 171;
constexpr int SolarFiltersTop = 194;

struct DisplayState {
    const char *station;
    const char *timezone;
    const Weather *weather;
    const WeatherHistory &history;
    const Appearance &appearance;
    const SetupUi &setup;
    const SolarFrame &solar;
    const char *solarStatus;
    unsigned solarBand;
    bool connected;
    const char *status;
    time_t now;
    Page page;
    bool menuOpen;
    const SlideshowSettings &slideshow;
    const SatelliteFrame &satellite;
    const char *satelliteStatus;
    bool satelliteFit;
    const RadarFrame &radar;
    const char *radarStatus;
    bool radarZoom;
    bool solarFull;
};

// Pages drawn edge-to-edge without the station/clock header.
inline bool fullImagePage(Page page, bool solarFull) {
    return page == Page::Satellite || page == Page::Radar || (page == Page::Solar && solarFull);
}

Appearance theme(unsigned index, uint8_t brightness);
void beginDisplay();
void setDisplayBrightness(uint8_t brightness);
void drawDisplay(const DisplayState &state);
void drawClock(time_t now);
bool pageAtMenuPosition(int x, int y, Page &page);
void beginScreenshot();
bool streamScreenshot();
bool screenshotInProgress();
void drawSlideshowIndicator(bool enabled, bool paused, unsigned remaining, unsigned seconds, bool fullImage, bool showBar);
