#include "weather.h"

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
}

bool parseObservation(JsonObjectConst properties, Weather &weather) {
    const char *observed = properties["timestamp"] | "";
    if (strlen(observed) < 20 || observed[4] != '-' || observed[7] != '-' || observed[10] != 'T') {
        return false;
    }

    const char *conditions = properties["textDescription"] | "";
    printableText(weather.conditions, sizeof(weather.conditions), *conditions ? conditions : "Conditions unavailable");
    char timestamp[sizeof(weather.observed)];
    printableText(timestamp, sizeof(timestamp), observed);
    snprintf(weather.observed, sizeof(weather.observed), "%.2s/%.2s/%.4s%.15s",
             timestamp + 5, timestamp + 8, timestamp, timestamp + 10);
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
    WiFiClientSecure tls;
    tls.setCACert(nwsRoot);
    tls.setHandshakeTimeout(8);
    HTTPClient http;
    http.setConnectTimeout(5000);
    http.setTimeout(5000);
    http.useHTTP10(true);
    http.setUserAgent("WiFiWeather/1.0 (https://github.com/RandomArray/wifiweather)");
    String url = String("https://api.weather.gov/stations/") + station + "/observations/latest";
    if (!http.begin(tls, url)) {
        return false;
    }
    http.addHeader("Accept", "application/geo+json");
    int response = http.GET();
    if (response != HTTP_CODE_OK) {
        Serial.printf("NWS request failed for %s (%d)\n", station, response);
        return false;
    }

    JsonDocument filter;
    auto fields = filter["properties"].to<JsonObject>();
    fields["timestamp"] = true;
    fields["textDescription"] = true;
    for (const char *field : {"temperature", "dewpoint", "relativeHumidity", "windSpeed", "windDirection", "visibility"}) {
        fields[field]["value"] = true;
        fields[field]["unitCode"] = true;
    }
    JsonDocument observation;
    auto error = deserializeJson(observation, http.getStream(), DeserializationOption::Filter(filter));
    if (error) {
        Serial.printf("NWS response failed (%s)\n", error.c_str());
        return false;
    }
    return parseObservation(observation["properties"].as<JsonObjectConst>(), weather);
}

WeatherNames weatherNames(const char *station, const Weather &weather) {
    WeatherNames names{};
    const int conditionLength = 19 - static_cast<int>(strlen(station));
    snprintf(names.ssid[0], 33, ">> %s Weather: %.*s", station, conditionLength, weather.conditions);
    snprintf(names.ssid[1], 33, ">> Temp: %s", weather.temperature);
    snprintf(names.ssid[2], 33, ">> Relative Humidity: %.10s", weather.humidity);
    snprintf(names.ssid[3], 33, ">> Dewpoint: %.19s", weather.dewpoint);
    if (strcmp(weather.windDirection, "Calm") == 0) {
        strcpy(names.ssid[4], ">> Wind: Calm");
    } else {
        snprintf(names.ssid[4], 33, ">> Wind: %s", weather.windSpeed);
    }
    snprintf(names.ssid[5], 33, ">> Wind Direction: %s", weather.windDirection);
    snprintf(names.ssid[6], 33, ">> Visibility: %s", weather.visibility);
    return names;
}
