#include "gif_decoder.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace {
constexpr unsigned TableSize = 4096;

struct Decoder {
    explicit Decoder(GifSource &input) : source(input) {}

    GifSource &source;
    GifInfo info;
    uint8_t buffer[512];
    size_t used = 0, filled = 0;
    bool ioFailed = false;
    unsigned blockLeft = 0;
    bool blocksDone = false;
    uint32_t bits = 0;
    unsigned bitCount = 0;
    uint16_t prefix[TableSize];
    uint8_t suffix[TableSize];
    uint8_t stack[TableSize + 1];
    uint8_t row[MaxGifWidth];

    int byte() {
        if (used == filled) {
            int count = source.read(buffer, sizeof(buffer));
            if (count <= 0) {
                ioFailed = true;
                return -1;
            }
            filled = size_t(count);
            used = 0;
        }
        return buffer[used++];
    }

    int word() {
        int low = byte(), high = byte();
        return low < 0 || high < 0 ? -1 : low | (high << 8);
    }

    bool skipBlocks() {
        for (;;) {
            int count = byte();
            if (count <= 0) return count == 0;
            while (count--) if (byte() < 0) return false;
        }
    }

    bool palette(unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            int r = byte(), g = byte(), b = byte();
            if (b < 0) return false;
            info.rgb[i][0] = r;
            info.rgb[i][1] = g;
            info.rgb[i][2] = b;
            info.colors[i] = ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
            info.luma[i] = (r * 77 + g * 150 + b * 29) >> 8;
        }
        return true;
    }

    int dataByte() {
        while (!blockLeft) {
            if (blocksDone) return -1;
            int count = byte();
            if (count <= 0) {
                blocksDone = true;
                return -1;
            }
            blockLeft = count;
        }
        --blockLeft;
        return byte();
    }

    int code(unsigned size) {
        while (bitCount < size) {
            int value = dataByte();
            if (value < 0) return -1;
            bits |= uint32_t(value) << bitCount;
            bitCount += 8;
        }
        int value = bits & ((1U << size) - 1);
        bits >>= size;
        bitCount -= size;
        return value;
    }

    GifStatus image(GifRows rows, void *context, unsigned minimum) {
        constexpr uint8_t passStart[] = {0, 4, 2, 1}, passStep[] = {8, 8, 4, 2};
        const unsigned width = info.width, height = info.height;
        unsigned x = 0, y = 0, pass = 0, emitted = 0;
        auto put = [&](uint8_t value) {
            if (emitted >= height) return;
            row[x++] = value;
            if (x < width) return;
            rows(context, info, y, row);
            x = 0;
            ++emitted;
            if (!info.interlaced) {
                ++y;
                return;
            }
            y += passStep[pass];
            while (y >= height && pass < 3) y = passStart[++pass];
        };
        const unsigned clear = 1U << minimum, end = clear + 1;
        unsigned size = minimum + 1, next = clear + 2;
        int previous = -1;
        uint8_t first = 0;
        for (unsigned i = 0; i < clear; ++i) {
            prefix[i] = 0;
            suffix[i] = i;
        }
        while (emitted < height) {
            int value = code(size);
            if (value < 0) return ioFailed ? GifStatus::Io : GifStatus::Format;
            unsigned current = value;
            if (current == clear) {
                size = minimum + 1;
                next = clear + 2;
                previous = -1;
                continue;
            }
            if (current == end) break;
            if (previous < 0) {
                if (current >= clear) return GifStatus::Format;
                first = current;
                put(first);
                previous = current;
                continue;
            }
            unsigned top = 0, walk = current;
            if (current == next) {
                stack[top++] = first;
                walk = previous;
            } else if (current > next) {
                return GifStatus::Format;
            }
            while (walk >= clear) {
                if (top >= TableSize) return GifStatus::Format;
                stack[top++] = suffix[walk];
                walk = prefix[walk];
            }
            first = walk;
            stack[top++] = first;
            while (top) put(stack[--top]);
            if (next < TableSize) {
                prefix[next] = previous;
                suffix[next] = first;
                if (++next == (1U << size) && size < 12) ++size;
            }
            previous = current;
        }
        return emitted == height ? GifStatus::Ok : GifStatus::Format;
    }

    GifStatus run(GifRows rows, void *context) {
        uint8_t header[13];
        for (auto &value : header) {
            int read = byte();
            if (read < 0) return GifStatus::Io;
            value = read;
        }
        if (!readGifSize(header, sizeof(header), info.width, info.height)) return GifStatus::Format;
        bool hasPalette = header[10] & 0x80;
        if (hasPalette && !palette(2U << (header[10] & 7))) return GifStatus::Io;
        for (;;) {
            int block = byte();
            if (block < 0) return GifStatus::Io;
            if (block == 0x21) {
                if (byte() < 0 || !skipBlocks()) return GifStatus::Io;
                continue;
            }
            if (block != 0x2c) return GifStatus::Format;
            int left = word(), top = word(), width = word(), height = word(), flags = byte();
            if (flags < 0) return GifStatus::Io;
            if (left || top || width != info.width || height != info.height) return GifStatus::Format;
            if (flags & 0x80) {
                if (!palette(2U << (flags & 7))) return GifStatus::Io;
                hasPalette = true;
            }
            info.interlaced = flags & 0x40;
            int minimum = byte();
            if (minimum < 0) return GifStatus::Io;
            if (!hasPalette || minimum < 2 || minimum > 8) return GifStatus::Format;
            return image(rows, context, minimum);
        }
    }
};
}

bool readGifSize(const uint8_t *header, size_t size, uint16_t &width, uint16_t &height) {
    if (size < 10 || (memcmp(header, "GIF87a", 6) && memcmp(header, "GIF89a", 6))) return false;
    width = header[6] | (header[7] << 8);
    height = header[8] | (header[9] << 8);
    return width && height && width <= MaxGifWidth && height <= MaxGifHeight;
}

GifStatus decodeGif(GifSource &source, GifRows rows, void *context) {
    auto *decoder = new (std::nothrow) Decoder(source);
    if (!decoder) return GifStatus::Memory;
    GifStatus status = decoder->run(rows, context);
    delete decoder;
    return status;
}

RadarView radarView(unsigned width, unsigned height, bool zoom) {
    const int step = zoom ? 1 : 2;
    const int w = std::min<int>(320, width / step), h = std::min<int>(240, height / step);
    return {int(width - w * step) / 2, int(height - h * step) / 2, step, (320 - w) / 2, (240 - h) / 2, w, h};
}

int radarRow(const RadarView &view, unsigned sourceY, const uint8_t *indices, const GifInfo &info, uint16_t *output) {
    const int offset = int(sourceY) - view.sourceY;
    if (offset < 0 || offset >= view.height * view.step || offset % view.step) return -1;
    const uint8_t *source = indices + view.sourceX;
    for (int x = 0; x < view.width; ++x) {
        // Keep the darkest of merged pixels so thin roads, borders and echoes survive downscaling.
        uint8_t best = source[x * view.step];
        for (int k = 1; k < view.step; ++k) {
            uint8_t candidate = source[x * view.step + k];
            if (info.luma[candidate] < info.luma[best]) best = candidate;
        }
        output[x] = info.colors[best];
    }
    return view.y + offset / view.step;
}
