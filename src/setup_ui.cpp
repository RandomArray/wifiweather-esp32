#include "setup_ui.h"

#include <Adafruit_GFX.h>
#include <WiFi.h>
#include <esp_wifi.h>

namespace {
constexpr int RowTop = 69;
constexpr int RowHeight = 32;
constexpr int Rows = 4;
constexpr int Footer = 199;
constexpr int ClockButtonLeft = 148;
constexpr int ClockButtonWidth = 78;
constexpr int KeyTop = 75;
constexpr int KeyHeight = 28;
constexpr int KeyWidth = 30;

constexpr TimezoneChoice Zones[] = {
    {"Eastern", "America/New_York", "EST5EDT,M3.2.0,M11.1.0"},
    {"Central", "America/Chicago", "CST6CDT,M3.2.0,M11.1.0"},
    {"Mountain", "America/Denver", "MST7MDT,M3.2.0,M11.1.0"},
    {"Arizona", "America/Phoenix", "MST7"},
    {"Pacific", "America/Los_Angeles", "PST8PDT,M3.2.0,M11.1.0"},
    {"Alaska", "America/Anchorage", "AKST9AKDT,M3.2.0,M11.1.0"},
    {"Hawaii", "Pacific/Honolulu", "HST10"},
    {"Puerto Rico", "America/Puerto_Rico", "AST4"},
    {"Guam", "Pacific/Guam", "ChST-10"},
    {"UTC", "UTC", "UTC0"}
};
constexpr const char *Layouts[3][4] = {
    {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm-_."},
    {"1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM-_."},
    {"!@#$%^&*()", "~`-_=+[]{}", "\\|;:'\",.<>/", "?"}
};

const char *editorTitle(SetupField field) {
    switch (field) {
        case SetupField::Network: return "Wi-Fi name (SSID)";
        case SetupField::Password: return "Wi-Fi password";
        case SetupField::Place: return "US city or ZIP code";
        case SetupField::Station: return "NOAA station code";
    }
    return "";
}

void beginEditor(SetupUi &setup, SetupField field) {
    setup.open(SetupPanel::Editor);
    setup.field = field;
    setup.input[0] = '\0';
    setup.keys = field == SetupField::Station ? 1 : 0;
}

const char *screenTitle(SetupPanel panel) {
    switch (panel) {
        case SetupPanel::Home: return "Settings";
        case SetupPanel::Display: return "Display";
        case SetupPanel::Networks: return "Wi-Fi networks";
        case SetupPanel::Timezones: return "Time zone";
        case SetupPanel::Station: return "Weather station";
        case SetupPanel::Places: return "Choose a city";
        case SetupPanel::Stations: return "Nearby NOAA stations";
        case SetupPanel::Editor: return "";
        case SetupPanel::Slideshow: return "Slideshow";
        case SetupPanel::Slides: return "Choose tour screens";
        case SetupPanel::Saved: return "Saved networks";
    }
    return "";
}

void label(Adafruit_GFX &lcd, int x, int y, const char *value, uint16_t color, unsigned scale = 1) {
    lcd.setFont();
    lcd.setTextSize(scale);
    lcd.setTextColor(color);
    lcd.setCursor(x, y);
    lcd.print(value);
}

void button(Adafruit_GFX &lcd, int x, int y, int width, int height, const char *value,
            uint16_t surface, uint16_t color, bool pressed = false) {
    lcd.fillRoundRect(x, y, width, height, 4, pressed ? color : surface);
    label(lcd, x + (width - 6 * int(strlen(value))) / 2, y + (height - 8) / 2,
          value, pressed ? surface : color);
}

// Two full-width rows of symbols plus a final row split for the TFT width.
const char *keyboardRow(unsigned keys, unsigned row) {
    if (keys == 2 && row == 2) return "\\|;:'\",.<>";
    if (keys == 2 && row == 3) return "/?";
    return Layouts[keys][row];
}

int keyboardLeft(const char *characters) { return (320 - strlen(characters) * KeyWidth) / 2; }

int keyAt(unsigned keys, int x, int y) {
    if (y >= KeyTop && y < KeyTop + KeyHeight * 4) {
        int row = (y - KeyTop) / KeyHeight;
        const char *characters = keyboardRow(keys, row);
        int delta = x - keyboardLeft(characters);
        if (delta >= 0 && delta / KeyWidth < int(strlen(characters))) return row * 10 + delta / KeyWidth;
    } else if (x >= 12 && x < 308 && y >= Footer && y < 225) {
        return x < 67 ? 40 : x < 171 ? 41 : x < 231 ? 42 : 43;
    }
    return -1;
}

void removePassword(SetupUi &setup) {
    memset(setup.input, 0, sizeof(setup.input));
    setup.passwordVisible = false;
}

bool startScanChannel(SetupUi &setup) {
    // The driver publishes results only after a scan, so scan one channel at a time.
    setup.scanning = WiFi.scanNetworks(true, false, false, 500, setup.scanChannel) == WIFI_SCAN_RUNNING;
    if (!setup.scanning) {
        setup.scanNotice = "Scan incomplete. Tap Scan to retry.";
        Serial.printf("Wi-Fi scan could not start channel %u\n", setup.scanChannel);
    }
    return setup.scanning;
}

void startScan(SetupUi &setup) {
    if (setup.beforeScan) setup.beforeScan();
    wifi_country_t country{};
    esp_err_t error = esp_wifi_get_country(&country);
    if (error != ESP_OK || country.schan < 1 || country.nchan < 1 || country.schan + country.nchan > 15) {
        setup.scanNotice = "Cannot read Wi-Fi scan channels.";
        Serial.printf("Wi-Fi country/channel lookup failed: %s\n", esp_err_to_name(error));
        return;
    }
    setup.scanNotice = nullptr;
    setup.scanNextChannel = country.schan;
    setup.scanLastChannel = country.schan + country.nchan - 1;
    int home = WiFi.channel();
    setup.scanHomeChannel = home >= country.schan && home <= setup.scanLastChannel ? home : 0;
    setup.scanChannel = setup.scanHomeChannel ? setup.scanHomeChannel : setup.scanNextChannel++;
    startScanChannel(setup);
}
}

void SetupUi::open(SetupPanel destination) {
    if (panel == SetupPanel::Editor && field == SetupField::Password) removePassword(*this);
    const SetupPanel previous = panel;
    passwordVisible = false;
    forgetRow = -1;
    pressedKey = -1;
    keyHeld = false;
    panel = destination;
    offset = 0;
    notice = nullptr;
    busy = false;
    ++generation;
    switch (panel) {
        case SetupPanel::Networks:
            count = networkCount;
            // Coming back from a network's editor or the saved list keeps the results on screen.
            if (scanning || (networkCount && (previous == SetupPanel::Editor || previous == SetupPanel::Saved))) break;
            scan();
            break;
        case SetupPanel::Saved:
            count = savedCount;
            if (!count) notice = "No saved networks yet.";
            break;
        case SetupPanel::Timezones: count = sizeof(Zones) / sizeof(Zones[0]); break;
        case SetupPanel::Home: count = 4; break;
        case SetupPanel::Station: count = 2; break;
        default: count = 0; break;
    }
}

bool SetupUi::pressKey(int x, int y) {
    if (panel != SetupPanel::Editor || busy) return false;
    int key = keyAt(keys, x, y);
    bool changed = key != pressedKey;
    pressedKey = key;
    keyHeld = true;
    return changed;
}

void SetupUi::releaseKey() {
    keyHeld = false;
    keyReleasedAt = millis();
}

bool SetupUi::pollKey() {
    if (pressedKey < 0 || keyHeld || millis() - keyReleasedAt < 150) return false;
    pressedKey = -1;
    return true;
}

void SetupUi::scan() {
    if (scanning) return;
    networkCount = 0;
    if (panel == SetupPanel::Networks) count = 0;
    startScan(*this);
}

bool SetupUi::isSaved(const char *ssid) const {
    for (unsigned i = 0; i < savedCount; ++i) {
        if (strcmp(saved[i], ssid) == 0) return true;
    }
    return false;
}

bool SetupUi::pollScan() {
    if (!scanning) return false;
    int result = WiFi.scanComplete();
    if (result == WIFI_SCAN_RUNNING) return false;
    Serial.printf("Wi-Fi channel %u scan finished: %d\n", scanChannel, result);
    if (result < 0) {
        scanning = false;
        scanNotice = "Scan incomplete. Tap Scan to retry.";
        esp_err_t stopped = esp_wifi_scan_stop();
        if (stopped != ESP_OK) Serial.printf("Wi-Fi scan stop failed: %s\n", esp_err_to_name(stopped));
    }
    for (int i = 0; i < result; ++i) {
        String ssid = WiFi.SSID(i);
        if (!ssid.length()) continue;
        unsigned index = 0;
        while (index < networkCount && !(ssid == networks[index].ssid)) ++index;
        if (index == networkCount) {
            if (networkCount == sizeof(networks) / sizeof(networks[0])) continue;
            ++networkCount;
        } else if (WiFi.RSSI(i) <= networks[index].strength) continue;
        auto &entry = networks[index];
        ssid.toCharArray(entry.ssid, sizeof(entry.ssid));
        entry.strength = WiFi.RSSI(i);
        entry.secured = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();
    if (scanning) {
        if (scanNextChannel == scanHomeChannel) ++scanNextChannel;
        if (scanNextChannel <= scanLastChannel) {
            scanChannel = scanNextChannel++;
            startScanChannel(*this);
        } else {
            scanning = false;
            if (!networkCount) scanNotice = "No networks found. Try Scan or Other.";
        }
    }
    if (panel != SetupPanel::Networks) return false;
    count = networkCount;
    return true;
}

SetupAction SetupUi::tap(int x, int y) {
    if (panel == SetupPanel::Editor && field == SetupField::Password && !busy &&
        x >= 190 && x < 248 && y >= 39 && y < 61) {
        passwordVisible = !passwordVisible;
        notice = nullptr;
        return SetupAction::None;
    }
    if (panel == SetupPanel::Networks && y >= 37 && y < 63 && x >= 178 && x < 250) {
        open(SetupPanel::Saved);
        return SetupAction::None;
    }
    if (y >= 37 && y < 63 && x >= 254) {
        if (busy && panel == SetupPanel::Editor && field == SetupField::Password) return SetupAction::None;
        SetupPanel destination = SetupPanel::Home;
        if (panel == SetupPanel::Editor) {
            destination = field == SetupField::Network || field == SetupField::Password ? SetupPanel::Networks : SetupPanel::Station;
        } else if (panel == SetupPanel::Stations || panel == SetupPanel::Places) {
            destination = SetupPanel::Station;
        } else if (panel == SetupPanel::Slides) {
            destination = SetupPanel::Slideshow;
        } else if (panel == SetupPanel::Slideshow) {
            destination = SetupPanel::Display;
        } else if (panel == SetupPanel::Saved) {
            destination = SetupPanel::Networks;
        }
        open(destination);
        return SetupAction::None;
    }
    if (busy) return SetupAction::None;
    if (panel == SetupPanel::Editor) {
        size_t length = strlen(input);
        int key = keyAt(keys, x, y);
        if (key >= 0 && key < 40) {
            if (length < sizeof(input) - 1) {
                input[length] = keyboardRow(keys, key / 10)[key % 10];
                input[length + 1] = '\0';
                notice = nullptr;
            }
        } else if (y >= Footer && y < 225) {
            if (x < 67) keys = (keys + 1) % 3;
            else if (x < 171 && length < sizeof(input) - 1) {
                input[length] = ' ';
                input[length + 1] = '\0';
            } else if (x >= 171 && x < 231 && length) input[length - 1] = '\0';
            else if (x >= 231) {
                if (field == SetupField::Network) {
                    if (!length || length >= sizeof(network)) notice = "Wi-Fi names are 1 to 32 bytes.";
                    else {
                        strcpy(network, input);
                        passwordRequired = false;
                        beginEditor(*this, SetupField::Password);
                    }
                } else if (field == SetupField::Password) {
                    if ((passwordRequired || length) && length < 8) notice = "Use 8 or more characters.";
                    else return SetupAction::Connect;
                } else if (field == SetupField::Station) {
                    if (length && length <= 16) return SetupAction::Station;
                    notice = "Enter a NOAA station code.";
                } else {
                    if (length >= 2) return SetupAction::FindPlaces;
                    notice = "Enter at least two characters.";
                }
            }
        }
        return SetupAction::None;
    }

    if (y >= Footer && y < 225) {
        if (panel == SetupPanel::Home && x >= ClockButtonLeft && x < 308) {
            selectedClock24 = x >= ClockButtonLeft + ClockButtonWidth + 4;
            return selectedClock24 == clock24 ? SetupAction::None : SetupAction::ClockFormat;
        }
        if (panel == SetupPanel::Networks && x >= 245) beginEditor(*this, SetupField::Network);
        else if (panel == SetupPanel::Networks && x >= 176 && !scanning) open(SetupPanel::Networks);
        else if (x < 79 && offset >= Rows) offset -= Rows;
        else if (x >= 79 && x < 153 && offset + Rows < count) offset += Rows;
        return SetupAction::None;
    }
    if (x < 12 || x >= 308 || y < RowTop || y >= RowTop + Rows * RowHeight) return SetupAction::None;
    unsigned row = offset + (y - RowTop) / RowHeight;
    if (row >= count) return SetupAction::None;

    switch (panel) {
        case SetupPanel::Home: {
            const SetupPanel panels[] = {SetupPanel::Networks, SetupPanel::Timezones, SetupPanel::Station, SetupPanel::Display};
            open(panels[row]);
            break;
        }
        case SetupPanel::Networks:
            if (current[0] && strcmp(current, networks[row].ssid) == 0) {
                notice = "Already connected to this network.";
                break;
            }
            strcpy(network, networks[row].ssid);
            if (isSaved(network)) return SetupAction::JoinSaved;
            passwordRequired = networks[row].secured;
            beginEditor(*this, SetupField::Password);
            break;
        case SetupPanel::Saved:
            if (forgetRow != int(row)) {
                forgetRow = int(row);
                notice = nullptr;
                break;
            }
            forgetRow = -1;
            strcpy(network, saved[row]);
            return SetupAction::Forget;
        case SetupPanel::Timezones:
            selectedZone = row;
            return SetupAction::Timezone;
        case SetupPanel::Station:
            beginEditor(*this, row == 0 ? SetupField::Place : SetupField::Station);
            break;
        case SetupPanel::Places:
            place = places[row];
            return SetupAction::FindStations;
        case SetupPanel::Stations:
            strcpy(input, stations[row].code);
            return SetupAction::Station;
        case SetupPanel::Slides:
            selectedSlide = row;
            return SetupAction::ToggleSlide;
        default: break;
    }
    return SetupAction::None;
}

void SetupUi::receive(const OnlineResult &result) {
    if (result.generation != generation) return;
    busy = false;
    notice = result.error;
    if (!result.count) return;
    if (result.kind == OnlineKind::Places) {
        open(SetupPanel::Places);
        memcpy(places, result.places, sizeof(places));
    } else {
        open(SetupPanel::Stations);
        memcpy(stations, result.stations, sizeof(stations));
    }
    count = result.count;
}

const TimezoneChoice &SetupUi::zone() const { return Zones[selectedZone]; }

void drawDeviceSetup(Adafruit_GFX &lcd, const SetupUi &setup, const char *station, const char *timezone,
                     bool connected, uint16_t surface, uint16_t text, uint16_t accent) {
    if (setup.panel != SetupPanel::Home) button(lcd, 254, 39, 54, 22, "Back", surface, text);
    label(lcd, 12, 44, setup.panel == SetupPanel::Editor ? editorTitle(setup.field) : screenTitle(setup.panel), accent);
    if (setup.panel == SetupPanel::Display || setup.panel == SetupPanel::Slideshow || setup.panel == SetupPanel::Slides) return;
    if (setup.notice) label(lcd, 12, 59, setup.notice, text);
    else if (setup.panel == SetupPanel::Networks) {
        if (setup.scanning) {
            char progress[47];
            snprintf(progress, sizeof(progress), "Scanning ch %u... %u networks found",
                     setup.scanChannel, setup.networkCount);
            label(lcd, 12, 59, progress, text);
        } else if (setup.scanNotice) label(lcd, 12, 59, setup.scanNotice, text);
    } else if (setup.panel == SetupPanel::Saved && setup.count) {
        label(lcd, 12, 59, "Newest first. Tap twice to forget.", text);
    }
    if (setup.panel == SetupPanel::Networks) button(lcd, 178, 39, 70, 22, "Saved", surface, accent);
    if (setup.panel == SetupPanel::Editor) {
        if (setup.field == SetupField::Password) {
            button(lcd, 190, 39, 58, 22, setup.passwordVisible ? "Hide" : "Show", surface, accent);
        }
        if (setup.busy) {
            label(lcd, 12, 87, "Please wait...", text, 2);
            return;
        }
        if (!setup.notice) {
            char value[45];
            size_t length = strlen(setup.input);
            if (setup.field == SetupField::Password) {
                if (length && setup.passwordVisible) {
                    snprintf(value, sizeof(value), "%s%s", length > 40 ? "..." : "", setup.input + (length > 40 ? length - 40 : 0));
                } else if (length) {
                    size_t visible = min(length, sizeof(value) - 1);
                    memset(value, '*', visible);
                    value[visible] = '\0';
                } else {
                    snprintf(value, sizeof(value), "%.32s%s", setup.network, setup.passwordRequired ? "" : " (open OK)");
                }
            } else {
                snprintf(value, sizeof(value), "> %s", setup.input + (length > 42 ? length - 42 : 0));
            }
            label(lcd, 12, 59, value, text);
        }
        for (int row = 0; row < 4; ++row) {
            const char *characters = keyboardRow(setup.keys, row);
            int x = keyboardLeft(characters);
            for (const char *key = characters; *key; ++key, x += KeyWidth) {
                char one[] = {*key, '\0'};
                button(lcd, x, KeyTop + row * KeyHeight, KeyWidth - 2, KeyHeight - 3, one, surface, text,
                       setup.pressedKey == row * 10 + (key - characters));
            }
        }
        const char *mode[] = {"AB", "#?!", "abc"};
        button(lcd, 12, Footer, 50, 24, mode[setup.keys], surface, accent, setup.pressedKey == 40);
        button(lcd, 67, Footer, 100, 24, "Space", surface, text, setup.pressedKey == 41);
        button(lcd, 171, Footer, 55, 24, "Del", surface, text, setup.pressedKey == 42);
        button(lcd, 231, Footer, 77, 24, "Done", surface, accent, setup.pressedKey == 43);
        return;
    }

    for (unsigned i = 0; i < Rows && i + setup.offset < setup.count; ++i) {
        unsigned row = i + setup.offset;
        int y = RowTop + i * RowHeight;
        lcd.fillRoundRect(12, y, 296, RowHeight - 3, 4, surface);
        const char *primary = "";
        const char *detail = "";
        char networkInfo[40];
        switch (setup.panel) {
            case SetupPanel::Home: {
                const char *labels[] = {"Wi-Fi", "Time zone", "Weather station", "Display"};
                if (setup.savedCount) {
                    snprintf(networkInfo, sizeof(networkInfo), "%s / %u saved network%s", connected ? "Connected" : "Offline",
                             setup.savedCount, setup.savedCount == 1 ? "" : "s");
                }
                const char *details[] = {setup.savedCount ? networkInfo : "Connect to a network", timezone, station,
                                         "Colors, brightness, refresh"};
                primary = labels[row];
                detail = details[row];
                break;
            }
            case SetupPanel::Networks:
                primary = setup.networks[row].ssid;
                snprintf(networkInfo, sizeof(networkInfo), "%s%s  %d dBm",
                         strcmp(setup.current, primary) == 0 ? "Connected  " : setup.isSaved(primary) ? "Saved  " : "",
                         setup.networks[row].secured ? "Secured" : "Open", setup.networks[row].strength);
                detail = networkInfo;
                break;
            case SetupPanel::Saved:
                primary = setup.saved[row];
                detail = setup.forgetRow == int(row) ? "Tap again to forget"
                         : strcmp(setup.current, primary) == 0 ? "Connected" : row == 0 ? "Most recent" : "Saved";
                break;
            case SetupPanel::Timezones: primary = Zones[row].name; detail = Zones[row].zone; break;
            case SetupPanel::Station:
                primary = row == 0 ? "Find by city or ZIP" : "Enter a station code";
                detail = row == 0 ? "Search nearby NOAA stations" : station;
                break;
            case SetupPanel::Places: primary = setup.places[row].city; detail = setup.places[row].region; break;
            case SetupPanel::Stations: primary = setup.stations[row].code; detail = setup.stations[row].name; break;
            default: break;
        }
        char line[47];
        snprintf(line, sizeof(line), "%.45s", primary);
        label(lcd, 20, y + 5, line, text);
        snprintf(line, sizeof(line), "%.45s", detail);
        label(lcd, 20, y + 16, line, accent);
    }
    if (setup.offset) button(lcd, 12, Footer, 62, 24, "< Prev", surface, accent);
    if (setup.offset + Rows < setup.count) button(lcd, 79, Footer, 71, 24, "Next >", surface, accent);
    if (setup.panel == SetupPanel::Home) {
        label(lcd, 20, Footer + 3, "Clock format", text);
        label(lcd, 20, Footer + 13, setup.clock24 ? "e.g. 21:41" : "e.g. 09:41 PM", accent);
        button(lcd, ClockButtonLeft, Footer, ClockButtonWidth, 24, "12-hour", surface, accent, !setup.clock24);
        button(lcd, ClockButtonLeft + ClockButtonWidth + 4, Footer, ClockButtonWidth, 24, "24-hour", surface, accent,
               setup.clock24);
    }
    if (setup.panel == SetupPanel::Networks) {
        button(lcd, 176, Footer, 63, 24, "Scan", surface, accent);
        button(lcd, 245, Footer, 63, 24, "Other", surface, accent);
    }
}
