#pragma once

#include "online_data.h"
#include <FS.h>

bool beginSolarCache();
bool solarCacheAvailable();
size_t solarCacheBytes();
bool loadSolarImage(unsigned band, SolarFrame &frame);
bool saveSolarImage(const SolarFrame &frame);
bool loadSolarMetrics(SolarFrame &frame);
bool saveSolarMetrics(const SolarFrame &frame);
bool loadSatelliteFrame(const char *station, SatelliteFrame &frame);
File openSatelliteImage(const SatelliteFrame &frame);
bool saveSatelliteImage(Stream &stream, const SatelliteFrame &frame);
bool loadRadarFrame(const char *station, RadarFrame &frame);
File openRadarImage(const RadarFrame &frame);
bool saveRadarImage(Stream &stream, RadarFrame &frame);
