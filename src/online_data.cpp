#include "online_data.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <cmath>

#include "clock.h"
#include "solar_cache.h"
#include "view_policy.h"

extern const char nwsRoot[] asm("_binary_certs_isrg_root_x1_pem_start");
extern const char swpcRoot[] asm("_binary_certs_amazon_root_ca1_pem_start");

namespace {
constexpr char UserAgent[] = "WiFiWeather/1.0 (https://github.com/RandomArray/wifiweather-esp32)";
constexpr const char *SolarFiles[] = {"0171", "0193", "0304", "HMIIC"};
constexpr const char *SolarNames[] = {"171 A", "193 A", "304 A", "Visible"};
constexpr const char *SolarDetails[] = {"Coronal loops", "Hot corona", "Chromosphere", "Photosphere"};

bool get(HTTPClient &http, WiFiClientSecure &tls, const String &url, const char *root, bool metadata = false) {
    tls.setCACert(root);
    tls.setHandshakeTimeout(8);
    http.setConnectTimeout(5000);
    http.setTimeout(6500);
    http.useHTTP10(true);
    http.setUserAgent(UserAgent);
    if (!http.begin(tls, url)) return false;
    if (metadata) {
        const char *headers[] = {"Last-Modified", "Content-Type"};
        http.collectHeaders(headers, 2);
    }
    int code = http.GET();
    if (code == HTTP_CODE_OK) return true;
    Serial.printf("Online request failed for %s (%d)\n", url.substring(0, url.indexOf('/', 8)).c_str(), code);
    return false;
}

bool getJson(const String &url, const char *root, const JsonDocument &filter, JsonDocument &result) {
    WiFiClientSecure tls;
    HTTPClient http;
    return get(http, tls, url, root) && !deserializeJson(result, http.getStream(), DeserializationOption::Filter(filter));
}

String escaped(const char *text) {
    String encoded;
    constexpr char hex[] = "0123456789ABCDEF";
    while (*text) {
        unsigned char c = *text++;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            encoded += static_cast<char>(c);
        } else {
            encoded += '%';
            encoded += hex[c >> 4];
            encoded += hex[c & 15];
        }
    }
    return encoded;
}

void findPlaces(const char *query, OnlineResult &result) {
    JsonDocument filter, data;
    auto fields = filter["results"][0].to<JsonObject>();
    for (const char *key : {"name", "admin1", "latitude", "longitude", "country_code"}) fields[key] = true;
    const String url = "https://geocoding-api.open-meteo.com/v1/search?count=4&countryCode=US&name=" + escaped(query);
    if (!getJson(url, nwsRoot, filter, data)) {
        result.error = "City lookup failed. Try again.";
        return;
    }
    for (JsonObjectConst item : data["results"].as<JsonArrayConst>()) {
        if (result.count >= PlaceLimit) break;
        if (strcmp(item["country_code"] | "", "US") || !item["latitude"].is<float>() || !item["longitude"].is<float>()) continue;
        auto &place = result.places[result.count++];
        snprintf(place.city, sizeof(place.city), "%s", item["name"] | "");
        snprintf(place.region, sizeof(place.region), "%s", item["admin1"] | "");
        place.latitude = item["latitude"].as<float>();
        place.longitude = item["longitude"].as<float>();
    }
    if (!result.count) result.error = "No US locations found.";
}

void findStations(const Place &place, OnlineResult &result) {
    char pointUrl[96];
    snprintf(pointUrl, sizeof(pointUrl), "https://api.weather.gov/points/%.4f,%.4f", place.latitude, place.longitude);
    JsonDocument pointFilter, point;
    pointFilter["properties"]["observationStations"] = true;
    if (!getJson(pointUrl, nwsRoot, pointFilter, point)) {
        result.error = "NOAA could not resolve this location.";
        return;
    }
    const char *stationUrl = point["properties"]["observationStations"] | "";
    constexpr char stationPrefix[] = "https://api.weather.gov/gridpoints/";
    if (strncmp(stationUrl, stationPrefix, sizeof(stationPrefix) - 1) != 0) {
        result.error = "NOAA returned no station list.";
        return;
    }

    WiFiClientSecure tls;
    HTTPClient http;
    if (!get(http, tls, stationUrl, nwsRoot)) {
        result.error = "NOAA station lookup failed.";
        return;
    }
    Stream &stream = http.getStream();
    if (!stream.find("\"features\"") || !stream.find("[")) {
        result.error = "NOAA returned no station list.";
        return;
    }
    JsonDocument filter;
    filter["properties"]["stationIdentifier"] = true;
    filter["properties"]["name"] = true;
    // Read just the first few features from the nearest-first station list.
    for (unsigned i = 0; i < StationLimit; ++i) {
        JsonDocument feature;
        if (deserializeJson(feature, stream, DeserializationOption::Filter(filter))) break;
        const char *code = feature["properties"]["stationIdentifier"] | "";
        if (*code && strlen(code) < sizeof(result.stations[0].code)) {
            auto &station = result.stations[result.count++];
            strcpy(station.code, code);
            snprintf(station.name, sizeof(station.name), "%s", feature["properties"]["name"] | code);
        }
        char delimiter;
        do {
            if (stream.readBytes(&delimiter, 1) != 1) return;
        } while (delimiter == ' ' || delimiter == '\r' || delimiter == '\n' || delimiter == '\t');
        if (delimiter != ',') break;
    }
    if (!result.count) result.error = "No stations found near this city.";
}

