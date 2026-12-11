#include "solar_cache.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <esp_partition.h>
#include <cmath>
#include "view_policy.h"
#include "gif_decoder.h"

namespace {
constexpr uint32_t ImageMagic = 0x314a5357;
constexpr uint32_t MetricsMagic = 0x314d5357;
constexpr uint32_t SatelliteMagic = 0x31545357;
constexpr char SatellitePath[] = "/satellite.cache";
constexpr char SatelliteTemporary[] = "/satellite.cache.tmp";
constexpr uint32_t RadarMagic = 0x31525357;
constexpr char RadarPath[] = "/radar.cache";
constexpr char RadarTemporary[] = "/radar.cache.tmp";
bool available = false;

struct Header {
    uint32_t magic;
    uint32_t fetched;
    uint32_t size;
};

struct Metrics {
    float kp;
    time_t kpTime;
    char flare[12];
    time_t flareTime;
};

struct SatelliteRecord {
    uint32_t magic;
    SatelliteFrame frame;
};

bool readSatelliteRecord(File &file, SatelliteRecord &record) {
    if (file && file.read(reinterpret_cast<uint8_t *>(&record), sizeof(record)) == sizeof(record) &&
        record.magic == SatelliteMagic && record.frame.region >= 0 &&
        record.frame.region < int(SatelliteRegionCount) &&
        record.frame.pixels == SatelliteRegions[record.frame.region].pixels &&
        memchr(record.frame.station, '\0', sizeof(record.frame.station)) &&
        memchr(record.frame.imageTime, '\0', sizeof(record.frame.imageTime)) &&
        record.frame.size >= 4 && record.frame.size <= MaxSatelliteJpegBytes &&
        file.size() == sizeof(record) + record.frame.size) return true;
    Serial.println("Satellite cache record is invalid");
    return false;
}

bool validSatelliteJpeg(File &file, unsigned pixels) {
    auto readWord = [&file]() -> int {
        int hi = file.read(), lo = file.read();
        return hi < 0 || lo < 0 ? -1 : (hi << 8) | lo;
    };
    if (!file.seek(sizeof(SatelliteRecord)) || readWord() != 0xffd8) return false;
    while (file.position() + 4 < file.size()) {
        int marker = readWord(), length = readWord();
        if (marker < 0xffc0 || length < 2 || file.position() + length - 2 > file.size()) return false;
        if (marker == 0xffc0) {
            int depth = file.read(), height = readWord(), width = readWord();
            return depth == 8 && width == int(pixels) && height == int(pixels);
        }
        if (marker == 0xffda || marker == 0xffc2 || !file.seek(file.position() + length - 2)) return false;
    }
    return false;
}

void imagePath(unsigned band, char *path, size_t size) {
    snprintf(path, size, "/solar-%u.cache", band);
}

struct RadarRecord {
    uint32_t magic;
    RadarFrame frame;
};

bool readRadarRecord(File &file, RadarRecord &record) {
    uint8_t header[10];
    uint16_t width = 0, height = 0;
    const auto &frame = record.frame;
    if (file && file.read(reinterpret_cast<uint8_t *>(&record), sizeof(record)) == sizeof(record) &&
        record.magic == RadarMagic && memchr(frame.station, '\0', sizeof(frame.station)) &&
        strlen(frame.site) == 4 && memchr(frame.imageTime, '\0', sizeof(frame.imageTime)) &&
        frame.size >= sizeof(header) && frame.size <= MaxRadarGifBytes &&
        file.size() == sizeof(record) + frame.size &&
        file.read(header, sizeof(header)) == sizeof(header) &&
        readGifSize(header, sizeof(header), width, height) && width == frame.width && height == frame.height &&
        file.seek(sizeof(record))) return true;
    Serial.println("Radar cache record is invalid");
    return false;
}

// Streams a download behind its cache record into a temporary file; the caller validates then commits.
bool streamToFile(const char *temporary, const void *record, size_t recordSize, const uint8_t *prefix,
                  size_t prefixSize, Stream &stream, uint32_t size) {
    File file = LittleFS.open(temporary, FILE_WRITE);
    bool written = file && file.write(static_cast<const uint8_t *>(record), recordSize) == recordSize &&
                   (!prefixSize || file.write(prefix, prefixSize) == prefixSize);
    uint8_t block[1024];
    uint32_t remaining = size - prefixSize, started = millis();
    while (written && remaining && millis() - started < 30000) {
        size_t count = min(size_t(remaining), sizeof(block));
        written = stream.readBytes(block, count) == count && file.write(block, count) == count;
        if (written) remaining -= count;
        delay(1);
    }
    file.close();
    return written && !remaining;
}

bool commitFile(const char *temporary, const char *path, bool valid, const char *name) {
    if (valid && LittleFS.rename(temporary, path)) return true;
    Serial.printf("%s download/cache write failed; previous image preserved\n", name);
    if (LittleFS.exists(temporary) && !LittleFS.remove(temporary)) {
        Serial.printf("Could not remove incomplete %s download\n", name);
    }
    return false;
}

bool erasedPartition() {
    const auto *partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
    if (!partition) return false;
    uint8_t bytes[512];
    for (size_t offset = 0; offset < partition->size; offset += sizeof(bytes)) {
        if (esp_partition_read(partition, offset, bytes, sizeof(bytes)) != ESP_OK) return false;
        for (auto byte : bytes) if (byte != 0xff) return false;
        if (offset % 16384 == 0) delay(1);
    }
    return true;
}

bool header(File &file, Header &value, uint32_t magic, size_t maximum) {
    if (file.read(reinterpret_cast<uint8_t *>(&value), sizeof(value)) == sizeof(value) &&
        value.magic == magic && value.size > 0 && value.size <= maximum &&
        file.size() == sizeof(value) + value.size) return true;
    Serial.println("Solar cache record is invalid");
    return false;
}

bool save(const char *path, uint32_t magic, time_t fetched, const void *data, size_t size) {
    if (!available) return false;
    char temporary[40];
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    File file = LittleFS.open(temporary, FILE_WRITE);
    Header value{magic, static_cast<uint32_t>(fetched), static_cast<uint32_t>(size)};
    bool written = file && file.write(reinterpret_cast<const uint8_t *>(&value), sizeof(value)) == sizeof(value) &&
                   file.write(static_cast<const uint8_t *>(data), size) == size;
    file.close();
    if (written && LittleFS.rename(temporary, path)) return true;
    Serial.printf("Solar cache write failed: %s\n", path);
    return false;
}
}

