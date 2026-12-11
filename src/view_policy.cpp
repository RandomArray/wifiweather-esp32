#include "view_policy.h"
#include <cmath>
#include <cstring>
#include <algorithm>

const SlideView SlideViews[SlideCount] = {
    {Page::Now, 0, "Now"}, {Page::History, 0, "History"}, {Page::Moon, 0, "Moon"},
    {Page::Solar, 0, "Solar 171 A"}, {Page::Solar, 1, "Solar 193 A"},
    {Page::Solar, 2, "Solar 304 A"}, {Page::Solar, 3, "Solar visible"},
    {Page::Satellite, 0, "Local satellite"}, {Page::Radar, 0, "Rain radar"},
    {Page::Settings, 0, "Settings"}, {Page::About, 0, "About"}
};

namespace {
// v3 stored Settings, About, Satellite, Radar in bits 7-10; v4 moves the imagery views after Solar.
uint16_t reorderV3(uint16_t screens) {
    constexpr uint8_t destination[4] = {9, 10, 7, 8};
    uint16_t reordered = screens & 0x7f;
    for (unsigned bit = 0; bit < 4; ++bit) {
        if (screens & (1U << (7 + bit))) reordered |= 1U << destination[bit];
    }
    return reordered;
}
}

const SatelliteRegion SatelliteRegions[SatelliteRegionCount] = {
    {18, "psw", "Pacific Southwest", 35, -117, 300}, {18, "pnw", "Pacific Northwest", 45, -120, 300},
    {19, "nr", "Northern Rockies", 46, -106, 300}, {19, "sp", "Southern Plains", 34, -100, 300},
    {19, "umv", "Upper Mississippi", 44, -94, 300}, {19, "smv", "Lower Mississippi", 34, -91, 300},
    {19, "ne", "Northeast", 43, -75, 300}, {19, "se", "Southeast", 32, -80, 300},
    {18, "ak", "Alaska", 64, -152, 250}, {18, "hi", "Hawaii", 21, -157, 300},
    {19, "pr", "Puerto Rico", 18, -66, 300}
};

bool validSlideshow(const SlideshowSettings &settings) {
    return settings.version == 4 && settings.enabled <= 1 && settings.bar <= 1 && settings.screens &&
           !(settings.screens & ~AllSlides) && settings.seconds >= MinimumSlideSeconds &&
           settings.seconds <= MaximumSlideSeconds;
}

bool decodeSlideshow(const void *data, size_t size, SlideshowSettings &settings) {
    SlideshowSettings decoded{};
    if (size == sizeof(decoded)) {
        std::memcpy(&decoded, data, size);
        if (decoded.version == 3) {
            if (decoded.screens & ~AllSlides) return false;
            decoded.screens = reorderV3(decoded.screens);
            decoded.version = 4;
        }
    } else if (size == 6) {
        // v2 predates radar and the bar toggle: keep the user's picks and opt them in to radar.
        struct Previous { uint16_t seconds; uint8_t enabled; uint8_t version; uint16_t screens; } previous{};
        std::memcpy(&previous, data, sizeof(previous));
        if (previous.version != 2 || (previous.screens & ~((1U << 10) - 1))) return false;
        decoded.seconds = previous.seconds;
        decoded.enabled = previous.enabled;
        decoded.screens = reorderV3(previous.screens | (1U << 10));
    } else if (size == 4) {
        struct Legacy { uint16_t seconds; uint8_t enabled; uint8_t version; } legacy{};
        std::memcpy(&legacy, data, sizeof(legacy));
        if (legacy.version != 1) return false;
        decoded.seconds = legacy.seconds;
        decoded.enabled = legacy.enabled;
    } else return false;
    if (!validSlideshow(decoded)) return false;
    settings = decoded;
    return true;
}

unsigned slideIndex(Page page, unsigned band) {
    for (unsigned i = 0; i < SlideCount; ++i) {
        if (SlideViews[i].page == page && (page != Page::Solar || SlideViews[i].band == band)) return i;
    }
    return SlideCount - 1;
}

