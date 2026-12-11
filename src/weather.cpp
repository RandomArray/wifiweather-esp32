#include "weather.h"
#include "clock.h"

#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <cmath>

extern const char nwsRoot[] asm("_binary_certs_isrg_root_x1_pem_start");

namespace {
float measurement(JsonObjectConst properties, const char *key, const char *unit) {
    JsonVariantConst value = properties[key]["value"];
    const char *actualUnit = properties[key]["unitCode"] | "";
    return value.is<float>() && strcmp(actualUnit, unit) == 0 ? value.as<float>() : NAN;
}

void temperature(char (&out)[22], float celsius) {
    if (isfinite(celsius)) {
        snprintf(out, sizeof(out), "%.1f F (%.1f C)", celsius * 1.8f + 32, celsius);
    } else {
        strcpy(out, "N/A");
    }
}

void quantity(char *out, size_t size, float value, const char *format) {
    if (isfinite(value) && value >= 0) {
        snprintf(out, size, format, value);
    } else {
        snprintf(out, size, "N/A");
    }
}

void printableText(char *out, size_t size, const char *in) {
    size_t i = 0;
    for (; i + 1 < size && in[i]; ++i) {
        out[i] = in[i] >= ' ' && in[i] <= '~' ? in[i] : ' ';
    }
    out[i] = '\0';
}

float fahrenheit(float celsius) {
    return celsius * 1.8f + 32;
}

int16_t tenths(float value) {
    return isfinite(value) && value > -3276 && value < 3276 ? lroundf(value * 10) : MissingReading;
}

WeatherSample historySample(JsonObjectConst properties) {
    return {static_cast<uint32_t>(observationTime(properties["timestamp"] | "")),
            tenths(fahrenheit(measurement(properties, "temperature", "wmoUnit:degC"))),
            tenths(measurement(properties, "relativeHumidity", "wmoUnit:percent"))};
}

void filterObservation(JsonObject fields, std::initializer_list<const char *> measurements) {
    fields["timestamp"] = true;
    for (const char *field : measurements) {
        fields[field]["value"] = true;
        fields[field]["unitCode"] = true;
    }
}

bool fetchJson(const String &url, const JsonDocument &filter, JsonDocument &result) {
    WiFiClientSecure tls;
    tls.setCACert(nwsRoot);
    tls.setHandshakeTimeout(8);
    HTTPClient http;
    http.setConnectTimeout(5000);
    http.setTimeout(5000);
    http.useHTTP10(true);
    http.setUserAgent("WiFiWeather/1.0 (https://github.com/RandomArray/wifiweather)");
    if (!http.begin(tls, url)) return false;
    http.addHeader("Accept", "application/geo+json");
    int response = http.GET();
    if (response != HTTP_CODE_OK) {
        Serial.printf("NWS request failed (%d)\n", response);
        return false;
    }
    auto error = deserializeJson(result, http.getStream(), DeserializationOption::Filter(filter));
    if (error) {
        Serial.printf("NWS response failed (%s)\n", error.c_str());
        return false;
    }
    return true;
}
}

bool parseObservation(JsonObjectConst properties, Weather &weather) {
    weather.sample = historySample(properties);
    if (!weather.sample.observed) return false;

    const char *conditions = properties["textDescription"] | "";
    printableText(weather.conditions, sizeof(weather.conditions), *conditions ? conditions : "Conditions unavailable");
    temperature(weather.temperature, measurement(properties, "temperature", "wmoUnit:degC"));
    temperature(weather.dewpoint, measurement(properties, "dewpoint", "wmoUnit:degC"));
    quantity(weather.humidity, sizeof(weather.humidity), measurement(properties, "relativeHumidity", "wmoUnit:percent"), "%.0f%%");
    quantity(weather.visibility, sizeof(weather.visibility), measurement(properties, "visibility", "wmoUnit:m") / 1609.344f, "%.2f MI");

    const float windSpeed = measurement(properties, "windSpeed", "wmoUnit:km_h-1");
    const float windDirection = measurement(properties, "windDirection", "wmoUnit:degree_(angle)");
    quantity(weather.windSpeed, sizeof(weather.windSpeed), windSpeed / 1.609344f, "%.1f MPH");
    const char *direction = "N/A";
    if (windSpeed == 0) {
        direction = "Calm";
    } else if (isfinite(windDirection) && windDirection >= 0 && windDirection <= 360) {
        const char *compass[] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                 "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
        direction = compass[static_cast<unsigned>((windDirection + 11.25f) / 22.5f) % 16];
    }
    strcpy(weather.windDirection, direction);
    return true;
}

