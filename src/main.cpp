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

struct Settings {
    Credentials wifi;
    char station[StationCodeLength + 1];
};

struct FetchResult {
    bool success;
    Weather weather;
};

Preferences preferences;
Settings settings{};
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
        result.success = fetchWeather(settings.station, result.weather);
        xQueueOverwrite(fetchResults, &result);
    }
}

void showWeather(const Weather &weather, bool fromUsb) {
    current = weather;
    names = weatherNames(settings.station, weather);
    haveWeather = true;
    preview = fromUsb;
    lastReading = millis();
    redraw = true;
    Serial.printf("Weather observation %s (%s)\n", current.observed, fromUsb ? "USB preview" : "NWS HTTPS");
    for (const auto &ssid : names.ssid) {
        Serial.printf("SSID %s\n", ssid);
    }
}

bool readWifiCredentials(JsonObjectConst request, Credentials &wifi) {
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
    wifi = {};
    memcpy(wifi.ssid, ssid.c_str(), ssid.size());
    memcpy(wifi.password, password.c_str(), password.size());
    return true;
}

bool normalizeStation(const char *code, size_t length, char *out) {
    if (!code || length == 0 || length > StationCodeLength) {
        return false;
    }
    for (size_t index = 0; index < length; ++index) {
        char letter = code[index];
        if (letter >= 'a' && letter <= 'z') {
            letter += 'A' - 'a';
        }
        if (!(letter >= 'A' && letter <= 'Z') && !(letter >= '0' && letter <= '9')) {
            return false;
        }
        out[index] = letter;
    }
    out[length] = '\0';
    return true;
}

void loadSettings() {
    preferences.begin("wifiweather", false);
    if (preferences.getBytesLength("settings") == sizeof(settings)) {
        preferences.getBytes("settings", &settings, sizeof(settings));
    } else if (preferences.getBytesLength("wifi") == sizeof(settings.wifi)) {
        // Firmware v0.1.0 stored the Wi-Fi credentials alone.
        preferences.getBytes("wifi", &settings.wifi, sizeof(settings.wifi));
    }
    settings.wifi.ssid[sizeof(settings.wifi.ssid) - 1] = '\0';
    settings.wifi.password[sizeof(settings.wifi.password) - 1] = '\0';
    settings.station[StationCodeLength] = '\0';
    if (!normalizeStation(settings.station, strlen(settings.station), settings.station)) {
        strcpy(settings.station, DefaultStation);
    }
}

void saveSettings(JsonObjectConst request, bool changeWifi) {
    Settings update = settings;
    if (changeWifi && !readWifiCredentials(request, update.wifi)) {
        Serial.println("FIELD ERROR: invalid Wi-Fi details");
        return;
    }
    JsonVariantConst station = request["station"];
    if (!changeWifi || !station.isNull()) {
        JsonString code = station.as<JsonString>();
        if (!normalizeStation(code.c_str(), code.size(), update.station)) {
            Serial.println("FIELD ERROR: station code must contain 1 to 16 ASCII letters or digits");
            return;
        }
    }
    if (preferences.putBytes("settings", &update, sizeof(update)) != sizeof(update)) {
        Serial.println("FIELD ERROR: could not save board settings");
        return;
    }
    Serial.println(changeWifi ? "WIFI SAVED" : "STATION SAVED");
    Serial.flush();
    ESP.restart();
}

void handleSerialLine() {
    JsonDocument request;
    if (deserializeJson(request, serialLine)) {
        Serial.println("FIELD ERROR: invalid request");
        return;
    }
    const char *command = request["command"] | "";
    if (strcmp(command, "status") == 0) {
        Serial.printf("STATUS wifi=%s observation=%s source=%s beacon_rounds=%lu radio=%s station=%s\n",
                      connected ? "connected" : settings.wifi.ssid[0] ? "connecting" : "unconfigured",
                      haveWeather ? current.observed : "none", preview ? "usb" : haveWeather ? "nws" : "none",
                      weatherBeaconRounds(), WiFi.getMode() == WIFI_STA ? "station-only" : "unexpected-mode",
                      settings.station);
    } else if (strcmp(command, "screenshot") == 0) {
        beginScreenshot();
    } else if (strcmp(command, "wifi") == 0) {
        saveSettings(request.as<JsonObjectConst>(), true);
    } else if (strcmp(command, "station") == 0) {
        saveSettings(request.as<JsonObjectConst>(), false);
    } else if (strcmp(command, "preview") == 0) {
        Weather weather{};
        const char *station = request["station"] | DefaultStation;
        if (!settings.wifi.ssid[0] && strcmp(station, settings.station) == 0 &&
            parseObservation(request["properties"].as<JsonObjectConst>(), weather)) {
            showWeather(weather, true);
        } else {
            Serial.println("FIELD ERROR: preview needs a valid observation for the saved station and unconfigured Wi-Fi");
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
    if (!settings.wifi.ssid[0]) return "Set up Wi-Fi over USB";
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
    loadSettings();

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    beginWeatherBeacons();
    if (settings.wifi.ssid[0]) {
        WiFi.setMinSecurity(settings.wifi.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN);
        WiFi.begin(settings.wifi.ssid, settings.wifi.password);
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
        drawDisplay(settings.station, haveWeather ? &current : nullptr, status, advertising);
        previousStatus = status;
        redraw = false;
    }
    delay(5);
}