unsigned nextSlide(uint16_t screens, unsigned current) {
    for (unsigned step = 1; step <= SlideCount; ++step) {
        unsigned index = (current + step) % SlideCount;
        if (screens & (1U << index)) return index;
    }
    return current;
}

bool toggleSlide(uint16_t &screens, unsigned index) {
    if (index >= SlideCount || (screens ^ (1U << index)) == 0) return false;
    screens ^= 1U << index;
    return true;
}

uint32_t refreshDeadline(time_t fetched, time_t wall, uint32_t interval, uint32_t now) {
    if (fetched > 0 && wall >= fetched && wall - fetched < interval / 1000) {
        return now + interval - uint32_t(wall - fetched) * 1000;
    }
    return now;
}

void CycleTimer::interact(uint32_t now) { interacting = true; interactionAt = now; }
void CycleTimer::reset(uint32_t now, unsigned seconds) { deadline = now + seconds * 1000UL; }

bool CycleTimer::ready(uint32_t now, const SlideshowSettings &settings, bool blocked, bool waiting) {
    if (interacting && uint32_t(now - interactionAt) >= 30000) interacting = false;
    paused = blocked || interacting;
    if (!settings.enabled || paused || waiting) {
        reset(now, settings.seconds);
        return false;
    }
    if (int32_t(now - deadline) < 0) return false;
    reset(now, settings.seconds);
    return true;
}

ImageLayout imageLayout(unsigned width, unsigned height, bool fit) {
    if (!width || !height) return {0, 0, 0, 0};
    bool useWidth = fit ? width * 240 >= height * 320 : width * 240 <= height * 320;
    int w = useWidth ? 320 : width * 240 / height;
    int h = useWidth ? height * 320 / width : 240;
    return {(320 - w) / 2, (240 - h) / 2, w, h};
}

bool scaleImageBlock(const ImageLayout &layout, int sourceSize, const ImageLayout &block,
                     const uint16_t *pixels, uint16_t *output, size_t capacity, ImageLayout &paint) {
    if (sourceSize <= 0 || layout.width <= 0 || layout.height <= 0 || block.width <= 0 ||
        block.height <= 0 || block.x < 0 || block.y < 0 ||
        block.x + block.width > sourceSize || block.y + block.height > sourceSize) return false;
    auto scaledX = [&](int value) { return (value * layout.width + sourceSize - 1) / sourceSize + layout.x; };
    auto scaledY = [&](int value) { return (value * layout.height + sourceSize - 1) / sourceSize + layout.y; };
    int left = std::max(0, scaledX(block.x)), right = std::min(320, scaledX(block.x + block.width));
    int top = std::max(0, scaledY(block.y)), bottom = std::min(240, scaledY(block.y + block.height));
    paint = {left, top, std::max(0, right - left), std::max(0, bottom - top)};
    if (size_t(paint.width * paint.height) > capacity) return false;
    size_t index = 0;
    for (int dy = top; dy < bottom; ++dy) {
        int sy = (dy - layout.y) * sourceSize / layout.height - block.y;
        for (int dx = left; dx < right; ++dx) {
            int sx = (dx - layout.x) * sourceSize / layout.width - block.x;
            output[index++] = pixels[sy * block.width + sx];
        }
    }
    return true;
}

int satelliteRegion(float latitude, float longitude) {
    if (!std::isfinite(latitude) || !std::isfinite(longitude) || longitude < -180 || longitude > 180) return -1;
    if (latitude >= 50 && latitude <= 73 && (longitude <= -130 || longitude >= 170)) return 8;
    if (latitude >= 15 && latitude <= 25 && longitude >= -165 && longitude <= -150) return 9;
    if (latitude >= 15 && latitude <= 22 && longitude >= -70 && longitude <= -60) return 10;
    if (latitude < 24 || latitude > 50 || longitude < -125 || longitude > -66) return -1;
    float best = 1e9f;
    int selected = 0;
    for (unsigned i = 0; i < 8; ++i) {
        float dy = latitude - SatelliteRegions[i].latitude;
        float dx = (longitude - SatelliteRegions[i].longitude) * std::cos(latitude * 0.017453293f);
        float distance = dx * dx + dy * dy;
        if (distance < best) { best = distance; selected = i; }
    }
    return selected;
}
