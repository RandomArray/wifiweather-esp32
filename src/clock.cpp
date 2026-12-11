#include "clock.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdint.h>

namespace {
bool isLeapYear(int year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

int digits(const char *text, unsigned count) {
    int value = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (text[i] < '0' || text[i] > '9') return -1;
        value = value * 10 + text[i] - '0';
    }
    return value;
}
}

time_t observationTime(const char *timestamp) {
    if (strlen(timestamp) < 20 || timestamp[4] != '-' || timestamp[7] != '-' ||
        timestamp[10] != 'T' || timestamp[13] != ':' || timestamp[16] != ':') return 0;

    const int year = digits(timestamp, 4);
    const int month = digits(timestamp + 5, 2);
    const int day = digits(timestamp + 8, 2);
    const int hour = digits(timestamp + 11, 2);
    const int minute = digits(timestamp + 14, 2);
    const int second = digits(timestamp + 17, 2);
    if (year < 1970 || year > 2099 || month < 1 || month > 12 || day < 1 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60) return 0;

    const int monthLengths[] = {31, 28 + isLeapYear(year), 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (day > monthLengths[month - 1]) return 0;
    int days = day - 1;
    for (int y = 1970; y < year; ++y) days += 365 + isLeapYear(y);
    for (int m = 1; m < month; ++m) days += monthLengths[m - 1];

    const char *zone = timestamp + 19;
    if (*zone == '.') {
        do { ++zone; } while (*zone >= '0' && *zone <= '9');
    }
    int offset = 0;
    if ((*zone == '+' || *zone == '-') && strlen(zone) == 6 && zone[3] == ':') {
        const int hours = digits(zone + 1, 2);
        const int minutes = digits(zone + 4, 2);
        if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59) return 0;
        offset = (hours * 3600 + minutes * 60) * (*zone == '+' ? 1 : -1);
    } else if (strcmp(zone, "Z") != 0) {
        return 0;
    }
    return static_cast<time_t>(int64_t(days) * 86400 + hour * 3600 + minute * 60 + second - offset);
}

void formatLocalTime(char *out, size_t size, time_t timestamp, const char *format) {
    tm local{};
    if (!localtime_r(&timestamp, &local) || !strftime(out, size, format, &local)) {
        snprintf(out, size, "--");
    }
}

double moonPhase(time_t timestamp) {
    constexpr double NewMoonEpoch = 947182440;  // NASA new moon, 01/06/2000 at 18:14 UTC.
    constexpr double SynodicSeconds = 29.530588 * 86400;
    double phase = (timestamp - NewMoonEpoch) / SynodicSeconds;
    return phase - floor(phase);
}

const char *moonPhaseName(double phase) {
    constexpr const char *names[] = {"New Moon", "Waxing Crescent", "First Quarter", "Waxing Gibbous",
                                     "Full Moon", "Waning Gibbous", "Last Quarter", "Waning Crescent"};
    return names[static_cast<unsigned>(phase * 8 + 0.5) % 8];
}