void fetchKp(SolarFrame &frame) {
    WiFiClientSecure tls;
    HTTPClient http;
    if (!get(http, tls, "https://services.swpc.noaa.gov/json/planetary_k_index_1m.json", swpcRoot)) return;
    Stream &stream = http.getStream();
    if (!stream.find("[")) return;
    JsonDocument filter, item;
    filter["estimated_kp"] = true;
    filter["time_tag"] = true;
    // Stream one reading at a time instead of retaining the entire daily feed.
    for (;;) {
        if (deserializeJson(item, stream, DeserializationOption::Filter(filter))) {
            Serial.println("NOAA Kp response could not be decoded");
            frame.kpTime = 0;
            return;
        }
        float kp = item["estimated_kp"] | NAN;
        char timestamp[25];
        snprintf(timestamp, sizeof(timestamp), "%.19sZ", item["time_tag"] | "");
        time_t observed = observationTime(timestamp);
        if (std::isfinite(kp) && kp >= 0 && kp <= 9 && observed && observed >= frame.kpTime) {
            frame.kp = kp;
            frame.kpTime = observed;
        }
        char delimiter;
        do {
            if (stream.readBytes(&delimiter, 1) != 1) {
                Serial.println("NOAA Kp response was truncated");
                frame.kpTime = 0;
                return;
            }
        } while (isspace(static_cast<unsigned char>(delimiter)));
        if (delimiter == ']') return;
        if (delimiter != ',') {
            Serial.println("NOAA Kp response has an invalid delimiter");
            frame.kpTime = 0;
            return;
        }
    }
}

void fetchFlare(SolarFrame &frame) {
    JsonDocument filter, data;
    filter[0]["max_class"] = true;
    filter[0]["max_time"] = true;
    if (!getJson("https://services.swpc.noaa.gov/json/goes/primary/xray-flares-latest.json", swpcRoot, filter, data)) return;
    auto item = data[0].as<JsonObjectConst>();
    frame.flareTime = observationTime(item["max_time"] | "");
    if (frame.flareTime) snprintf(frame.flare, sizeof(frame.flare), "%s", item["max_class"] | "");
}

void fetchSolar(const OnlineRequest &request, OnlineResult &result) {
    unsigned band = request.band;
    auto &frame = result.solar;
    frame.band = band;
    result.imageRequested = request.image;
    result.metricsRequested = request.metrics;
    if (band >= SolarBandCount) {
        result.error = "Unknown solar filter.";
        return;
    }
    if (request.image) {
        const String url = String("https://sdo.gsfc.nasa.gov/assets/img/latest/latest_256_") + SolarFiles[band] + ".jpg";
        WiFiClientSecure tls;
        HTTPClient http;
        if (get(http, tls, url, nwsRoot)) {
            const int bytes = http.getSize();
            if (bytes >= 4 && size_t(bytes) <= MaxSolarJpegBytes) {
                frame.jpeg = static_cast<uint8_t *>(malloc(bytes));
                if (frame.jpeg && http.getStream().readBytes(frame.jpeg, bytes) == size_t(bytes) &&
                    frame.jpeg[0] == 0xff && frame.jpeg[1] == 0xd8) {
                    frame.size = bytes;
                    frame.fetched = time(nullptr);
                }
            }
        }
    }
    if (request.image && !frame.size) {
        free(frame.jpeg);
        frame.jpeg = nullptr;
        result.error = "NASA image unavailable.";
    }
    if (request.metrics) {
        fetchKp(frame);
        fetchFlare(frame);
        if (frame.kpTime && frame.flareTime) frame.metricsFetched = time(nullptr);
        else if (!result.error) result.error = "NOAA data incomplete.";
    }
}

bool stationLocation(const OnlineRequest &request, float &latitude, float &longitude) {
    latitude = request.place.latitude;
    longitude = request.place.longitude;
    if (std::isfinite(latitude) && std::isfinite(longitude)) return true;
    JsonDocument filter, station;
    filter["geometry"]["coordinates"] = true;
    if (!getJson(String("https://api.weather.gov/stations/") + request.query, nwsRoot, filter, station)) return false;
    latitude = station["geometry"]["coordinates"][1] | NAN;
    longitude = station["geometry"]["coordinates"][0] | NAN;
    return std::isfinite(latitude) && std::isfinite(longitude);
}

