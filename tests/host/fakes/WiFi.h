#pragma once

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using std::min;
constexpr int WIFI_SCAN_RUNNING = -1;
constexpr int WIFI_SCAN_FAILED = -2;
constexpr int WIFI_AUTH_OPEN = 0;
inline uint32_t fakeMillis = 0;
inline uint32_t millis() { return fakeMillis; }

struct FakeSerial {
    template <typename... Args> void printf(const char *, Args...) {}
};
inline FakeSerial Serial;

struct String {
    std::string value;
    size_t length() const { return value.length(); }
    bool operator==(const char *other) const { return value == other; }
    void toCharArray(char *out, size_t size) const { std::snprintf(out, size, "%s", value.c_str()); }
};

struct AccessPoint { std::string name; int strength; int auth = 1; };

struct FakeWiFi {
    int home = 6;
    int state = WIFI_SCAN_FAILED;
    bool failStart = false;
    std::vector<uint8_t> channels;
    std::vector<AccessPoint> results;

    int channel() const { return home; }
    int scanNetworks(bool async, bool hidden, bool passive, uint32_t dwell, uint8_t channel) {
        assert(async && !hidden && !passive && dwell == 500 && channel > 0);
        channels.push_back(channel);
        state = failStart ? WIFI_SCAN_FAILED : WIFI_SCAN_RUNNING;
        return state;
    }
    int scanComplete() const { return state; }
    void scanDelete() { results.clear(); state = WIFI_SCAN_FAILED; }
    String SSID(unsigned i) const { return {results.at(i).name}; }
    int RSSI(unsigned i) const { return results.at(i).strength; }
    int encryptionType(unsigned i) const { return results.at(i).auth; }
    void complete(std::vector<AccessPoint> found = {}) {
        results = found;
        state = results.size();
    }
};
inline FakeWiFi WiFi;
