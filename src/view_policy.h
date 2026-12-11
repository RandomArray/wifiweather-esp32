#pragma once

#include <stdint.h>
#include <stddef.h>
#include <time.h>

enum class Page { Now, History, Moon, Solar, Satellite, Radar, Settings, About, Count };

struct SlideView { Page page; unsigned band; const char *name; };
constexpr unsigned SlideCount = 11;
constexpr uint16_t AllSlides = (1U << SlideCount) - 1;
constexpr unsigned AboutSlide = 10;
constexpr uint16_t DefaultSlides = AllSlides & ~(1U << AboutSlide);
constexpr uint16_t MinimumSlideSeconds = 5;
constexpr uint16_t MaximumSlideSeconds = 300;
extern const SlideView SlideViews[SlideCount];

struct SlideshowSettings {
    uint16_t seconds = 15;
    uint8_t enabled = 0;
    uint8_t version = 4;
    uint16_t screens = DefaultSlides;
    uint8_t bar = 1;
    uint8_t reserved = 0;
};
static_assert(sizeof(SlideshowSettings) == 8, "stored slideshow layout");

bool validSlideshow(const SlideshowSettings &settings);
bool decodeSlideshow(const void *data, size_t size, SlideshowSettings &settings);
unsigned slideIndex(Page page, unsigned band);
unsigned nextSlide(uint16_t screens, unsigned current);
bool toggleSlide(uint16_t &screens, unsigned index);
uint32_t refreshDeadline(time_t fetched, time_t wall, uint32_t interval, uint32_t now);

struct CycleTimer {
    uint32_t deadline = 0;
    uint32_t interactionAt = 0;
    bool interacting = false;
    bool paused = false;

    void interact(uint32_t now);
    void reset(uint32_t now, unsigned seconds);
    bool ready(uint32_t now, const SlideshowSettings &settings, bool blocked, bool waiting);
};

struct ImageLayout { int x, y, width, height; };
ImageLayout imageLayout(unsigned width, unsigned height, bool fit);
bool scaleImageBlock(const ImageLayout &layout, int sourceSize, const ImageLayout &block,
                     const uint16_t *pixels, uint16_t *output, size_t capacity, ImageLayout &paint);

struct SatelliteRegion { unsigned goes; const char *code; const char *name; float latitude, longitude; unsigned pixels; };
constexpr unsigned SatelliteRegionCount = 11;
extern const SatelliteRegion SatelliteRegions[SatelliteRegionCount];
int satelliteRegion(float latitude, float longitude);