bool beginSolarCache() {
    available = LittleFS.begin(false);
    // Never format an unrecognized filesystem or other existing user data.
    if (!available && erasedPartition()) {
        Serial.println("Initializing the unused solar cache partition");
        available = LittleFS.format() && LittleFS.begin(false);
    }
    Serial.printf("Solar cache: %s\n", available ? "ready" : "unavailable; existing data preserved");
    return available;
}

bool solarCacheAvailable() { return available; }
size_t solarCacheBytes() { return available ? LittleFS.usedBytes() : 0; }

bool loadSolarImage(unsigned band, SolarFrame &frame) {
    if (!available) return false;
    char path[32];
    imagePath(band, path, sizeof(path));
    if (!LittleFS.exists(path)) return false;
    File file = LittleFS.open(path, FILE_READ);
    Header value{};
    if (!file || !header(file, value, ImageMagic, MaxSolarJpegBytes)) return false;
    auto *jpeg = static_cast<uint8_t *>(malloc(value.size));
    if (jpeg && file.read(jpeg, value.size) == value.size && value.size >= 4 &&
        jpeg[0] == 0xff && jpeg[1] == 0xd8) {
        frame.jpeg = jpeg;
        frame.size = value.size;
        frame.band = band;
        frame.fetched = value.fetched;
        return true;
    }
    free(jpeg);
    Serial.println("Solar cache image could not load");
    return false;
}

bool saveSolarImage(const SolarFrame &frame) {
    char path[32];
    imagePath(frame.band, path, sizeof(path));
    return save(path, ImageMagic, frame.fetched, frame.jpeg, frame.size);
}

