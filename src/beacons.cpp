#include "beacons.h"

#include <Arduino.h>
#include <esp_timer.h>
#include <esp_wifi.h>

namespace {
uint8_t baseAddress[6];
unsigned long rounds = 0;
constexpr uint16_t BeaconInterval = WeatherBeaconSpacingMs * WeatherNameCount * 1000 / 1024;

esp_err_t sendBeacon(const char *ssid, unsigned index, uint8_t channel) {
    const uint8_t elements[] = {
        1, 4, 0x82, 0x84, 0x8b, 0x96,  // 2.4 GHz basic rates.
        3, 1, channel,                 // DS parameter set.
        5, 4, 0, 1, 0, 0,              // Traffic indication map with no queued traffic.
        48, 20,                        // RSN element so scanners show the beacon as locked.
        1, 0,                          // RSN version 1.
        0x00, 0x0f, 0xac, 0x04,        // Group cipher: CCMP.
        1, 0, 0x00, 0x0f, 0xac, 0x04,  // Pairwise cipher: CCMP.
        1, 0, 0x00, 0x0f, 0xac, 0x02,  // Advertised authentication: WPA2-Personal.
        0, 0                           // RSN capabilities.
    };
    uint8_t frame[38 + 32 + sizeof(elements)] = {0x80, 0x00};  // 802.11 management beacon.
    memset(frame + 4, 0xff, 6);
    uint8_t bssid[6];
    memcpy(bssid, baseAddress, sizeof(bssid));
    bssid[5] ^= static_cast<uint8_t>(index + 1);
    memcpy(frame + 10, bssid, sizeof(bssid));
    memcpy(frame + 16, bssid, sizeof(bssid));

    uint64_t timestamp = esp_timer_get_time();
    memcpy(frame + 24, &timestamp, sizeof(timestamp));
    frame[32] = BeaconInterval & 0xff;
    frame[33] = BeaconInterval >> 8;
    frame[34] = 0x11;  // ESS and privacy capability bits.

    size_t length = strlen(ssid);
    frame[36] = 0;  // SSID information element.
    frame[37] = length;
    memcpy(frame + 38, ssid, length);
    memcpy(frame + 38 + length, elements, sizeof(elements));
    // The station interface sends beacons only. There is no AP to accept associations.
    return esp_wifi_80211_tx(WIFI_IF_STA, frame, 38 + length + sizeof(elements), true);
}
}

void beginWeatherBeacons() {
    esp_read_mac(baseAddress, ESP_MAC_WIFI_STA);
    baseAddress[0] = (baseAddress[0] | 0x02) & 0xfe;  // Locally administered unicast BSSIDs.
}

void sendNextWeatherBeacon(const WeatherNames &names) {
    static unsigned index = 0;
    static bool roundOk = true;
    static esp_err_t previousError = ESP_OK;
    uint8_t channel;
    wifi_second_chan_t secondary;
    if (esp_wifi_get_channel(&channel, &secondary) != ESP_OK) {
        return;
    }
    esp_err_t error = sendBeacon(names.ssid[index], index, channel);
    if (error != ESP_OK && error != previousError) {
        Serial.printf("Weather beacon error: %s\n", esp_err_to_name(error));
    }
    previousError = error;
    roundOk = roundOk && error == ESP_OK;
    if (++index == WeatherNameCount) {
        rounds += roundOk;
        index = 0;
        roundOk = true;
    }
}

unsigned long weatherBeaconRounds() {
    return rounds;
}
