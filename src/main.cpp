#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <time.h>

#include "beacons.h"
#include "display.h"
#include "weather.h"

namespace {
constexpr uint32_t RefreshInterval = 15 * 60 * 1000;
constexpr uint32_t RetryInterval = 60 * 1000;
constexpr uint32_t BeaconLifetime = 2 * 60 * 60 * 1000;
constexpr time_t EarliestValidTime = 1704067200;  // 2024-01-01 UTC.

struct Credentials {
    char ssid[33];
    char password[65];
};

struct FetchResult {
    bool success;
    Weather weather;
};

Preferences preferences;
Credentials credentials{};
QueueHandle_t fetchResults;
TaskHandle_t fetchTask;
Weather current{};
WeatherNames names{};
char serialLine[2048];
size_t serialUsed = 0;
bool serialOverflow = false;
bool haveWeather = false;
bool preview = false;
bool connected = false;
bool fetching = false;
bool fetchFailed = false;
bool redraw = true;
uint32_t lastReading = 0;
uint32_t nextFetch = 0;
uint32_t lastBeacon = 0;

void runWeatherFetch(void *) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        FetchResult result{};
        result.success = fetchWeather(result.weather);
        xQueueOverwrite(fetchResults, &result);
    }
}

void showWeather(const Weather &weather, bool fromUsb) {
    current = weather;
    names = weatherNames(weather);
    haveWeather = true;
    preview = fromUsb;
    lastReading = millis();
    redraw = true;
    Serial.printf("Weather observation %s (%s)\n", current.observed, fromUsb ? "USB preview" : "NWS HTTPS");
    for (const auto &ssid : names.ssid) {
        Serial.printf("SSID %s\n", ssid);
    }
}

bool configureWifi(JsonObjectConst request) {
    auto ssid = request["ssid"].as<JsonString>();
    auto password = request["password"].as<JsonString>();
    if (ssid.isNull() || password.isNull() || strlen(ssid.c_str()) != ssid.size() ||
        strlen(password.c_str()) != password.size() || ssid.size() < 1 || ssid.size() > 32 ||
        (password.size() != 0 && (password.size() < 8 || password.size() > 64))) {
        return false;
    }
    if (password.size() == 64 && strspn(password.c_str(), "0123456789abcdefABCDEF") != 64) {
        return false;
    }
    Credentials update{};
    memcpy(update.ssid, ssid.c_str(), ssid.size());
    memcpy(update.password, password.c_str(), password.size());
    return preferences.putBytes("wifi", &update, sizeof(update)) == sizeof(update);
}

void handleSerialLine() {
    JsonDocument request;
    if (deserializeJson(request, serialLine)) {
        Serial.println("FIELD ERROR: invalid request");
        return;
    }
    const char *command = request["command"] | "";
    if (strcmp(command, "status") == 0) {
        Serial.printf("STATUS wifi=%s observation=%s source=%s beacon_rounds=%lu radio=%s\n",
                      connected ? "connected" : credentials.ssid[0] ? "connecting" : "unconfigured",
                      haveWeather ? current.observed : "none", preview ? "usb" : haveWeather ? "nws" : "none",
                      weatherBeaconRounds(), WiFi.getMode() == WIFI_STA ? "station-only" : "unexpected-mode");
    } else if (strcmp(command, "screenshot") == 0) {
        beginScreenshot();
    } else if (strcmp(command, "wifi") == 0) {
        if (!configureWifi(request.as<JsonObjectConst>())) {
            Serial.println("FIELD ERROR: Wi-Fi details invalid or could not be saved");
            return;
        }
        Serial.println("WIFI SAVED");
        Serial.flush();
        ESP.restart();
    } else if (strcmp(command, "preview") == 0) {
        Weather weather{};
        if (!credentials.ssid[0] && parseObservation(request["properties"].as<JsonObjectConst>(), weather)) {
            showWeather(weather, true);
        } else {
            Serial.println("FIELD ERROR: preview needs a valid observation and unconfigured Wi-Fi");
        }
    } else {
        Serial.println("FIELD ERROR: unknown command");
    }
}

