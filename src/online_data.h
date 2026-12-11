#pragma once

#include <stddef.h>
#include <stdint.h>
#include <time.h>

constexpr unsigned PlaceLimit = 4;
constexpr unsigned StationLimit = 8;
constexpr unsigned SolarBandCount = 4;
constexpr size_t MaxSolarJpegBytes = 48 * 1024;
constexpr uint32_t SolarImageInterval = 15 * 60 * 1000;
constexpr uint32_t SolarMetricsInterval = 10 * 60 * 1000;
constexpr uint32_t SolarRetryInterval = 5 * 60 * 1000;
constexpr size_t MaxSatelliteJpegBytes = 256 * 1024;
constexpr uint32_t SatelliteImageInterval = 10 * 60 * 1000;
constexpr size_t MaxRadarGifBytes = 256 * 1024;
// RIDGE publishes a new sweep about every 4-6 minutes; matching that keeps the view current without polling.
constexpr uint32_t RadarImageInterval = 5 * 60 * 1000;

struct Place {
    char city[36];
    char region[34];
    float latitude;
    float longitude;
};

struct StationChoice {
    char code[17];
    char name[51];
};

struct SolarFrame {
    uint8_t *jpeg;
    size_t size;
    unsigned band;
    time_t fetched;
    float kp;
    time_t kpTime;
    char flare[12];
    time_t flareTime;
    time_t metricsFetched;
};

struct SatelliteFrame {
    char station[17]{};
    int region = -1;
    time_t fetched = 0;
    uint32_t size = 0;
    char imageTime[40]{};
    uint16_t pixels = 0;
};

struct RadarFrame {
    char station[17]{};
    char site[5]{};
    time_t fetched = 0;
    uint32_t size = 0;
    char imageTime[40]{};
    uint16_t width = 0;
    uint16_t height = 0;
};

enum class OnlineKind { Places, Stations, Solar, Satellite, Radar };

struct OnlineRequest {
    OnlineKind kind;
    char query[65];
    Place place;
    unsigned band;
    unsigned generation;
    bool image;
    bool metrics;
    int region = -1;
    char site[5];
};

struct OnlineResult {
    OnlineKind kind;
    unsigned generation;
    unsigned count;
    Place places[PlaceLimit];
    StationChoice stations[StationLimit];
    SolarFrame solar;
    const char *error;
    bool imageRequested;
    bool metricsRequested;
    SatelliteFrame satellite;
    RadarFrame radar;
};

void queryOnline(const OnlineRequest &request, OnlineResult &result);
const char *solarBandName(unsigned band);
const char *solarBandDetail(unsigned band);
