#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <time.h>

#include "beacons.h"
#include "clock.h"
#include "display.h"
#include "touch.h"
#include "version.h"
#include "weather.h"

namespace {
constexpr uint32_t RefreshInterval = 15 * 60 * 1000;
constexpr uint32_t RetryInterval = 60 * 1000;
constexpr uint32_t BeaconLifetime = 2 * 60 * 60 * 1000;
constexpr uint8_t MinimumBrightness = 32;

struct Credentials {
    char ssid[33];
    char password[65];
};

struct Settings {
    Credentials wifi;
    char station[StationCodeLength + 1];
    char timezone[48];
    char timezoneRule[96];
};

struct FetchResult {
    bool success;
    Weather weather;
};

struct StoredHistory {
    char station[StationCodeLength + 1];
    WeatherHistory history;
};

Preferences preferences;
Settings settings{};
StoredHistory savedHistory{};
Appearance appearance{};
Page page = Page::Now;
bool menuOpen = false;
QueueHandle_t fetchResults;
QueueHandle_t historyResults;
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
    bool historyFetched = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        FetchResult result{};
        result.success = fetchWeather(settings.station, result.weather);
        xQueueOverwrite(fetchResults, &result);
        if (result.success && historyResults && !historyFetched) {
            WeatherHistory recent{};
            historyFetched = fetchRecentWeather(settings.station, time(nullptr), recent);
            xQueueOverwrite(historyResults, &recent);
        }
    }
}

void showWeather(const Weather &weather, bool fromUsb) {
    current = weather;
    names = weatherNames(settings.station, weather);
    haveWeather = true;
    preview = fromUsb;
    lastReading = millis();
    redraw = true;
    char observed[36];
    formatLocalTime(observed, sizeof(observed), current.sample.observed, "%m/%d/%Y %I:%M %p %Z");
    Serial.printf("Weather observation %s (%s)\n", observed, fromUsb ? "USB preview" : "NWS HTTPS");
    for (const auto &ssid : names.ssid) {
        Serial.printf("SSID %s\n", ssid);
    }
}