bool fetchWeather(const char *station, Weather &weather) {
    JsonDocument filter;
    auto fields = filter["properties"].to<JsonObject>();
    fields["textDescription"] = true;
    filterObservation(fields, {"temperature", "dewpoint", "relativeHumidity", "windSpeed", "windDirection", "visibility"});
    JsonDocument observation;
    filter["geometry"]["coordinates"] = true;
    const String url = String("https://api.weather.gov/stations/") + station + "/observations/latest";
    if (!fetchJson(url, filter, observation) || !parseObservation(observation["properties"].as<JsonObjectConst>(), weather)) return false;
    weather.longitude = observation["geometry"]["coordinates"][0] | NAN;
    weather.latitude = observation["geometry"]["coordinates"][1] | NAN;
    return true;
}

bool fetchRecentWeather(const char *station, time_t now, WeatherHistory &recent) {
    constexpr time_t Window = 6 * 3600;
    const String url = String("https://api.weather.gov/stations/") + station + "/observations?limit=80";
    JsonDocument filter;
    filterObservation(filter["features"][0]["properties"].to<JsonObject>(), {"temperature", "relativeHumidity"});
    bool complete = true;
    for (time_t end = now; end > now - HistorySeconds; end -= Window) {
        const time_t start = end - Window;
        char utcStart[24], utcEnd[24];
        tm utc{};
        gmtime_r(&start, &utc);
        strftime(utcStart, sizeof(utcStart), "%Y-%m-%dT%H:%M:%SZ", &utc);
        gmtime_r(&end, &utc);
        strftime(utcEnd, sizeof(utcEnd), "%Y-%m-%dT%H:%M:%SZ", &utc);
        JsonDocument history;
        if (!fetchJson(url + "&start=" + utcStart + "&end=" + utcEnd, filter, history)) {
            complete = false;
            continue;
        }
        for (JsonObjectConst feature : history["features"].as<JsonArrayConst>()) {
            recent.add(historySample(feature["properties"].as<JsonObjectConst>()), now);
        }
    }
    return complete;
}

WeatherNames weatherNames(const char *station, const Weather &weather) {
    WeatherNames names{};
    const int conditionLength = 27 - static_cast<int>(strlen(station));
    snprintf(names.ssid[0], 33, ">> %s: %.*s", station, conditionLength, weather.conditions);
    auto fahrenheitLength = [](const char *text) {
        const char *separator = strstr(text, " (");
        return separator ? static_cast<int>(separator - text) : static_cast<int>(strlen(text));
    };
    snprintf(names.ssid[1], 33, ">> Temp %.*s | Dew %.*s", fahrenheitLength(weather.temperature), weather.temperature,
             fahrenheitLength(weather.dewpoint), weather.dewpoint);
    snprintf(names.ssid[2], 33, ">> Humidity: %s", weather.humidity);
    if (strcmp(weather.windDirection, "Calm") == 0) {
        strcpy(names.ssid[3], ">> Wind: Calm");
    } else {
        snprintf(names.ssid[3], 33, ">> Wind: %s %s", weather.windDirection, weather.windSpeed);
    }
    snprintf(names.ssid[4], 33, ">> Visibility: %s", weather.visibility);
    return names;
}
