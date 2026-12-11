#pragma once
#include <cstdint>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
struct wifi_country_t { uint8_t schan = 1, nchan = 11; };
inline wifi_country_t fakeCountry;
inline esp_err_t countryError = ESP_OK;
inline unsigned scanStops = 0;
inline esp_err_t esp_wifi_get_country(wifi_country_t *out) { *out = fakeCountry; return countryError; }
inline const char *esp_err_to_name(esp_err_t error) { return error ? "test error" : "ESP_OK"; }
inline esp_err_t esp_wifi_scan_stop() { ++scanStops; return ESP_OK; }
