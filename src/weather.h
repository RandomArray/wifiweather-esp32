#pragma once

#include <ArduinoJson.h>
#include "history.h"

constexpr char DefaultStation[] = "KMYF";
constexpr unsigned StationCodeLength = 16;
constexpr unsigned WeatherNameCount = 5;

struct Weather {
    char conditions[96];
    WeatherSample sample;
    char temperature[22];
    char dewpoint[22];
    char humidity[12];
    char windSpeed[12];
    char windDirection[12];
    char visibility[16];
    float latitude = NAN;
    float longitude = NAN;
};

struct WeatherNames {
    char ssid[WeatherNameCount][33];
};

bool parseObservation(JsonObjectConst properties, Weather &weather);
bool fetchWeather(const char *station, Weather &weather);
bool fetchRecentWeather(const char *station, time_t now, WeatherHistory &recent);
WeatherNames weatherNames(const char *station, const Weather &weather);
