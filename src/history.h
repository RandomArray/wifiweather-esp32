#pragma once

#include <stdint.h>
#include <time.h>

constexpr unsigned HistoryInterval = 15 * 60;
constexpr unsigned HistorySlots = 97;
constexpr unsigned HistorySeconds = 24 * 60 * 60;
constexpr int16_t MissingReading = INT16_MIN;

struct WeatherSample {
    uint32_t observed;
    int16_t temperature;
    int16_t humidity;
};

struct WeatherHistory {
    WeatherSample samples[HistorySlots];

    bool add(const WeatherSample &sample, time_t now);
    unsigned count(time_t now) const;
};