void persistHistory() {
    if (preferences.putBytes("history", &savedHistory, sizeof(savedHistory)) != sizeof(savedHistory)) {
        Serial.println("Could not save weather history");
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
    const size_t length = preferences.getBytesLength("settings");
    if (length == sizeof(settings) || length == offsetof(Settings, timezone)) {
        preferences.getBytes("settings", &settings, length);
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
    settings.timezone[sizeof(settings.timezone) - 1] = '\0';
    settings.timezoneRule[sizeof(settings.timezoneRule) - 1] = '\0';
    if (!settings.timezone[0] || !settings.timezoneRule[0]) {
        strcpy(settings.timezone, "UTC");
        strcpy(settings.timezoneRule, "UTC0");
    }
    setenv("TZ", settings.timezoneRule, 1);
    tzset();

    if (preferences.getBytesLength("history") == sizeof(savedHistory)) {
        preferences.getBytes("history", &savedHistory, sizeof(savedHistory));
    }
    if (strncmp(savedHistory.station, settings.station, sizeof(savedHistory.station)) != 0) savedHistory = {};
    strcpy(savedHistory.station, settings.station);

    appearance = theme(0, 255);
    if (preferences.getBytesLength("appearance") == sizeof(appearance)) {
        preferences.getBytes("appearance", &appearance, sizeof(appearance));
        appearance.brightness = max(MinimumBrightness, appearance.brightness);
    }
    setDisplayBrightness(appearance.brightness);
}

bool readTimezone(JsonObjectConst request, Settings &update) {
    JsonString name = request["timezone"].as<JsonString>();
    JsonString rule = request["timezone_rule"].as<JsonString>();
    const char *allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_+-./<>,:";
    if (name.isNull() || rule.isNull() || name.size() == 0 || rule.size() == 0 ||
        name.size() >= sizeof(update.timezone) || rule.size() >= sizeof(update.timezoneRule) ||
        strspn(name.c_str(), allowed) != name.size() || strspn(rule.c_str(), allowed) != rule.size() ||
        rule.c_str()[0] == ':' || strchr(rule.c_str(), ',') == rule.c_str()) return false;
    strcpy(update.timezone, name.c_str());
    strcpy(update.timezoneRule, rule.c_str());
    return true;
}

void saveSettings(JsonObjectConst request, const char *command) {
    Settings update = settings;
    const bool changeWifi = strcmp(command, "wifi") == 0;
    const bool changeTimezone = strcmp(command, "timezone") == 0;
    if (changeWifi && !readWifiCredentials(request, update.wifi)) {
        Serial.println("FIELD ERROR: invalid Wi-Fi details");
        return;
    }
    JsonVariantConst station = request["station"];
    if (strcmp(command, "station") == 0 || !station.isNull()) {
        JsonString code = station.as<JsonString>();
        if (!normalizeStation(code.c_str(), code.size(), update.station)) {
            Serial.println("FIELD ERROR: station code must contain 1 to 16 ASCII letters or digits");
            return;
        }
    }
    if ((changeTimezone || !request["timezone"].isNull()) && !readTimezone(request, update)) {
        Serial.println("FIELD ERROR: invalid time zone");
        return;
    }
    if (preferences.putBytes("settings", &update, sizeof(update)) != sizeof(update)) {
        Serial.println("FIELD ERROR: could not save board settings");
        return;
    }
    Serial.println(changeWifi ? "WIFI SAVED" : changeTimezone ? "TIMEZONE SAVED" : "STATION SAVED");
    Serial.flush();
    ESP.restart();
}

bool saveAppearance(const Appearance &update) {
    if (preferences.putBytes("appearance", &update, sizeof(update)) != sizeof(update)) return false;
    appearance = update;
    setDisplayBrightness(appearance.brightness);
    redraw = true;
    return true;
}

uint32_t rgb888(uint16_t color) {
    uint32_t red = color >> 11, green = (color >> 5) & 63, blue = color & 31;
    return (((red << 3) | (red >> 2)) << 16) | (((green << 2) | (green >> 4)) << 8) | (blue << 3) | (blue >> 2);
}

bool readColor(JsonVariantConst color, uint16_t &target) {
    if (color.isNull()) return true;
    if (!color.is<uint32_t>() || color.as<uint32_t>() > 0xffffff) return false;
    uint32_t value = color.as<uint32_t>();
    target = ((value & 0xf80000) >> 8) | ((value & 0x00fc00) >> 5) | ((value & 0x0000f8) >> 3);
    return true;
}

const char *pageName(Page selected) {
    constexpr const char *names[] = {"now", "history", "moon", "settings", "about"};
    return names[static_cast<int>(selected)];
}

void showPage(Page selected) {
    page = selected;
    menuOpen = false;
    redraw = true;
}

void setMenuOpen(bool value) {
    menuOpen = value;
    redraw = true;
}

void handleTap(const TouchPoint &tap) {
    if (menuOpen) {
        Page selected;
        if (pageAtMenuPosition(tap.x, tap.y, selected)) {
            showPage(selected);
        } else if (tap.y < MenuTop || (tap.y < MenuTop + 35 && tap.x >= 265)) {
            setMenuOpen(false);
        }
        return;
    }
    if (tap.y >= MenuEdgeTop) {
        setMenuOpen(true);
        return;
    }
    if (page != Page::Settings || tap.x < 12 || tap.x > 307) return;
    if (tap.y >= ThemesTop && tap.y < ThemesTop + 32) {
        saveAppearance(theme((tap.x - 12) / 76, appearance.brightness));
    } else if (tap.y >= BrightnessTop && tap.y < BrightnessTop + 28) {
        Appearance update = appearance;
        update.brightness = constrain(int(appearance.brightness) + (tap.x < 160 ? -32 : 32), MinimumBrightness, 255);
        saveAppearance(update);
    } else if (tap.y >= RefreshTop && tap.y < RefreshTop + 26 && connected && !fetching) {
        nextFetch = millis();
        showPage(Page::Now);
    }
}

void handleTouch() {
    static TouchPoint start{};
    static bool openedWhileDragging = false;
    static int travel = 0;
    TouchPoint point;
    const TouchEvent event = readTouch(point);
    if (event == TouchEvent::None) return;
    if (event == TouchEvent::Pressed) {
        start = point;
        openedWhileDragging = false;
        travel = 0;
        return;
    }

    const int dx = point.x - start.x;
    const int dy = point.y - start.y;
    travel = max(travel, max(abs(dx), abs(dy)));
    if (openedWhileDragging) return;
    if (!menuOpen && start.y >= MenuEdgeTop - 18 && -dy >= 38 && -dy > abs(dx) + 8) {
        setMenuOpen(true);
        openedWhileDragging = true;
        return;
    }
    if (event != TouchEvent::Released) return;

    if (travel <= 18) {
        handleTap(point);
    } else if (menuOpen && dy >= 38 && dy > abs(dx) + 8) {
        setMenuOpen(false);
    } else if (!menuOpen && abs(dx) >= 52 && abs(dx) > abs(dy) + 12) {
        const int step = dx < 0 ? 1 : PageCount - 1;
        showPage(static_cast<Page>((static_cast<int>(page) + step) % PageCount));
    }
}

void handleSerialLine() {
    JsonDocument request;
    if (deserializeJson(request, serialLine)) {
        Serial.println("FIELD ERROR: invalid request");
        return;
    }
    const char *command = request["command"] | "";
    if (strcmp(command, "status") == 0) {
        char observed[36] = "none";
        if (haveWeather) formatLocalTime(observed, sizeof(observed), current.sample.observed, "%m/%d/%YT%H:%M:%S%z");
        Serial.printf("STATUS wifi=%s observation=%s source=%s beacon_rounds=%lu radio=%s station=%s timezone=%s "
                      "page=%s history=%u background=%06lX text=%06lX accent=%06lX version=%s menu=%s\n",
                      connected ? "connected" : settings.wifi.ssid[0] ? "connecting" : "unconfigured",
                      observed, preview ? "usb" : haveWeather ? "nws" : "none",
                      weatherBeaconRounds(), WiFi.getMode() == WIFI_STA ? "station-only" : "unexpected-mode",
                      settings.station, settings.timezone, pageName(page), savedHistory.history.count(time(nullptr)),
                      static_cast<unsigned long>(rgb888(appearance.background)), static_cast<unsigned long>(rgb888(appearance.text)),
                      static_cast<unsigned long>(rgb888(appearance.accent)), FirmwareVersion, menuOpen ? "shown" : "hidden");
    } else if (strcmp(command, "screenshot") == 0) {
        beginScreenshot();
    } else if (strcmp(command, "wifi") == 0 || strcmp(command, "station") == 0 || strcmp(command, "timezone") == 0) {
        saveSettings(request.as<JsonObjectConst>(), command);
    } else if (strcmp(command, "colors") == 0) {
        Appearance update = appearance;
        if (readColor(request["background"], update.background) && readColor(request["text"], update.text) &&
            readColor(request["accent"], update.accent) && saveAppearance(update)) {
            Serial.println("COLORS SAVED");
        } else {
            Serial.println("FIELD ERROR: invalid colors or could not save appearance");
        }
    } else if (strcmp(command, "page") == 0) {
        const char *requested = request["page"] | "";
        if (strcmp(requested, "menu") == 0) {
            setMenuOpen(true);
            Serial.println("PAGE menu");
            return;
        }
        for (int index = 0; index < PageCount; ++index) {
            Page target = static_cast<Page>(index);
            if (strcmp(requested, pageName(target)) == 0) {
                showPage(target);
                Serial.printf("PAGE %s\n", requested);
                return;
            }
        }
        Serial.println("FIELD ERROR: unknown page");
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
    if (preview) return advertising ? "USB preview   |   5 weather SSIDs" : "USB preview expired";
    if (!settings.wifi.ssid[0]) return "Set up Wi-Fi over USB";
    if (!connected) return haveWeather ? "Wi-Fi offline   |   Last reading" : "Joining Wi-Fi";
    if (fetchFailed) return haveWeather ? "Retrying NOAA   |   Last reading" : "NOAA unavailable   |   Retrying";
    if (haveWeather) return advertising ? "5 weather SSIDs   |   NOAA" : "Last reading   |   SSIDs paused";
    return time(nullptr) < EarliestValidTime ? "Setting clock" : "Fetching NOAA observation";
}
}

void setup() {
    Serial.setTxBufferSize(2048);
    Serial.begin(115200);
    beginDisplay();
    loadSettings();
    beginTouch();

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
    historyResults = xQueueCreate(1, sizeof(WeatherHistory));
    if (fetchResults) {
        xTaskCreate(runWeatherFetch, "weatherFetch", 12288, nullptr, 1, &fetchTask);
    }
    Serial.println("WiFiWeather ready");
}

void loop() {
    readSerial();
    handleTouch();
    uint32_t now = millis();
    bool online = WiFi.status() == WL_CONNECTED;
    if (online != connected) {
        connected = online;
        redraw = true;
        if (connected) {
            Serial.printf("Wi-Fi connected on channel %d\n", WiFi.channel());
            configTzTime(settings.timezoneRule, "time.google.com", "pool.ntp.org");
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
            if (savedHistory.history.add(result.weather.sample, time(nullptr))) persistHistory();
            showWeather(result.weather, false);
            now = millis();
        }
    }
    WeatherHistory recent;
    if (historyResults && xQueueReceive(historyResults, &recent, 0)) {
        bool changed = false;
        const time_t collectedAt = time(nullptr);
        for (const auto &sample : recent.samples) changed |= savedHistory.history.add(sample, collectedAt);
        if (changed) {
            persistHistory();
            redraw = true;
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
    static time_t previousMinute = 0;
    const time_t wallTime = time(nullptr);
    const time_t displayTime = wallTime < EarliestValidTime && haveWeather ? current.sample.observed : wallTime;
    const time_t minute = displayTime / 60;
    if (!streamScreenshot()) {
        if (redraw || status != previousStatus) {
            drawDisplay({settings.station, settings.timezone, haveWeather ? &current : nullptr, savedHistory.history,
                         appearance, status, displayTime, page, menuOpen});
            previousStatus = status;
            redraw = false;
            previousMinute = minute;
        } else if (minute != previousMinute) {
            drawClock(displayTime);
            previousMinute = minute;
        }
    }
    delay(5);
}
