#include "history.h"

bool WeatherHistory::add(const WeatherSample &sample, time_t now) {
    if (!sample.observed || sample.observed > now || now - sample.observed > HistorySeconds ||
        (sample.temperature == MissingReading && sample.humidity == MissingReading)) return false;

    auto &slot = samples[(sample.observed / HistoryInterval) % HistorySlots];
    if (slot.observed > sample.observed) return false;
    if (slot.observed == sample.observed && slot.temperature == sample.temperature && slot.humidity == sample.humidity) return false;
    slot = sample;
    return true;
}

unsigned WeatherHistory::count(time_t now) const {
    unsigned readings = 0;
    for (const auto &sample : samples) {
        readings += sample.observed && sample.observed <= now && now - sample.observed <= HistorySeconds;
    }
    return readings;
}
