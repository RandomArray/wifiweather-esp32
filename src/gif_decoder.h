#pragma once

#include <stddef.h>
#include <stdint.h>

// Streaming decoder for the first frame of a GIF. Rows are delivered in file order, which is
// interlaced for NOAA RIDGE radar images, so callers map each source row independently.
struct GifSource {
    virtual int read(uint8_t *data, size_t size) = 0;
    virtual ~GifSource() = default;
};

struct GifInfo {
    uint16_t width = 0;
    uint16_t height = 0;
    bool interlaced = false;
    uint8_t rgb[256][3]{};
    uint16_t colors[256]{};
    uint8_t luma[256]{};
};

using GifRows = void (*)(void *context, const GifInfo &info, unsigned y, const uint8_t *indices);

enum class GifStatus { Ok, Io, Format, Memory };

constexpr unsigned MaxGifWidth = 1024;
constexpr unsigned MaxGifHeight = 1024;

bool readGifSize(const uint8_t *header, size_t size, uint16_t &width, uint16_t &height);
GifStatus decodeGif(GifSource &source, GifRows rows, void *context);

// Radar layouts: wide halves the image (cropping the title/legend strips),
// zoom shows a 1:1 crop centered on the radar site.
struct RadarView { int sourceX, sourceY, step, x, y, width, height; };
RadarView radarView(unsigned width, unsigned height, bool zoom);
int radarRow(const RadarView &view, unsigned sourceY, const uint8_t *indices, const GifInfo &info, uint16_t *output);