void fetchSatellite(const OnlineRequest &request, OnlineResult &result) {
    auto &frame = result.satellite;
    snprintf(frame.station, sizeof(frame.station), "%s", request.query);
    frame.region = request.region;
    if (frame.region < 0 || frame.region >= int(SatelliteRegionCount)) {
        float latitude, longitude;
        if (!stationLocation(request, latitude, longitude)) {
            result.error = "Station location lookup failed.";
            return;
        }
        frame.region = satelliteRegion(latitude, longitude);
    }
    if (frame.region < 0) {
        result.error = "No GOES region for this station.";
        return;
    }
    const auto &region = SatelliteRegions[frame.region];
    char url[128];
    snprintf(url, sizeof(url), "https://cdn.star.nesdis.noaa.gov/GOES%u/ABI/SECTOR/%s/GEOCOLOR/%ux%u.jpg",
             region.goes, region.code, region.pixels, region.pixels);
    WiFiClientSecure tls;
    HTTPClient http;
    if (!get(http, tls, url, nwsRoot, true)) {
        result.error = "NOAA satellite unavailable.";
        return;
    }
    int bytes = http.getSize();
    if (bytes < 4 || size_t(bytes) > MaxSatelliteJpegBytes || !http.header("Content-Type").startsWith("image/jpeg")) {
        result.error = "NOAA returned an unsupported image.";
        return;
    }
    frame.size = bytes;
    frame.pixels = region.pixels;
    frame.fetched = time(nullptr);
    snprintf(frame.imageTime, sizeof(frame.imageTime), "%s", http.header("Last-Modified").c_str());
    if (!saveSatelliteImage(http.getStream(), frame)) result.error = "Satellite download/cache failed.";
}

bool validRadarSite(const char *site) {
    if (strlen(site) != 4) return false;
    for (const char *c = site; *c; ++c) if (!isupper(static_cast<unsigned char>(*c)) && !isdigit(static_cast<unsigned char>(*c))) return false;
    return true;
}

void fetchRadar(const OnlineRequest &request, OnlineResult &result) {
    auto &frame = result.radar;
    snprintf(frame.station, sizeof(frame.station), "%s", request.query);
    snprintf(frame.site, sizeof(frame.site), "%s", request.site);
    // The NWS radar for a station never changes, so the points lookup happens once and is cached with the image.
    if (!validRadarSite(frame.site)) {
        float latitude, longitude;
        if (!stationLocation(request, latitude, longitude)) {
            result.error = "Station location lookup failed.";
            return;
        }
        char url[96];
        snprintf(url, sizeof(url), "https://api.weather.gov/points/%.4f,%.4f", latitude, longitude);
        JsonDocument filter, point;
        filter["properties"]["radarStation"] = true;
        if (!getJson(url, nwsRoot, filter, point)) {
            result.error = "NOAA radar lookup failed.";
            return;
        }
        snprintf(frame.site, sizeof(frame.site), "%s", point["properties"]["radarStation"] | "");
        if (!validRadarSite(frame.site)) {
            result.error = "No NWS radar for this station.";
            return;
        }
    }
    char url[64];
    snprintf(url, sizeof(url), "https://radar.weather.gov/ridge/standard/%s_0.gif", frame.site);
    WiFiClientSecure tls;
    HTTPClient http;
    if (!get(http, tls, url, nwsRoot, true)) {
        result.error = "NWS radar unavailable.";
        return;
    }
    int bytes = http.getSize();
    if (bytes < 16 || size_t(bytes) > MaxRadarGifBytes || !http.header("Content-Type").startsWith("image/gif")) {
        result.error = "NWS returned an unsupported radar image.";
        return;
    }
    frame.size = bytes;
    frame.fetched = time(nullptr);
    snprintf(frame.imageTime, sizeof(frame.imageTime), "%s", http.header("Last-Modified").c_str());
    if (!saveRadarImage(http.getStream(), frame)) result.error = "Radar download/cache failed.";
}
}

void queryOnline(const OnlineRequest &request, OnlineResult &result) {
    result.kind = request.kind;
    result.generation = request.generation;
    switch (request.kind) {
        case OnlineKind::Places: findPlaces(request.query, result); break;
        case OnlineKind::Stations: findStations(request.place, result); break;
        case OnlineKind::Solar: fetchSolar(request, result); break;
        case OnlineKind::Satellite: fetchSatellite(request, result); break;
        case OnlineKind::Radar: fetchRadar(request, result); break;
    }
}

const char *solarBandName(unsigned band) { return SolarNames[band % SolarBandCount]; }
const char *solarBandDetail(unsigned band) { return SolarDetails[band % SolarBandCount]; }
