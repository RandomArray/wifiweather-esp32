#pragma once

#include "weather.h"

constexpr unsigned WeatherBeaconSpacingMs = 24;

void beginWeatherBeacons();
void sendNextWeatherBeacon(const WeatherNames &names);
unsigned long weatherBeaconRounds();
