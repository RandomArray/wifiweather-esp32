#pragma once

#include <ArduinoJson.h>

constexpr char DefaultStation[] = "KMYF";
constexpr unsigned StationCodeLength = 16;
constexpr unsigned WeatherNameCount = 7;

struct Weather {
    char conditions[96];
    char observed[26];
    char temperature[22];
    char dewpoint[22];
    char humidity[12];
    char windSpeed[12];
    char windDirection[12];
    char visibility[16];
};

struct WeatherNames {
    char ssid[WeatherNameCount][33];
};

bool parseObservation(JsonObjectConst properties, Weather &weather);
bool fetchWeather(const char *station, Weather &weather);
WeatherNames weatherNames(const char *station, const Weather &weather);