void readSerial() {
    while (Serial.available()) {
        char byte = Serial.read();
        if (byte == '\n') {
            if (serialOverflow) {
                Serial.println("FIELD ERROR: request too long");
            } else if (serialUsed) {
                serialLine[serialUsed] = '\0';
                handleSerialLine();
                memset(serialLine, 0, serialUsed);
            }
            serialUsed = 0;
            serialOverflow = false;
        } else if (serialUsed + 1 < sizeof(serialLine)) {
            serialLine[serialUsed++] = byte;
        } else {
            serialOverflow = true;
        }
    }
}

const char *displayStatus(bool advertising) {
    if (preview) return advertising ? "USB preview   |   7 weather SSIDs" : "USB preview expired";
    if (!credentials.ssid[0]) return "Set up Wi-Fi over USB";
    if (!connected) return haveWeather ? "Wi-Fi offline   |   Last reading" : "Joining Wi-Fi";
    if (fetchFailed) return haveWeather ? "Retrying NOAA   |   Last reading" : "NOAA unavailable   |   Retrying";
    if (haveWeather) return advertising ? "7 weather SSIDs   |   NOAA" : "Last reading   |   SSIDs paused";
    return time(nullptr) < EarliestValidTime ? "Setting clock" : "Fetching NOAA observation";
}
}

void setup() {
    Serial.setTxBufferSize(2048);
    Serial.begin(115200);
    beginDisplay();
    preferences.begin("wifiweather", false);
    if (preferences.getBytesLength("wifi") == sizeof(credentials)) {
        preferences.getBytes("wifi", &credentials, sizeof(credentials));
        credentials.ssid[sizeof(credentials.ssid) - 1] = '\0';
        credentials.password[sizeof(credentials.password) - 1] = '\0';
    }

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    beginWeatherBeacons();
    if (credentials.ssid[0]) {
        WiFi.setMinSecurity(credentials.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN);
        WiFi.begin(credentials.ssid, credentials.password);
    } else {
        esp_wifi_set_channel(6, WIFI_SECOND_CHAN_NONE);
    }
    fetchResults = xQueueCreate(1, sizeof(FetchResult));
    if (fetchResults) {
        xTaskCreate(runWeatherFetch, "weatherFetch", 12288, nullptr, 1, &fetchTask);
    }
    Serial.println("WiFiWeather ready");
}

void loop() {
    readSerial();
    uint32_t now = millis();
    bool online = WiFi.status() == WL_CONNECTED;
    if (online != connected) {
        connected = online;
        redraw = true;
        if (connected) {
            Serial.printf("Wi-Fi connected on channel %d\n", WiFi.channel());
            configTime(0, 0, "time.google.com", "pool.ntp.org");
            nextFetch = now;
        }
    }

    FetchResult result;
    if (fetchResults && xQueueReceive(fetchResults, &result, 0)) {
        fetchFailed = !result.success;
        fetching = false;
        redraw = true;
        nextFetch = now + (result.success ? RefreshInterval : RetryInterval);
        if (result.success) {
            showWeather(result.weather, false);
            now = millis();
        }
    }
    if (fetchTask && connected && !fetching && time(nullptr) >= EarliestValidTime && int32_t(now - nextFetch) >= 0) {
        fetching = true;
        redraw = true;
        xTaskNotifyGive(fetchTask);
    }

    bool advertising = haveWeather && now - lastReading < BeaconLifetime;
    if (advertising && now - lastBeacon >= WeatherBeaconSpacingMs) {
        sendNextWeatherBeacon(names);
        lastBeacon = now;
    }
    const char *status = displayStatus(advertising);
    static const char *previousStatus = nullptr;
    if (!streamScreenshot() && (redraw || status != previousStatus)) {
        drawDisplay(haveWeather ? &current : nullptr, status, advertising);
        previousStatus = status;
        redraw = false;
    }
    delay(5);
}
