#pragma once

#include "online_data.h"
#include "wifi_networks.h"

class Adafruit_GFX;

enum class SetupPanel { Home, Display, Networks, Timezones, Station, Places, Stations, Editor, Slideshow, Slides, Saved };
enum class SetupAction { None, Connect, Timezone, Station, FindPlaces, FindStations, ToggleSlide, ClockFormat, JoinSaved, Forget };
enum class SetupField { Network, Password, Place, Station };

struct TimezoneChoice {
    const char *name;
    const char *zone;
    const char *rule;
};

struct SetupUi {
    SetupPanel panel = SetupPanel::Home;
    SetupField field = SetupField::Network;
    char input[65]{};
    char network[33]{};
    bool passwordRequired = false;
    bool passwordVisible = false;
    WifiChoice networks[24]{};
    char saved[KnownNetworkLimit][33]{};
    unsigned savedCount = 0;
    char current[33]{};
    int forgetRow = -1;
    // Lets the owner stop a pending join first; the driver refuses to scan while connecting.
    void (*beforeScan)() = nullptr;
    Place places[PlaceLimit]{};
    StationChoice stations[StationLimit]{};
    Place place{};
    unsigned count = 0;
    unsigned offset = 0;
    unsigned selectedZone = 0;
    unsigned selectedSlide = 0;
    bool clock24 = false;
    bool selectedClock24 = false;
    unsigned networkCount = 0;
    unsigned generation = 0;
    unsigned keys = 0;
    bool busy = false;
    bool scanning = false;
    uint8_t scanChannel = 0;
    uint8_t scanNextChannel = 0;
    uint8_t scanLastChannel = 0;
    uint8_t scanHomeChannel = 0;
    const char *scanNotice = nullptr;
    int pressedKey = -1;
    bool keyHeld = false;
    uint32_t keyReleasedAt = 0;
    const char *notice = nullptr;

    void open(SetupPanel destination);
    bool pollScan();
    void scan();
    bool isSaved(const char *ssid) const;
    bool pressKey(int x, int y);
    void releaseKey();
    bool pollKey();
    SetupAction tap(int x, int y);
    void receive(const OnlineResult &result);
    const TimezoneChoice &zone() const;
};

void drawDeviceSetup(Adafruit_GFX &lcd, const SetupUi &setup, const char *station, const char *timezone,
                     bool connected, uint16_t surface, uint16_t text, uint16_t accent);
