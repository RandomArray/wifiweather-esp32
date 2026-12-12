#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_heap_caps.h>
#include <time.h>

#include "beacons.h"
#include "clock.h"
#include "display.h"
#include "touch.h"
#include "version.h"
#include "weather.h"
#include "solar_cache.h"
#include "wifi_networks.h"

namespace {
constexpr uint32_t RefreshInterval = 15 * 60 * 1000;
constexpr uint32_t RetryInterval = 60 * 1000;
constexpr uint32_t BeaconLifetime = 2 * 60 * 60 * 1000;
constexpr uint8_t MinimumBrightness = 32;
constexpr uint32_t WeatherRequest = 1;
constexpr uint32_t OnlineRequestReady = 2;

enum class WifiTrialStage { None, Disconnecting, Connecting };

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

struct StoredWeather {
    char station[StationCodeLength + 1];
    Weather weather;
};

Preferences preferences;
Settings settings{};
StoredHistory savedHistory{};
Appearance appearance{};
SlideshowSettings slideshow{};
CycleTimer cycle;
bool touchActive = false;
Page page = Page::Now;
bool menuOpen = false;
QueueHandle_t fetchResults;
QueueHandle_t historyResults;
QueueHandle_t onlineRequests;
QueueHandle_t onlineResults;
TaskHandle_t fetchTask;
SetupUi setupUi;
SolarFrame solarFrame{};
unsigned solarBand = 0;
bool solarPending = false;
const char *solarStatus = nullptr;
uint32_t nextImage[SolarBandCount]{};
bool checkedImage[SolarBandCount]{};
int loadedBand = -1;
uint32_t nextMetrics = 0;
bool checkedMetrics = false;
unsigned solarImageRequests = 0;
unsigned solarMetricsRequests = 0;
unsigned solarCacheHits = 0;
SatelliteFrame satelliteFrame{};
bool satellitePending = false;
bool satelliteFit = false;
bool checkedSatellite = false;
bool satelliteUnavailable = false;
uint32_t nextSatellite = 0;
unsigned satelliteRequests = 0;
unsigned satelliteCacheHits = 0;
const char *satelliteStatus = nullptr;
RadarFrame radarFrame{};
bool radarPending = false;
bool radarZoom = false;
bool checkedRadar = false;
bool radarUnavailable = false;
uint32_t nextRadar = 0;
unsigned radarRequests = 0;
unsigned radarCacheHits = 0;
const char *radarStatus = nullptr;
bool solarFull = false;
Credentials trialWifi{};
bool trialSaved = false;
WifiTrialStage wifiTrial = WifiTrialStage::None;
uint32_t trialDeadline = 0;
KnownNetworks known{};
WifiLink link;
volatile uint32_t disconnectedAt = 0;
bool restoredWeather = false;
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
        uint32_t events = 0;
        xTaskNotifyWait(0, UINT32_MAX, &events, portMAX_DELAY);
        if (events & OnlineRequestReady) {
            OnlineRequest request;
            while (xQueueReceive(onlineRequests, &request, 0)) {
                OnlineResult result{};
                queryOnline(request, result);
                xQueueSend(onlineResults, &result, portMAX_DELAY);
            }
        }
        if (!(events & WeatherRequest)) continue;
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

bool queueOnline(const OnlineRequest &request) {
    if (!fetchTask || !onlineRequests || !onlineResults || !xQueueSend(onlineRequests, &request, 0)) return false;
    xTaskNotify(fetchTask, OnlineRequestReady, eSetBits);
    return true;
}

uint32_t cacheDeadline(time_t fetched, uint32_t interval, uint32_t now) {
    return refreshDeadline(fetched >= EarliestValidTime ? fetched : 0, time(nullptr), interval, now);
}

void serviceSolar(uint32_t now) {
    if (page != Page::Solar) return;
    if (loadedBand != int(solarBand)) {
        free(solarFrame.jpeg);
        solarFrame.jpeg = nullptr;
        solarFrame.size = 0;
        solarFrame.band = solarBand;
        solarFrame.fetched = 0;
        if (loadSolarImage(solarBand, solarFrame)) ++solarCacheHits;
        loadedBand = solarBand;
        solarStatus = nullptr;
        redraw = true;
    }
    if (!connected || time(nullptr) < EarliestValidTime) {
        const char *notice = connected ? "Waiting for clock" : solarFrame.jpeg ? "Offline / cached" : "Wi-Fi offline";
        if (solarStatus != notice) redraw = true;
        solarStatus = notice;
        return;
    }
    if (!checkedImage[solarBand]) {
        nextImage[solarBand] = cacheDeadline(solarFrame.fetched, SolarImageInterval, now);
        checkedImage[solarBand] = true;
    }
    if (!checkedMetrics) {
        nextMetrics = cacheDeadline(solarFrame.metricsFetched, SolarMetricsInterval, now);
        checkedMetrics = true;
    }
    if (solarPending || wifiTrial != WifiTrialStage::None) return;
    OnlineRequest request{};
    request.kind = OnlineKind::Solar;
    request.band = solarBand;
    request.image = int32_t(now - nextImage[solarBand]) >= 0;
    request.metrics = int32_t(now - nextMetrics) >= 0;
    if (!request.image && !request.metrics) return;
    if (queueOnline(request)) {
        solarPending = true;
        solarImageRequests += request.image;
        solarMetricsRequests += request.metrics;
        solarStatus = request.image ? "Updating image..." : "Updating NOAA...";
    } else {
        if (request.image) nextImage[solarBand] = now + 5000;
        if (request.metrics) nextMetrics = now + 5000;
        solarStatus = "Try again shortly";
    }
    redraw = true;
}

void serviceSatellite(uint32_t now) {
    if (page != Page::Satellite) return;
    const char *notice = nullptr;
    if (!solarCacheAvailable()) notice = "Image cache unavailable";
    else if (!connected) notice = satelliteFrame.size ? "Offline / cached" : "Wi-Fi offline";
    else if (time(nullptr) < EarliestValidTime) notice = "Waiting for clock";
    if (notice) {
        if (satelliteStatus != notice) redraw = true;
        satelliteStatus = notice;
        satelliteUnavailable = true;
        return;
    }
    if (satelliteUnavailable) {
        satelliteUnavailable = false;
        satelliteStatus = nullptr;
        redraw = true;
    }
    if (!checkedSatellite) {
        nextSatellite = cacheDeadline(satelliteFrame.fetched, SatelliteImageInterval, now);
        checkedSatellite = true;
    }
    if (satellitePending || wifiTrial != WifiTrialStage::None || int32_t(now - nextSatellite) < 0) return;
    OnlineRequest request{};
    request.kind = OnlineKind::Satellite;
    strcpy(request.query, settings.station);
    request.region = satelliteFrame.region;
    request.place.latitude = haveWeather ? current.latitude : NAN;
    request.place.longitude = haveWeather ? current.longitude : NAN;
    satellitePending = queueOnline(request);
    if (satellitePending) ++satelliteRequests;
    else nextSatellite = now + 5000;
    satelliteStatus = satellitePending ? "Updating NOAA image..." : "Network busy; retrying";
    redraw = true;
}

void serviceRadar(uint32_t now) {
    if (page != Page::Radar) return;
    const char *notice = nullptr;
    if (!solarCacheAvailable()) notice = "Image cache unavailable";
    else if (!connected) notice = radarFrame.size ? "Offline / cached" : "Wi-Fi offline";
    else if (time(nullptr) < EarliestValidTime) notice = "Waiting for clock";
    if (notice) {
        if (radarStatus != notice) redraw = true;
        radarStatus = notice;
        radarUnavailable = true;
        return;
    }
    if (radarUnavailable) {
        radarUnavailable = false;
        radarStatus = nullptr;
        redraw = true;
    }
    if (!checkedRadar) {
        nextRadar = cacheDeadline(radarFrame.fetched, RadarImageInterval, now);
        checkedRadar = true;
    }
    if (radarPending || wifiTrial != WifiTrialStage::None || int32_t(now - nextRadar) < 0) return;
    OnlineRequest request{};
    request.kind = OnlineKind::Radar;
    strcpy(request.query, settings.station);
    strcpy(request.site, radarFrame.site);
    request.place.latitude = haveWeather ? current.latitude : NAN;
    request.place.longitude = haveWeather ? current.longitude : NAN;
    radarPending = queueOnline(request);
    if (radarPending) ++radarRequests;
    else nextRadar = now + 5000;
    radarStatus = radarPending ? "Updating NWS radar..." : "Network busy; retrying";
    redraw = true;
}

void receiveOnline(uint32_t now) {
    OnlineResult result;
    while (onlineResults && xQueueReceive(onlineResults, &result, 0)) {
        if (result.kind == OnlineKind::Radar) {
            radarPending = false;
            radarStatus = result.error;
            nextRadar = now + (result.error ? SolarRetryInterval : RadarImageInterval);
            if (!result.error) radarFrame = result.radar;
            // Keep the resolved site even when the image failed so retries skip the points lookup.
            else if (result.radar.site[0]) strcpy(radarFrame.site, result.radar.site);
            redraw = true;
            continue;
        }
        if (result.kind == OnlineKind::Satellite) {
            satellitePending = false;
            satelliteStatus = result.error;
            nextSatellite = now + (result.error ? SolarRetryInterval : SatelliteImageInterval);
            if (!result.error) satelliteFrame = result.satellite;
            redraw = true;
            continue;
        }
        if (result.kind != OnlineKind::Solar) {
            setupUi.receive(result);
            redraw = true;
            continue;
        }
        solarPending = false;
        bool cacheSaved = true;
        if (result.imageRequested) {
            nextImage[result.solar.band] = now + (result.solar.jpeg ? SolarImageInterval : SolarRetryInterval);
            if (result.solar.jpeg) cacheSaved = saveSolarImage(result.solar);
        }
        if (result.solar.jpeg) {
            if (result.solar.band == solarBand && loadedBand == int(solarBand)) {
                free(solarFrame.jpeg);
                solarFrame.jpeg = result.solar.jpeg;
                solarFrame.size = result.solar.size;
                solarFrame.band = result.solar.band;
                solarFrame.fetched = result.solar.fetched;
            } else {
                free(result.solar.jpeg);
            }
        }
        if (result.solar.kpTime) {
            solarFrame.kp = result.solar.kp;
            solarFrame.kpTime = result.solar.kpTime;
        }
        if (result.solar.flareTime) {
            solarFrame.flareTime = result.solar.flareTime;
            strcpy(solarFrame.flare, result.solar.flare);
        }
        if (result.metricsRequested) {
            nextMetrics = now + (result.solar.metricsFetched ? SolarMetricsInterval : SolarRetryInterval);
            if (result.solar.metricsFetched) {
                solarFrame.metricsFetched = result.solar.metricsFetched;
                cacheSaved = saveSolarMetrics(solarFrame) && cacheSaved;
            }
        }
        solarStatus = !cacheSaved ? "Cache write failed" :
                      result.imageRequested && result.solar.band != solarBand ? nullptr : result.error;
        redraw = true;
    }
}

void showWeather(const Weather &weather, bool fromUsb) {
    current = weather;
    names = weatherNames(settings.station, weather);
    haveWeather = true;
    preview = fromUsb;
    restoredWeather = false;
    lastReading = millis();
    if (!fromUsb) {
        StoredWeather stored{};
        strcpy(stored.station, settings.station);
        stored.weather = weather;
        if (preferences.putBytes("lastwx", &stored, sizeof(stored)) != sizeof(stored)) {
            Serial.println("Could not save last observation");
        }
    }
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

bool storeSettings(const Settings &update) {
    return preferences.putBytes("settings", &update, sizeof(update)) == sizeof(update);
}

void beginWifi(const Credentials &wifi) {
    if (!wifi.ssid[0]) {
        esp_wifi_set_channel(6, WIFI_SECOND_CHAN_NONE);
        return;
    }
    WiFi.setMinSecurity(wifi.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN);
    WiFi.begin(wifi.ssid, wifi.password);
}

void syncSavedNetworks() {
    setupUi.savedCount = known.count;
    for (unsigned i = 0; i < KnownNetworkLimit; ++i) {
        strcpy(setupUi.saved[i], i < known.count ? known.list[i].ssid : "");
    }
    redraw = true;
}

bool storeKnown(const KnownNetworks &update) {
    if (preferences.putBytes("networks", &update, sizeof(update)) != sizeof(update)) {
        Serial.println("Could not save Wi-Fi networks");
        return false;
    }
    known = update;
    syncSavedNetworks();
    return true;
}

void startWifiTrial(const Credentials &candidate, bool saved) {
    if (setupUi.scanning) {
        setupUi.notice = "Wait for the Wi-Fi scan to finish.";
        return;
    }
    trialWifi = candidate;
    trialSaved = saved;
    memset(setupUi.input, 0, sizeof(setupUi.input));
    setupUi.passwordVisible = false;
    setupUi.busy = true;
    setupUi.notice = "Testing connection...";
    link.reset();
    WiFi.disconnect(false, false);
    wifiTrial = WifiTrialStage::Disconnecting;
    trialDeadline = millis() + 3500;
}

void startTypedWifiTrial() {
    size_t length = strlen(setupUi.input);
    if (length == 64 && strspn(setupUi.input, "0123456789abcdefABCDEF") != 64) {
        setupUi.notice = "Use up to 63 chars or a 64-digit hex key.";
        return;
    }
    Credentials candidate{};
    strcpy(candidate.ssid, setupUi.network);
    strcpy(candidate.password, setupUi.input);
    startWifiTrial(candidate, false);
}

// The reconnect policy takes over again and rejoins the best saved network.
void failWifiTrial(const char *failure) {
    Serial.println(failure);
    memset(&trialWifi, 0, sizeof(trialWifi));
    WiFi.disconnect(false, false);
    wifiTrial = WifiTrialStage::None;
    setupUi.busy = false;
    setupUi.notice = failure;
    link.reset();
    redraw = true;
}

void serviceWifiTrial(uint32_t now) {
    if (wifiTrial == WifiTrialStage::None) return;
    if (wifiTrial == WifiTrialStage::Disconnecting && WiFi.status() != WL_CONNECTED) {
        beginWifi(trialWifi);
        wifiTrial = WifiTrialStage::Connecting;
        trialDeadline = now + 20000;
        return;
    }
    if (wifiTrial == WifiTrialStage::Connecting && WiFi.status() == WL_CONNECTED && WiFi.SSID() == trialWifi.ssid) {
        KnownNetworks update = known;
        update.remember(trialWifi);
        Settings saved = settings;
        saved.wifi = trialWifi;
        if (storeKnown(update) && storeSettings(saved)) {
            Serial.println("WIFI SAVED");
            Serial.flush();
            ESP.restart();
        }
        failWifiTrial("Connected, but settings could not save.");
    } else if (int32_t(now - trialDeadline) >= 0) {
        failWifiTrial(trialSaved ? "Could not join. Forget it to re-enter." : "Could not connect. Check name/password.");
    }
}

void forgetNetwork(const char *ssid) {
    KnownNetworks update = known;
    if (!update.forget(ssid)) return;
    const bool current = connected && WiFi.SSID() == ssid;
    if (!storeKnown(update)) {
        setupUi.notice = "Could not save Wi-Fi networks.";
        return;
    }
    if (strcmp(settings.wifi.ssid, ssid) == 0) {
        // Older firmware reads this slot; keep it pointing at a network that is still saved.
        Settings update = settings;
        update.wifi = known.count ? known.list[0] : Credentials{};
        if (storeSettings(update)) settings = update;
    }
    Serial.println("NETWORK FORGOTTEN");
    if (setupUi.panel == SetupPanel::Saved) {
        setupUi.open(SetupPanel::Saved);
        if (known.count) setupUi.notice = "Network forgotten.";
    }
    if (current || link.state != WifiLink::State::Online) {
        WiFi.disconnect(false, false);
        link.reset();
    } else {
        link.target = known.find(WiFi.SSID().c_str());
    }
}

void pauseLinkForScan() {
    if (connected || wifiTrial != WifiTrialStage::None) return;
    WiFi.disconnect(false, false);
    link.scanStarted();
}

void serviceLink(uint32_t now) {
    if (wifiTrial != WifiTrialStage::None) return;
    const bool online = WiFi.status() == WL_CONNECTED;
    const bool failed = link.state == WifiLink::State::Joining &&
                        int32_t(disconnectedAt - (link.started + JoinFailureGraceMs)) >= 0;
    switch (link.update(now, online, failed, setupUi.scanning, known, setupUi.networks, setupUi.networkCount)) {
        case LinkCommand::Join:
            Serial.printf("Wi-Fi joining saved network %d of %u\n", link.target + 1, known.count);
            beginWifi(known.list[link.target]);
            break;
        case LinkCommand::Scan:
            Serial.println("Wi-Fi scanning for saved networks");
            setupUi.scan();
            break;
        case LinkCommand::Stop:
            Serial.println("No saved Wi-Fi in range; retrying soon");
            WiFi.disconnect(false, false);
            break;
        case LinkCommand::None: break;
    }
    if (online && link.state == WifiLink::State::Online && link.target > 0) {
        // Most recently connected first, so the next boot tries this network directly.
        KnownNetworks update = known;
        update.remember(known.list[link.target]);
        if (storeKnown(update)) link.target = 0;
    }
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

    if (preferences.getBytesLength("networks") == sizeof(known)) preferences.getBytes("networks", &known, sizeof(known));
    if (!known.sanitize()) known = {};
    if (!preferences.isKey("networks") && settings.wifi.ssid[0]) {
        // Firmware before v0.5.0 remembered only one network.
        KnownNetworks update{};
        update.remember(settings.wifi);
        storeKnown(update);
    }
    syncSavedNetworks();

    StoredWeather stored{};
    if (preferences.getBytesLength("lastwx") == sizeof(stored) && preferences.getBytes("lastwx", &stored, sizeof(stored)) &&
        strncmp(stored.station, settings.station, sizeof(stored.station)) == 0) {
        current = stored.weather;
        current.conditions[sizeof(current.conditions) - 1] = '\0';
        names = weatherNames(settings.station, current);
        haveWeather = true;
        restoredWeather = true;
    }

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
    setClock24Hour(preferences.getUChar("clock24", 0) == 1);
    setupUi.clock24 = clock24Hour();
    size_t slideshowSize = preferences.getBytesLength("slideshow");
    if (slideshowSize) {
        uint8_t stored[sizeof(slideshow)];
        if (slideshowSize > sizeof(stored) || preferences.getBytes("slideshow", stored, slideshowSize) != slideshowSize ||
            !decodeSlideshow(stored, slideshowSize, slideshow)) {
            Serial.println("Stored slideshow settings are invalid; using defaults");
        }
    }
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
    KnownNetworks networks = known;
    if (changeWifi) networks.remember(update.wifi);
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
    if (!storeSettings(update) || (changeWifi && !storeKnown(networks))) {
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
    setupUi.notice = nullptr;
    setDisplayBrightness(appearance.brightness);
    redraw = true;
    return true;
}

bool saveClockFormat(bool hours24) {
    if (hours24 != clock24Hour() && preferences.putUChar("clock24", hours24) != 1) return false;
    setClock24Hour(hours24);
    setupUi.clock24 = hours24;
    setupUi.notice = nullptr;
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
    constexpr const char *names[] = {"now", "history", "moon", "solar", "satellite", "radar", "settings", "about"};
    static_assert(sizeof(names) / sizeof(names[0]) == PageCount, "page names");
    return names[static_cast<int>(selected)];
}

void noteInteraction() {
    cycle.interact(millis());
}

void showPage(Page selected) {
    if (page == Page::Settings || selected == Page::Settings) setupUi.open(SetupPanel::Home);
    // Full-screen sun survives the slideshow stepping through filters, but not leaving Solar.
    if (selected != page) solarFull = false;
    page = selected;
    menuOpen = false;
    redraw = true;
    cycle.reset(millis(), slideshow.seconds);
}

bool saveSlideshow(const SlideshowSettings &update) {
    if (!validSlideshow(update)) return false;
    if (update.seconds == slideshow.seconds && update.enabled == slideshow.enabled &&
        update.screens == slideshow.screens && update.bar == slideshow.bar) return true;
    if (preferences.putBytes("slideshow", &update, sizeof(update)) != sizeof(update)) {
        Serial.println("Could not save slideshow settings");
        return false;
    }
    slideshow = update;
    cycle.reset(millis(), slideshow.seconds);
    setupUi.notice = nullptr;
    redraw = true;
    return true;
}

void serviceSlideshow(uint32_t now) {
    bool blocked = menuOpen || touchActive || screenshotInProgress() ||
                      wifiTrial != WifiTrialStage::None ||
                      (page == Page::Settings && setupUi.panel != SetupPanel::Home);
    bool waiting = (page == Page::Solar && !solarFrame.jpeg && solarPending) ||
                   (page == Page::Satellite && !satelliteFrame.size && satellitePending) ||
                   (page == Page::Radar && !radarFrame.size && radarPending);
    if (!cycle.ready(now, slideshow, blocked, waiting)) return;
    unsigned index = nextSlide(slideshow.screens, slideIndex(page, solarBand));
    solarBand = SlideViews[index].band;
    showPage(SlideViews[index].page);
}

void setMenuOpen(bool value) {
    menuOpen = value;
    redraw = true;
}

void handleSetupAction(SetupAction action) {
    if (action == SetupAction::None) return;
    if (action == SetupAction::ToggleSlide) {
        SlideshowSettings update = slideshow;
        if (!toggleSlide(update.screens, setupUi.selectedSlide)) setupUi.notice = "Keep at least one screen selected.";
        else if (!saveSlideshow(update)) setupUi.notice = "Could not save slideshow settings.";
        return;
    }
    if (action == SetupAction::ClockFormat) {
        if (!saveClockFormat(setupUi.selectedClock24)) setupUi.notice = "Could not save clock format.";
        return;
    }
    if (action == SetupAction::Connect || action == SetupAction::JoinSaved) {
        int saved = known.find(setupUi.network);
        if (wifiTrial != WifiTrialStage::None) return;
        if (action == SetupAction::Connect) startTypedWifiTrial();
        else if (saved >= 0) startWifiTrial(known.list[saved], true);
        return;
    }
    if (action == SetupAction::Forget) {
        forgetNetwork(setupUi.network);
        return;
    }
    if (action == SetupAction::Timezone || action == SetupAction::Station) {
        Settings update = settings;
        if (action == SetupAction::Timezone) {
            strcpy(update.timezone, setupUi.zone().zone);
            strcpy(update.timezoneRule, setupUi.zone().rule);
        } else if (!normalizeStation(setupUi.input, strlen(setupUi.input), update.station)) {
            setupUi.notice = "Use a NOAA station code like KMYF.";
            return;
        }
        if (!storeSettings(update)) {
            setupUi.notice = "Could not save settings.";
            return;
        }
        Serial.println(action == SetupAction::Timezone ? "TIMEZONE SAVED" : "STATION SAVED");
        Serial.flush();
        ESP.restart();
        return;
    }

    if (!connected || time(nullptr) < EarliestValidTime) {
        setupUi.notice = "Lookup needs Wi-Fi and a synced clock.";
        return;
    }
    OnlineRequest request{};
    request.kind = action == SetupAction::FindPlaces ? OnlineKind::Places : OnlineKind::Stations;
    request.generation = setupUi.generation;
    strcpy(request.query, setupUi.input);
    request.place = setupUi.place;
    setupUi.busy = queueOnline(request);
    setupUi.notice = setupUi.busy ? "Searching..." : "Network busy. Try again.";
}

void handleTap(const TouchPoint &tap) {
    if (wifiTrial != WifiTrialStage::None) return;
    noteInteraction();
    if (!menuOpen && page == Page::Settings) {
        setupUi.pressKey(tap.x, tap.y);
        setupUi.releaseKey();
    }
    if (menuOpen) {
        Page selected;
        if (pageAtMenuPosition(tap.x, tap.y, selected)) {
            showPage(selected);
        } else if (tap.y < MenuTop || (tap.y < MenuTop + 35 && tap.x >= 265)) {
            setMenuOpen(false);
        }
        return;
    }
    if (page == Page::Solar && solarFull) {
        solarFull = false;
        redraw = true;
        return;
    }
    if (tap.y >= MenuEdgeTop) {
        setMenuOpen(true);
        return;
    }
    if (page == Page::Satellite) {
        satelliteFit = !satelliteFit;
        redraw = true;
        return;
    }
    if (page == Page::Radar) {
        radarZoom = !radarZoom;
        redraw = true;
        return;
    }
    if (page == Page::Solar && tap.x >= SolarImageLeft && tap.x < SolarImageLeft + SolarImageSide &&
        tap.y >= SolarImageTop && tap.y < SolarImageTop + SolarImageSide) {
        solarFull = true;
        redraw = true;
        return;
    }
    if (page == Page::Solar && tap.x >= 12 && tap.x < 308 && tap.y >= SolarFiltersTop && tap.y < SolarFiltersTop + 22) {
        const int band = (tap.x - 12) / 76;
        if ((tap.x - 12) % 76 < 68) {
            solarBand = band;
            cycle.reset(millis(), slideshow.seconds);
            redraw = true;
        }
        return;
    }
    if (page != Page::Settings || tap.x < 12 || tap.x > 307) return;
    if (setupUi.panel == SetupPanel::Slideshow && tap.y >= 63) {
        SlideshowSettings update = slideshow;
        if (tap.y >= SlideshowToggleTop && tap.y < SlideshowToggleTop + 36) {
            update.enabled = !update.enabled;
        } else if (tap.y >= SlideshowIntervalTop && tap.y < SlideshowIntervalTop + 34) {
            if (tap.x < 80) update.seconds = max(int(MinimumSlideSeconds), int(update.seconds) - 5);
            else if (tap.x >= 240) update.seconds = min(int(MaximumSlideSeconds), int(update.seconds) + 5);
            else return;
        } else if (tap.y >= SlideshowScreensTop && tap.y < SlideshowScreensTop + 26) {
            if (tap.x >= SlideshowBarLeft) {
                update.bar = !update.bar;
            } else {
                setupUi.open(SetupPanel::Slides);
                setupUi.count = SlideCount;
                redraw = true;
                return;
            }
        } else if (tap.y >= SlideshowStartTop && tap.y < SlideshowStartTop + 34) {
            update.enabled = 1;
            if (saveSlideshow(update)) {
                cycle.interacting = false;
                for (unsigned i = 0; i < SlideCount; ++i) {
                    if (!(slideshow.screens & (1U << i))) continue;
                    solarBand = SlideViews[i].band;
                    showPage(SlideViews[i].page);
                    break;
                }
            } else setupUi.notice = "Could not save slideshow settings.";
            redraw = true;
            return;
        } else return;
        if (!saveSlideshow(update)) setupUi.notice = "Could not save slideshow settings.";
        redraw = true;
        return;
    }
    if (setupUi.panel != SetupPanel::Display || tap.y < 63) {
        handleSetupAction(setupUi.tap(tap.x, tap.y));
        redraw = true;
        return;
    }
    if (tap.y >= SlideshowLinkTop && tap.y < 225) {
        setupUi.open(SetupPanel::Slideshow);
        redraw = true;
    } else if (tap.y >= ThemesTop && tap.y < ThemesTop + 32) {
        if (!saveAppearance(theme((tap.x - 12) / 76, appearance.brightness))) {
            setupUi.notice = "Could not save display settings.";
            redraw = true;
        }
    } else if (tap.y >= BrightnessTop && tap.y < BrightnessTop + 28) {
        Appearance update = appearance;
        update.brightness = constrain(int(appearance.brightness) + (tap.x < 160 ? -32 : 32), MinimumBrightness, 255);
        if (!saveAppearance(update)) {
            setupUi.notice = "Could not save display settings.";
            redraw = true;
        }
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
    touchActive = event != TouchEvent::Released;
    noteInteraction();
    if (wifiTrial != WifiTrialStage::None) return;
    if (event == TouchEvent::Pressed) {
        start = point;
        openedWhileDragging = false;
        travel = 0;
        if (!menuOpen && page == Page::Settings && setupUi.pressKey(point.x, point.y)) redraw = true;
        return;
    }

    const int dx = point.x - start.x;
    const int dy = point.y - start.y;
    travel = max(travel, max(abs(dx), abs(dy)));
    if (event == TouchEvent::Released) setupUi.releaseKey();
    else if (!menuOpen && page == Page::Settings && setupUi.pressKey(point.x, point.y)) redraw = true;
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
        const uint32_t now = millis();
        const unsigned remaining = int32_t(cycle.deadline - now) > 0 ? (cycle.deadline - now + 999) / 1000 : 0;
        if (haveWeather) formatLocalTime(observed, sizeof(observed), current.sample.observed, "%m/%d/%YT%H:%M:%S%z");
        char response[1536];
        int length = snprintf(response, sizeof(response), "STATUS wifi=%s observation=%s source=%s beacon_rounds=%lu radio=%s station=%s timezone=%s "
                      "page=%s history=%u background=%06lX text=%06lX accent=%06lX version=%s menu=%s "
                      "setup=%d setup_count=%u setup_busy=%d scan=%d wifi_trial=%d "
                      "solar_band=%u solar_bytes=%u kp=%.2f flare=%s brightness=%u "
                      "slideshow=%u slide_seconds=%u slide_paused=%u slide_remaining=%lu "
                      "image_requests=%u metrics_requests=%u cache_hits=%u cache_ready=%u cache_bytes=%u "
                      "heap=%u min_heap=%u largest_heap=%u uptime_ms=%lu solar_pending=%u slide_screens=%u "
                      "satellite_bytes=%u satellite_region=%d satellite_pending=%u satellite_requests=%u "
                      "satellite_cache_hits=%u satellite_fit=%u scan_channel=%u scan_networks=%u "
                      "radar_bytes=%u radar_site=%s radar_pending=%u radar_requests=%u radar_cache_hits=%u "
                      "radar_zoom=%u solar_full=%u slide_bar=%u clock_hours=%u known=%u link=%u",
                      connected ? "connected" : known.count ? "connecting" : "unconfigured",
                      observed, preview ? "usb" : restoredWeather ? "saved" : haveWeather ? "nws" : "none",
                      weatherBeaconRounds(), WiFi.getMode() == WIFI_STA ? "station-only" : "unexpected-mode",
                      settings.station, settings.timezone, pageName(page), savedHistory.history.count(time(nullptr)),
                      static_cast<unsigned long>(rgb888(appearance.background)), static_cast<unsigned long>(rgb888(appearance.text)),
                      static_cast<unsigned long>(rgb888(appearance.accent)), FirmwareVersion, menuOpen ? "shown" : "hidden",
                      static_cast<int>(setupUi.panel), setupUi.count, setupUi.busy, setupUi.scanning, static_cast<int>(wifiTrial),
                      solarFrame.band, static_cast<unsigned>(solarFrame.size), solarFrame.kp,
                      solarFrame.flare[0] ? solarFrame.flare : "none", appearance.brightness,
                      slideshow.enabled, slideshow.seconds, cycle.paused,
                      static_cast<unsigned long>(remaining),
                      solarImageRequests, solarMetricsRequests, solarCacheHits, solarCacheAvailable(), unsigned(solarCacheBytes()),
                      ESP.getFreeHeap(), ESP.getMinFreeHeap(), unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)),
                      static_cast<unsigned long>(millis()), solarPending, slideshow.screens,
                      unsigned(satelliteFrame.size), satelliteFrame.region, satellitePending,
                      satelliteRequests, satelliteCacheHits, satelliteFit, setupUi.scanChannel, setupUi.networkCount,
                      unsigned(radarFrame.size), radarFrame.site[0] ? radarFrame.site : "none", radarPending,
                      radarRequests, radarCacheHits, radarZoom, solarFull, slideshow.bar, clock24Hour() ? 24U : 12U,
                      known.count, static_cast<unsigned>(link.state));
        if (length < 0 || size_t(length) >= sizeof(response)) {
            Serial.println("FIELD ERROR: status response overflow");
            return;
        }
        uint32_t checksum = 2166136261U;
        for (int i = 0; i < length; ++i) checksum = (checksum ^ uint8_t(response[i])) * 16777619U;
        Serial.printf("%s crc=%08lX\n", response, static_cast<unsigned long>(checksum));
    } else if (strcmp(command, "screenshot") == 0) {
        beginScreenshot();
    } else if (strcmp(command, "networks") == 0) {
        JsonDocument report;
        JsonArray saved = report["saved"].to<JsonArray>();
        for (unsigned i = 0; i < known.count; ++i) saved.add(known.list[i].ssid);
        JsonArray nearby = report["nearby"].to<JsonArray>();
        for (unsigned i = 0; i < setupUi.networkCount; ++i) {
            JsonObject entry = nearby.add<JsonObject>();
            entry["ssid"] = setupUi.networks[i].ssid;
            entry["rssi"] = setupUi.networks[i].strength;
            entry["secured"] = setupUi.networks[i].secured;
        }
        report["connected"] = connected ? setupUi.current : "";
        Serial.print("NETWORKS ");
        serializeJson(report, Serial);
        Serial.println();
    } else if (strcmp(command, "forget") == 0) {
        JsonString ssid = request["ssid"].as<JsonString>();
        if (ssid.isNull() || ssid.size() > 32 || known.find(ssid.c_str()) < 0) {
            Serial.println("FIELD ERROR: forget needs the name of a saved network");
        } else {
            char name[33]{};
            memcpy(name, ssid.c_str(), ssid.size());
            forgetNetwork(name);
        }
    } else if (strcmp(command, "wifi") == 0 || strcmp(command, "station") == 0 || strcmp(command, "timezone") == 0) {
        saveSettings(request.as<JsonObjectConst>(), command);
    } else if (strcmp(command, "slideshow") == 0) {
        if ((!request["enabled"].isNull() && !request["enabled"].is<bool>()) ||
            (!request["bar"].isNull() && !request["bar"].is<bool>()) ||
            (!request["seconds"].isNull() && !request["seconds"].is<unsigned>()) ||
            (!request["screens"].isNull() && (!request["screens"].is<unsigned>() || request["screens"].as<unsigned>() > AllSlides))) {
            Serial.println("FIELD ERROR: slideshow needs enabled=true/false and seconds=5..300");
            return;
        }
        SlideshowSettings update = slideshow;
        update.enabled = request["enabled"] | bool(slideshow.enabled);
        update.bar = request["bar"] | bool(slideshow.bar);
        update.seconds = request["seconds"] | unsigned(slideshow.seconds);
        update.screens = request["screens"] | unsigned(slideshow.screens);
        if (!request["seconds"].isNull() && request["seconds"].as<unsigned>() > MaximumSlideSeconds) {
            Serial.println("FIELD ERROR: slideshow seconds must be 5..300");
        } else if (saveSlideshow(update)) {
            noteInteraction();
            Serial.println("SLIDESHOW SAVED");
        } else {
            Serial.println("FIELD ERROR: invalid slideshow interval or settings could not save");
        }
    } else if (strcmp(command, "clock") == 0) {
        JsonVariantConst hours = request["hours"];
        if (!hours.is<unsigned>() || (hours.as<unsigned>() != 12 && hours.as<unsigned>() != 24)) {
            Serial.println("FIELD ERROR: clock needs hours=12 or 24");
        } else if (saveClockFormat(hours.as<unsigned>() == 24)) {
            Serial.println("CLOCK SAVED");
        } else {
            Serial.println("FIELD ERROR: could not save clock format");
        }
    } else if (strcmp(command, "colors") == 0) {
        Appearance update = appearance;
        if (readColor(request["background"], update.background) && readColor(request["text"], update.text) &&
            readColor(request["accent"], update.accent) && saveAppearance(update)) {
            Serial.println("COLORS SAVED");
        } else {
            Serial.println("FIELD ERROR: invalid colors or could not save appearance");
        }
    } else if (strcmp(command, "page") == 0) {
        if (wifiTrial != WifiTrialStage::None) {
            Serial.println("FIELD ERROR: wait for the Wi-Fi connection test to finish");
            return;
        }
        noteInteraction();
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
    } else if (strcmp(command, "tap") == 0 && request["x"].is<int>() && request["y"].is<int>()) {
        const TouchPoint tap{request["x"].as<int>(), request["y"].as<int>()};
        if (tap.x >= 0 && tap.x < 320 && tap.y >= 0 && tap.y < 240) {
            Serial.println("TAP");
            handleTap(tap);
        } else {
            Serial.println("FIELD ERROR: tap is outside the screen");
        }
    } else if (strcmp(command, "preview") == 0) {
        Weather weather{};
        const char *station = request["station"] | DefaultStation;
        if (!known.count && strcmp(station, settings.station) == 0 &&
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
    if (!known.count) return "Settings > Wi-Fi to connect";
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
    setupUi.open(SetupPanel::Home);
    beginSolarCache();
    loadSolarMetrics(solarFrame);
    if (loadSatelliteFrame(settings.station, satelliteFrame)) ++satelliteCacheHits;
    if (loadRadarFrame(settings.station, radarFrame)) ++radarCacheHits;
    cycle.reset(millis(), slideshow.seconds);

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    // WifiLink owns reconnects; driver retries would block scans while offline.
    WiFi.setAutoReconnect(false);
    WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t) { disconnectedAt = millis(); }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    setupUi.beforeScan = pauseLinkForScan;
    beginWeatherBeacons();
    if (!known.count) beginWifi(Credentials{});
    fetchResults = xQueueCreate(1, sizeof(FetchResult));
    historyResults = xQueueCreate(1, sizeof(WeatherHistory));
    onlineRequests = xQueueCreate(2, sizeof(OnlineRequest));
    onlineResults = xQueueCreate(2, sizeof(OnlineResult));
    if (fetchResults) {
        xTaskCreate(runWeatherFetch, "weatherFetch", 14336, nullptr, 1, &fetchTask);
    }
    Serial.println("WiFiWeather ready");
}

void loop() {
    readSerial();
    handleTouch();
    uint32_t now = millis();
    serviceWifiTrial(now);
    if (setupUi.pollKey()) redraw = true;
    if (setupUi.pollScan()) redraw = true;
    serviceLink(now);
    bool online = WiFi.status() == WL_CONNECTED;
    if (online != connected) {
        connected = online;
        redraw = true;
        snprintf(setupUi.current, sizeof(setupUi.current), "%s", connected ? WiFi.SSID().c_str() : "");
        if (connected) {
            Serial.printf("Wi-Fi connected on channel %d\n", WiFi.channel());
            configTzTime(settings.timezoneRule, "time.google.com", "pool.ntp.org");
            nextFetch = now;
        }
    }
    receiveOnline(now);
    serviceSlideshow(now);
    serviceSolar(now);
    serviceSatellite(now);
    serviceRadar(now);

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
    if (fetchTask && connected && wifiTrial == WifiTrialStage::None && !fetching &&
        time(nullptr) >= EarliestValidTime && int32_t(now - nextFetch) >= 0) {
        fetching = true;
        redraw = true;
        xTaskNotify(fetchTask, WeatherRequest, eSetBits);
    }

    bool advertising = haveWeather && !restoredWeather && now - lastReading < BeaconLifetime && !setupUi.scanning &&
                       wifiTrial == WifiTrialStage::None;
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
        bool painted = false;
        if (redraw || status != previousStatus) {
            drawDisplay({settings.station, settings.timezone, haveWeather ? &current : nullptr, savedHistory.history,
                         appearance, setupUi, solarFrame, solarStatus, solarBand, connected, status, displayTime, page,
                         menuOpen, slideshow, satelliteFrame, satelliteStatus, satelliteFit,
                         radarFrame, radarStatus, radarZoom, solarFull});
            painted = true;
            previousStatus = status;
            redraw = false;
            previousMinute = minute;
        } else if (minute != previousMinute) {
            if (!fullImagePage(page, solarFull)) drawClock(displayTime);
            previousMinute = minute;
        }
        static unsigned previousRemaining = UINT_MAX;
        static bool previousEnabled = false, previousPaused = false;
        unsigned remaining = int32_t(cycle.deadline - now) > 0 ? (cycle.deadline - now + 999) / 1000 : 0;
        // A hidden timer has nothing to tick, so only state changes repaint the bottom strip.
        if (!menuOpen && (painted || (slideshow.bar && remaining != previousRemaining) ||
                          previousEnabled != bool(slideshow.enabled) || previousPaused != cycle.paused)) {
            drawSlideshowIndicator(slideshow.enabled, cycle.paused, remaining, slideshow.seconds,
                                   fullImagePage(page, solarFull), slideshow.bar);
            previousRemaining = remaining;
            previousEnabled = slideshow.enabled;
            previousPaused = cycle.paused;
        }
    }
    delay(5);
}