bool loadSolarMetrics(SolarFrame &frame) {
    if (!available || !LittleFS.exists("/solar-metrics.cache")) return false;
    File file = LittleFS.open("/solar-metrics.cache", FILE_READ);
    Header value{};
    Metrics metrics{};
    if (!file || !header(file, value, MetricsMagic, sizeof(metrics)) || value.size != sizeof(metrics) ||
        file.read(reinterpret_cast<uint8_t *>(&metrics), sizeof(metrics)) != sizeof(metrics) ||
        !std::isfinite(metrics.kp) || metrics.kp < 0 || metrics.kp > 9 ||
        !memchr(metrics.flare, '\0', sizeof(metrics.flare))) {
        Serial.println("Solar cache metrics could not load");
        return false;
    }
    frame.kp = metrics.kp;
    frame.kpTime = metrics.kpTime;
    strcpy(frame.flare, metrics.flare);
    frame.flareTime = metrics.flareTime;
    frame.metricsFetched = value.fetched;
    return true;
}

bool saveSolarMetrics(const SolarFrame &frame) {
    Metrics metrics{};
    metrics.kp = frame.kp;
    metrics.kpTime = frame.kpTime;
    strcpy(metrics.flare, frame.flare);
    metrics.flareTime = frame.flareTime;
    return save("/solar-metrics.cache", MetricsMagic, frame.metricsFetched, &metrics, sizeof(metrics));
}

bool loadSatelliteFrame(const char *station, SatelliteFrame &frame) {
    if (!available || !LittleFS.exists(SatellitePath)) return false;
    File file = LittleFS.open(SatellitePath, FILE_READ);
    SatelliteRecord record{};
    if (!readSatelliteRecord(file, record) || strcmp(record.frame.station, station)) return false;
    frame = record.frame;
    return true;
}

File openSatelliteImage(const SatelliteFrame &frame) {
    File file = available ? LittleFS.open(SatellitePath, FILE_READ) : File();
    SatelliteRecord record{};
    if (!readSatelliteRecord(file, record) || strcmp(record.frame.station, frame.station) ||
        record.frame.region != frame.region) {
        file.close();
        return File();
    }
    return file;
}

bool saveSatelliteImage(Stream &stream, const SatelliteFrame &frame) {
    if (!available || frame.size < 4 || frame.size > MaxSatelliteJpegBytes) {
        Serial.println("Satellite cache unavailable or image too large");
        return false;
    }
    SatelliteRecord record{SatelliteMagic, frame};
    bool written = streamToFile(SatelliteTemporary, &record, sizeof(record), nullptr, 0, stream, frame.size);
    File file = LittleFS.open(SatelliteTemporary, FILE_READ);
    written = written && validSatelliteJpeg(file, frame.pixels) &&
              file.seek(file.size() - 2) && file.read() == 0xff && file.read() == 0xd9;
    file.close();
    return commitFile(SatelliteTemporary, SatellitePath, written, "Satellite");
}

bool loadRadarFrame(const char *station, RadarFrame &frame) {
    if (!available || !LittleFS.exists(RadarPath)) return false;
    File file = LittleFS.open(RadarPath, FILE_READ);
    RadarRecord record{};
    if (!readRadarRecord(file, record) || strcmp(record.frame.station, station)) return false;
    frame = record.frame;
    return true;
}

File openRadarImage(const RadarFrame &frame) {
    File file = available ? LittleFS.open(RadarPath, FILE_READ) : File();
    RadarRecord record{};
    if (!readRadarRecord(file, record) || strcmp(record.frame.station, frame.station) ||
        strcmp(record.frame.site, frame.site) || record.frame.fetched != frame.fetched) {
        file.close();
        return File();
    }
    return file;
}

bool saveRadarImage(Stream &stream, RadarFrame &frame) {
    uint8_t header[10];
    if (!available || frame.size < sizeof(header) || frame.size > MaxRadarGifBytes ||
        stream.readBytes(header, sizeof(header)) != sizeof(header) ||
        !readGifSize(header, sizeof(header), frame.width, frame.height)) {
        Serial.println("Radar cache unavailable or image is not a supported GIF");
        return false;
    }
    RadarRecord record{RadarMagic, frame};
    bool written = streamToFile(RadarTemporary, &record, sizeof(record), header, sizeof(header), stream, frame.size);
    File file = LittleFS.open(RadarTemporary, FILE_READ);
    written = written && readRadarRecord(file, record) && file.seek(file.size() - 1) && file.read() == 0x3b;
    file.close();
    return commitFile(RadarTemporary, RadarPath, written, "Radar");
}
