#include "view_policy.h"
#include "gif_decoder.h"
#include "setup_ui.h"
#include "clock.h"
#include <Adafruit_GFX.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <vector>

void resetRadio() {
    WiFi = FakeWiFi{};
    fakeCountry = wifi_country_t{};
    countryError = ESP_OK;
    scanStops = 0;
}

void finishScan(SetupUi &ui) {
    for (unsigned i = 0; ui.scanning; ++i) {
        assert(i < 14);
        WiFi.complete();
        ui.pollScan();
    }
}

void progressiveScan() {
    resetRadio();
    SetupUi ui;
    ui.open(SetupPanel::Networks);
    assert(ui.scanning && WiFi.channels == std::vector<uint8_t>{6});
    assert(!ui.pollScan());
    ui.tap(200, 210);
    assert(WiFi.channels.size() == 1);
    WiFi.complete({{"Example home", -60}, {"", -20}, {"Example guest", -80, 0}});
    assert(ui.pollScan());
    assert(ui.scanning && ui.count == 2 && ui.networkCount == 2 && ui.scanChannel == 1);
    assert(std::string(ui.networks[0].ssid) == "Example home" && !ui.networks[1].secured);

    Adafruit_GFX lcd;
    drawDeviceSetup(lcd, ui, "KEXM", "UTC", true, 0, 0xffff, 0xffe0);
    bool sawProgress = false, sawNetwork = false;
    for (const auto &label : lcd.labels) {
        if (label.text.find("Scanning") != std::string::npos) {
            assert(label.y == 59);
            sawProgress = true;
        }
        sawNetwork |= label.text == "Example home";
    }
    assert(sawProgress && sawNetwork);
    ui.open(SetupPanel::Home);
    auto calls = WiFi.channels.size();
    ui.open(SetupPanel::Networks);
    assert(ui.count == 2 && WiFi.channels.size() == calls);
    WiFi.complete({{"Example home", -40}, {"Example guest", -90}, {"Example new", -70}});
    ui.pollScan();
    assert(ui.count == 3 && ui.networks[0].strength == -40 && ui.networks[1].strength == -80);
    assert(std::string(ui.networks[2].ssid) == "Example new");
    ui.tap(125, 80);
    assert(ui.panel == SetupPanel::Editor && std::string(ui.network) == "Example home");
    finishScan(ui);
    assert(ui.panel == SetupPanel::Editor && ui.count == 0 && ui.networkCount == 3);
    std::sort(WiFi.channels.begin(), WiFi.channels.end());
    assert(WiFi.channels.size() == 11);
    for (unsigned i = 0; i < 11; ++i) assert(WiFi.channels[i] == i + 1);
    std::cout << "PASS: Progressive channel scans, stable rows, duplicates, early selection and re-entry\n";
}

void scanStatusIsolation() {
    resetRadio();
    SetupUi ui;
    ui.open(SetupPanel::Networks);
    for (auto panel : {SetupPanel::Home, SetupPanel::Timezones, SetupPanel::Station,
                       SetupPanel::Editor, SetupPanel::Display, SetupPanel::Slideshow, SetupPanel::Slides,
                       SetupPanel::Saved}) {
        ui.open(panel);
        unsigned count = ui.count;
        WiFi.complete({{"Example", -50}});
        assert(!ui.pollScan());
        assert(ui.count == count);
        Adafruit_GFX lcd;
        drawDeviceSetup(lcd, ui, "KEXM", "UTC", true, 0, 0xffff, 0xffe0);
        for (const auto &label : lcd.labels) assert(label.text.find("Scanning") == std::string::npos);
    }
    finishScan(ui);
    assert(ui.count == 0);
    std::cout << "PASS: Background scan status never leaks onto Settings or other panels\n";
}

void clockFormats() {
    char out[64];
    const std::pair<const char *, const char *> cases[] = {
        {"%I:%M %p", "%H:%M"}, {"Fetched %I:%M%p", "Fetched %H:%M"},
        {"Observed %m/%d/%Y %I:%M %p %Z", "Observed %m/%d/%Y %H:%M %Z"},
        {"%m/%d/%YT%H:%M:%S%z", "%m/%d/%YT%H:%M:%S%z"}, {"100%% %p", "100%%"}};
    for (const auto &item : cases) {
        assert(clockFormat(item.first, false, out, sizeof(out)) && std::strcmp(out, item.first) == 0);
        assert(clockFormat(item.first, true, out, sizeof(out)) && std::strcmp(out, item.second) == 0);
    }
    assert(!clockFormat("%I:%M %p", false, out, 8) && clockFormat("%I:%M %p", true, out, 6));

    SetupUi ui;
    ui.open(SetupPanel::Home);
    assert(ui.tap(160, 210) == SetupAction::None);
    assert(ui.tap(270, 210) == SetupAction::ClockFormat && ui.selectedClock24);
    ui.clock24 = true;
    assert(ui.tap(270, 210) == SetupAction::None);
    assert(ui.tap(160, 210) == SetupAction::ClockFormat && !ui.selectedClock24);
    assert(ui.tap(60, 210) == SetupAction::None && ui.panel == SetupPanel::Home);
    Adafruit_GFX lcd;
    drawDeviceSetup(lcd, ui, "KEXM", "UTC", true, 0, 0xffff, 0xffe0);
    bool shown = false;
    for (const auto &label : lcd.labels) shown |= label.text == "e.g. 21:41";
    assert(shown);
    ui.open(SetupPanel::Timezones);
    assert(ui.tap(270, 210) == SetupAction::None);
    std::cout << "PASS: 12/24-hour formats rewrite only clock fields; Settings toggle reports changes only\n";
}

Credentials credentials(const char *ssid, const char *password = "password1") {
    Credentials entry{};
    std::snprintf(entry.ssid, sizeof(entry.ssid), "%s", ssid);
    std::snprintf(entry.password, sizeof(entry.password), "%s", password);
    return entry;
}

void knownNetworks() {
    KnownNetworks known;
    assert(known.remember(credentials("Home")) && known.remember(credentials("Work guest", "")));
    assert(known.count == 2 && known.find("Work guest") == 0 && known.find("Home") == 1);
    assert(!known.remember(credentials("Work guest", "")));
    assert(known.remember(credentials("Home", "changed99")) && known.find("Home") == 0);
    assert(std::string(known.list[0].password) == "changed99" && known.count == 2);
    for (unsigned i = 0; i < KnownNetworkLimit; ++i) known.remember(credentials(("Net " + std::to_string(i)).c_str()));
    assert(known.count == KnownNetworkLimit && known.find("Home") < 0 && known.find("Work guest") < 0);
    assert(known.find("Net 7") == 0 && known.find("Net 0") == 7);
    assert(known.forget("Net 4") && !known.forget("Net 4") && known.count == KnownNetworkLimit - 1);
    assert(known.find("Net 3") == 3 && known.list[KnownNetworkLimit - 1].ssid[0] == '\0');

    KnownNetworks flash = known;
    flash.list[1] = flash.list[0];
    std::memset(flash.list[2].ssid, 'x', sizeof(flash.list[2].ssid));
    flash.list[3].ssid[0] = '\0';
    assert(flash.sanitize() && flash.count == KnownNetworkLimit - 3 && flash.find("Net 7") == 0);
    assert(std::strlen(flash.list[1].ssid) == 32);
    for (unsigned i = 0; i < flash.count; ++i) assert(flash.list[i].ssid[0]);
    KnownNetworks corrupt = known;
    corrupt.count = KnownNetworkLimit + 1;
    assert(!corrupt.sanitize());
    corrupt = known;
    corrupt.version = 0;
    assert(!corrupt.sanitize());
    std::cout << "PASS: Saved networks are newest-first, update passwords, evict oldest and repair flash data\n";
}

void reconnectPolicy() {
    KnownNetworks known;
    for (const char *name : {"Cabin", "Home", "Work guest"}) known.remember(credentials(name));
    WifiLink link;
    const WifiChoice none[1]{};
    assert(link.update(0, false, false, false, known, none, 0) == LinkCommand::Join && link.target == 0);
    assert(link.update(JoinTimeoutMs - 1, false, false, false, known, none, 0) == LinkCommand::None);
    // A disconnect inside the grace period is the previous attempt being torn down.
    assert(link.update(JoinFailureGraceMs - 1, false, true, false, known, none, 0) == LinkCommand::None);
    assert(link.update(JoinFailureGraceMs, false, true, false, known, none, 0) == LinkCommand::Scan);
    assert(link.update(5000, false, false, true, known, none, 0) == LinkCommand::None);
    const WifiChoice seen[] = {{"Neighbor", -30, true}, {"Cabin", -85, true}, {"Work guest", -70, false}, {"Home", -50, true}};
    // The direct attempt already failed, so the strongest other saved network goes next.
    assert(link.update(9000, false, false, false, known, seen, 4) == LinkCommand::Join && link.target == 1);
    assert(link.update(9000 + JoinTimeoutMs, false, false, false, known, seen, 4) == LinkCommand::Join);
    assert(link.target == 2);
    uint32_t now = 9000 + 2 * JoinTimeoutMs;
    assert(link.update(now, false, false, false, known, seen, 4) == LinkCommand::Stop);
    assert(link.state == WifiLink::State::Waiting);
    assert(link.update(now + LinkRetryMs - 1, false, false, false, known, seen, 4) == LinkCommand::None);
    now += LinkRetryMs;
    assert(link.update(now, false, false, false, known, seen, 4) == LinkCommand::Join && link.target == 0);
    link.scanStarted();
    assert(link.state == WifiLink::State::Scanning);
    assert(link.update(now + 1, false, false, true, known, none, 0) == LinkCommand::None);
    assert(link.update(now + 2, false, false, false, known, seen, 4) == LinkCommand::Join && link.target == 1);
    assert(link.update(now + 3, true, false, false, known, seen, 4) == LinkCommand::None);
    assert(link.state == WifiLink::State::Online && link.tried == 0);
    assert(link.update(now + 4, true, true, false, known, seen, 4) == LinkCommand::None);
    // Losing the connection retries that network before scanning again.
    assert(link.update(now + 5, false, false, false, known, seen, 4) == LinkCommand::Join && link.target == 1);
    known.forget("Home");
    known.forget("Work guest");
    known.forget("Cabin");
    assert(link.update(now + 6, false, false, false, known, seen, 4) == LinkCommand::Stop);
    assert(link.state == WifiLink::State::Off && link.update(now + 7, false, false, false, known, seen, 4) == LinkCommand::None);
    std::cout << "PASS: Reconnects try the last network, then the strongest saved ones in range, then rest the radio\n";
}

unsigned scanPauses = 0;

void savedNetworkPanels() {
    resetRadio();
    SetupUi ui;
    scanPauses = 0;
    ui.beforeScan = [] { ++scanPauses; };
    std::strcpy(ui.saved[0], "Home");
    std::strcpy(ui.saved[1], "Work guest");
    ui.savedCount = 2;
    std::strcpy(ui.current, "Home");
    ui.open(SetupPanel::Networks);
    assert(scanPauses == 1 && ui.scanning);
    WiFi.complete({{"Work guest", -70, 0}, {"Home", -40}, {"Neighbor", -60}});
    ui.pollScan();
    Adafruit_GFX lcd;
    drawDeviceSetup(lcd, ui, "KEXM", "UTC", true, 0, 0xffff, 0xffe0);
    bool savedTag = false, connectedTag = false;
    for (const auto &label : lcd.labels) {
        savedTag |= label.text == "Saved  Open  -70 dBm";
        connectedTag |= label.text == "Connected  Secured  -40 dBm";
    }
    assert(savedTag && connectedTag);
    assert(ui.tap(125, 80) == SetupAction::JoinSaved && std::string(ui.network) == "Work guest");
    assert(ui.tap(125, 111) == SetupAction::None && ui.panel == SetupPanel::Networks && ui.notice);
    assert(ui.tap(125, 143) == SetupAction::None && ui.panel == SetupPanel::Editor);
    assert(std::string(ui.network) == "Neighbor" && ui.passwordRequired);
    ui.tap(280, 48);
    assert(ui.panel == SetupPanel::Networks && ui.count == 3 && scanPauses == 1);

    assert(ui.tap(210, 48) == SetupAction::None && ui.panel == SetupPanel::Saved && ui.count == 2);
    assert(ui.tap(125, 111) == SetupAction::None && ui.forgetRow == 1);
    Adafruit_GFX confirm;
    drawDeviceSetup(confirm, ui, "KEXM", "UTC", true, 0, 0xffff, 0xffe0);
    bool armed = false;
    for (const auto &label : confirm.labels) armed |= label.text == "Tap again to forget";
    assert(armed);
    assert(ui.tap(125, 80) == SetupAction::None && ui.forgetRow == 0);
    assert(ui.tap(125, 80) == SetupAction::Forget && std::string(ui.network) == "Home" && ui.forgetRow == -1);
    ui.tap(280, 48);
    assert(ui.panel == SetupPanel::Networks && ui.count == 3);
    finishScan(ui);
    ui.savedCount = 0;
    ui.open(SetupPanel::Saved);
    assert(ui.count == 0 && ui.notice);
    ui.open(SetupPanel::Home);
    Adafruit_GFX home;
    drawDeviceSetup(home, ui, "KEXM", "UTC", false, 0, 0xffff, 0xffe0);
    bool prompt = false;
    for (const auto &label : home.labels) prompt |= label.text == "Connect to a network";
    ui.savedCount = 2;
    Adafruit_GFX summary;
    drawDeviceSetup(summary, ui, "KEXM", "UTC", false, 0, 0xffff, 0xffe0);
    bool offline = false;
    for (const auto &label : summary.labels) offline |= label.text == "Offline / 2 saved networks";
    assert(prompt && offline);
    std::cout << "PASS: Saved and connected tags, one-tap rejoin, two-tap forget and scans pause pending joins\n";
}

void scanFailuresAndBounds() {
    resetRadio();
    fakeCountry = {3, 3};
    WiFi.home = 0;
    SetupUi ui;
    ui.open(SetupPanel::Networks);
    std::vector<AccessPoint> networks;
    for (unsigned i = 0; i < 40; ++i) networks.push_back({"Example " + std::to_string(i), -80});
    WiFi.complete(networks);
    ui.pollScan();
    assert(ui.networkCount == 24);
    WiFi.complete({{"Example 0", -30}});
    ui.pollScan();
    assert(ui.networks[0].strength == -30 && ui.networkCount == 24);
    WiFi.state = WIFI_SCAN_FAILED;
    assert(ui.pollScan() && !ui.scanning && ui.count == 24 && ui.scanNotice && scanStops == 1);
    assert((WiFi.channels == std::vector<uint8_t>{3, 4, 5}));
    ui.open(SetupPanel::Home);
    countryError = 1;
    ui.open(SetupPanel::Networks);
    assert(!ui.scanning && ui.scanNotice && WiFi.channels.size() == 3);
    countryError = ESP_OK;
    WiFi.failStart = true;
    ui.open(SetupPanel::Networks);
    assert(!ui.scanning && ui.scanNotice);
    WiFi.failStart = false;
    ui.open(SetupPanel::Networks);
    finishScan(ui);
    assert(ui.networkCount == 0 && ui.scanNotice);
    std::cout << "PASS: Scan failure preserves partial results; regulatory channels and capacity stay bounded\n";
}

void cyclingAndMigration() {
    struct Legacy { uint16_t seconds; uint8_t enabled; uint8_t version; } old{30, 1, 1};
    SlideshowSettings settings;
    assert(decodeSlideshow(&old, sizeof(old), settings) && settings.seconds == 30 && settings.enabled);
    unsigned index = AboutSlide;
    for (unsigned i = 0; i < 10; ++i) {
        index = nextSlide(settings.screens, index);
        assert(SlideViews[index].page != Page::About);
    }
    assert(index == 9 && SlideViews[9].page == Page::Settings && settings.bar == 1);
    assert(SlideViews[6].page == Page::Solar && SlideViews[7].page == Page::Satellite &&
           SlideViews[8].page == Page::Radar && SlideViews[AboutSlide].page == Page::About);
    for (unsigned i = 0; i < unsigned(Page::Count); ++i) {
        unsigned view = slideIndex(Page(i), 0);
        assert(SlideViews[view].page == Page(i) && (i == 0 || view > slideIndex(Page(i - 1), 0)));
    }
    settings.screens = (1 << 2) | (1 << 5) | (1 << 10);
    assert(nextSlide(settings.screens, 10) == 2 && nextSlide(settings.screens, 2) == 5);
    settings.bar = 0;
    SlideshowSettings restored;
    assert(decodeSlideshow(&settings, sizeof(settings), restored) && restored.screens == settings.screens &&
           restored.bar == 0);
    assert(toggleSlide(settings.screens, 5) && toggleSlide(settings.screens, 10));
    assert(!toggleSlide(settings.screens, 2) && !toggleSlide(settings.screens, 20));
    assert(nextSlide(settings.screens, 2) == 2);
    assert(slideIndex(Page::Solar, 2) == 5 && slideIndex(Page::Radar, 0) == 8);

    struct Previous { uint16_t seconds; uint8_t enabled; uint8_t version; uint16_t screens; } v2{45, 1, 2, 0x206};
    assert(decodeSlideshow(&v2, sizeof(v2), restored) && restored.seconds == 45 && restored.enabled &&
           restored.screens == 0x186 && restored.bar == 1 && restored.version == 4);
    v2.screens = 0x400;
    assert(!decodeSlideshow(&v2, sizeof(v2), restored));
    v2 = {45, 1, 3, 0x206};
    assert(!decodeSlideshow(&v2, sizeof(v2), restored));
    // v3: Now + Settings + About + Radar in the old bit order, timer bar off.
    SlideshowSettings v3{20, 0, 3, 0x581, 0, 0};
    assert(decodeSlideshow(&v3, sizeof(v3), restored) && restored.screens == 0x701 && restored.bar == 0 &&
           restored.seconds == 20 && restored.version == 4);
    v3.screens = 0x801;
    assert(!decodeSlideshow(&v3, sizeof(v3), restored));
    settings.bar = 2;
    assert(!validSlideshow(settings));
    settings.bar = 1;
    settings.screens = 0;
    assert(!validSlideshow(settings));
    settings.screens = 0x8000;
    assert(!validSlideshow(settings));
    old.version = 9;
    assert(!decodeSlideshow(&old, sizeof(old), restored));
    for (auto seconds : {0, 4, 301, 65535}) {
        old = {uint16_t(seconds), 1, 1};
        assert(!decodeSlideshow(&old, sizeof(old), restored));
    }
    assert(!decodeSlideshow(&old, 3, restored));
    std::cout << "PASS: Selected tours, single-screen wrap, last-screen guard and settings migration\n";
}

void timersAndCache() {
    SlideshowSettings settings;
    settings.enabled = 1;
    settings.seconds = 5;
    CycleTimer timer;
    uint32_t start = UINT32_MAX - 1000;
    timer.reset(start, settings.seconds);
    assert(!timer.ready(start + 4999, settings, false, false));
    assert(timer.ready(start + 5000, settings, false, false));
    timer.interact(start + 6000);
    assert(!timer.ready(start + 35999, settings, false, false) && timer.paused);
    assert(!timer.ready(start + 36000, settings, false, false) && !timer.paused);
    assert(timer.ready(start + 40999, settings, false, false));
    for (uint32_t t = 50000; t < 100000; t += 1000) assert(!timer.ready(t, settings, true, false));
    assert(!timer.ready(100000, settings, false, true));
    assert(!timer.ready(104999, settings, false, false));
    assert(timer.ready(105000, settings, false, false));
    settings.enabled = 0;
    assert(!timer.ready(200000, settings, false, false));
    assert(refreshDeadline(1000, 1000, 600000, 15) == 600015);
    assert(refreshDeadline(1000, 1599, 600000, start) == uint32_t(start + 1000));
    assert(refreshDeadline(1000, 1600, 600000, 15) == 15);
    assert(refreshDeadline(1000, 999, 600000, 15) == 15);
    assert(refreshDeadline(0, 1600, 600000, 15) == 15);
    std::cout << "PASS: Exact dwell, touch/editor/download pauses, clock rollback and millisecond wrap\n";
}

void satelliteCoverageAndLayout() {
    for (auto point : {std::pair<float, float>{32.8f, -117.1f}, {47.6f, -122.3f}, {40.7f, -74.0f},
                       {25.8f, -80.2f}, {44.9f, -93.2f}, {35.2f, -101.8f}, {46.8f, -110.9f}}) {
        int region = satelliteRegion(point.first, point.second);
        assert(region >= 0 && region < 8);
    }
    assert(satelliteRegion(32.8f, -117.1f) == 0);
    assert(satelliteRegion(21.3f, -157.8f) == 9 && satelliteRegion(18.5f, -66.1f) == 10);
    assert(satelliteRegion(64.8f, -147.7f) == 8 && satelliteRegion(52.8f, 173.2f) == 8);
    assert(satelliteRegion(NAN, NAN) == -1 && satelliteRegion(13.4f, 144.8f) == -1);
    auto fill = imageLayout(300, 300, false), fit = imageLayout(300, 300, true);
    assert(fill.x == 0 && fill.y == -40 && fill.width == 320 && fill.height == 320);
    assert(fit.x == 40 && fit.y == 0 && fit.width == 240 && fit.height == 240);
    std::cout << "PASS: Supported regional coverage, unsupported locations and full-screen/fit geometry\n";
}

void scaledImagePixels() {
    for (int size : {250, 256, 300}) {
        for (const auto &layout : {imageLayout(size, size, false), imageLayout(size, size, true),
                                   ImageLayout{12, 44, 148, 148}}) {
            std::vector<uint16_t> image(320 * 240);
            std::vector<unsigned> hits(320 * 240);
            for (int y = 0; y < size; y += 16) {
                for (int x = 0; x < size; x += 16) {
                    ImageLayout input{x, y, std::min(16, size - x), std::min(16, size - y)}, paint{};
                    uint16_t pixels[256], output[577]{};
                    output[576] = 0x1234;
                    for (int sy = 0; sy < input.height; ++sy) {
                        for (int sx = 0; sx < input.width; ++sx) {
                            pixels[sy * input.width + sx] = (y + sy) * size + x + sx;
                        }
                    }
                    assert(scaleImageBlock(layout, size, input, pixels, output, 576, paint));
                    assert(output[576] == 0x1234);
                    for (int py = 0; py < paint.height; ++py) {
                        for (int px = 0; px < paint.width; ++px) {
                            int index = (paint.y + py) * 320 + paint.x + px;
                            image[index] = output[py * paint.width + px];
                            ++hits[index];
                        }
                    }
                }
            }
            for (int y = 0; y < 240; ++y) {
                for (int x = 0; x < 320; ++x) {
                    bool inside = x >= layout.x && x < layout.x + layout.width &&
                                  y >= layout.y && y < layout.y + layout.height;
                    assert(hits[y * 320 + x] == unsigned(inside));
                    if (inside) {
                        uint16_t expected = ((y - layout.y) * size / layout.height) * size +
                                             (x - layout.x) * size / layout.width;
                        assert(image[y * 320 + x] == expected);
                    }
                }
            }
        }
    }
    uint16_t source[256]{}, output[576]{};
    ImageLayout paint{};
    assert(!scaleImageBlock(imageLayout(250, 250, false), 250, {0, 40, 16, 16}, source, output, 1, paint));
    std::cout << "PASS: Every crop/fit/solar pixel rendered exactly once, correct source mapping and bounded buffers\n";
}

struct MemorySource : GifSource {
    std::vector<uint8_t> bytes;
    size_t position = 0, limit = SIZE_MAX, chunk = 97;
    int read(uint8_t *data, size_t size) override {
        size = std::min({size, chunk, std::min(limit, bytes.size()) - position});
        std::memcpy(data, bytes.data() + position, size);
        position += size;
        return int(size);
    }
};

MemorySource fixture(const char *name) {
    MemorySource source;
    std::FILE *file = std::fopen((std::string(HOST_FIXTURES) + "/" + name).c_str(), "rb");
    assert(file);
    int value;
    while ((value = std::fgetc(file)) != EOF) source.bytes.push_back(uint8_t(value));
    std::fclose(file);
    return source;
}

struct DecodedImage {
    std::vector<uint8_t> pixels;
    std::vector<unsigned> hits;
    std::vector<unsigned> order;
    unsigned width = 0;
};

void collectRow(void *context, const GifInfo &info, unsigned y, const uint8_t *indices) {
    auto &image = *static_cast<DecodedImage *>(context);
    image.width = info.width;
    image.pixels.resize(size_t(info.width) * info.height * 3);
    image.hits.resize(info.height);
    assert(y < info.height);
    ++image.hits[y];
    image.order.push_back(y);
    for (unsigned x = 0; x < info.width; ++x) {
        std::memcpy(&image.pixels[(size_t(y) * info.width + x) * 3], info.rgb[indices[x]], 3);
    }
}

void gifDecoding() {
    // Reference hashes were computed independently with Windows GDI+ from the same RIDGE files.
    for (auto reference : {std::pair<const char *, uint32_t>{"ridge-knkx.gif", 0x2B91804E},
                           {"ridge-kokx.gif", 0xE145E5CF}}) {
        MemorySource source = fixture(reference.first);
        uint16_t width = 0, height = 0;
        assert(readGifSize(source.bytes.data(), source.bytes.size(), width, height) && width == 600 && height == 550);
        DecodedImage image;
        assert(decodeGif(source, collectRow, &image) == GifStatus::Ok);
        for (unsigned hits : image.hits) assert(hits == 1);
        assert(image.order[0] == 0 && image.order[1] == 8 && image.order.back() == 549);
        uint32_t checksum = 2166136261U;
        for (uint8_t byte : image.pixels) checksum = (checksum ^ byte) * 16777619U;
        assert(checksum == reference.second);

        for (size_t limit : {size_t(5), size_t(13), size_t(800), source.bytes.size() / 2}) {
            source.position = 0;
            source.limit = limit;
            DecodedImage partial;
            assert(decodeGif(source, collectRow, &partial) == GifStatus::Io);
            for (unsigned hits : partial.hits) assert(hits <= 1);
        }
    }

    // 3x2 image exercising a code that refers to the entry being defined (KwKwK) and code growth.
    MemorySource tiny;
    tiny.bytes = {'G', 'I', 'F', '8', '9', 'a', 3, 0, 2, 0, 0x80, 0, 0, 0, 0, 0, 0xff, 0, 0,
                  0x2c, 0, 0, 0, 0, 3, 0, 2, 0, 0, 2, 2, 0x8c, 0x5f, 0, 0x3b};
    DecodedImage image;
    assert(decodeGif(tiny, collectRow, &image) == GifStatus::Ok);
    assert(image.order == (std::vector<unsigned>{0, 1}));
    for (size_t i = 0; i < image.pixels.size(); i += 3) assert(image.pixels[i] == 0xff && !image.pixels[i + 1]);

    MemorySource invalid = tiny;
    invalid.position = 0;
    invalid.bytes[31] = 0xc4;
    invalid.bytes[32] = 0x01;
    assert(decodeGif(invalid, collectRow, &image) == GifStatus::Format);
    invalid.position = 0;
    invalid.bytes = tiny.bytes;
    invalid.bytes[24] = 4;
    assert(decodeGif(invalid, collectRow, &image) == GifStatus::Format);
    invalid.position = 0;
    invalid.bytes = tiny.bytes;
    invalid.bytes[0] = 'J';
    assert(decodeGif(invalid, collectRow, &image) == GifStatus::Format);
    uint8_t huge[] = {'G', 'I', 'F', '8', '9', 'a', 0x01, 0x04, 1, 0};
    uint16_t width, height;
    assert(!readGifSize(huge, sizeof(huge), width, height));
    std::cout << "PASS: GIF decoder matches GDI+ on real RIDGE radar, interlace, KwKwK, truncation and corrupt codes\n";
}

void radarLayouts() {
    auto wide = radarView(600, 550, false), zoom = radarView(600, 550, true);
    assert(wide.sourceX == 0 && wide.sourceY == 35 && wide.step == 2 && wide.x == 10 && wide.y == 0 &&
           wide.width == 300 && wide.height == 240);
    assert(zoom.sourceX == 140 && zoom.sourceY == 155 && zoom.step == 1 && zoom.x == 0 && zoom.y == 0 &&
           zoom.width == 320 && zoom.height == 240);
    auto small = radarView(200, 100, false);
    assert(small.width == 100 && small.height == 50 && small.x == 110 && small.y == 95);
    GifInfo info;
    for (unsigned i = 0; i < 256; ++i) {
        info.colors[i] = i * 3;
        info.luma[i] = 255 - i;
    }
    std::vector<uint8_t> row(600);
    for (unsigned x = 0; x < row.size(); ++x) row[x] = (x * 7) % 256;
    for (const auto &view : {wide, zoom}) {
        std::vector<unsigned> hits(240);
        std::vector<uint16_t> output(321, 0x1234);
        for (unsigned y = 0; y < 550; ++y) {
            int line = radarRow(view, y, row.data(), info, output.data());
            if (line < 0) continue;
            assert(line < 240 && output[320] == 0x1234);
            ++hits[line];
            for (int x = 0; x < view.width; ++x) {
                unsigned expected = row[view.sourceX + x * view.step];
                for (int k = 1; k < view.step; ++k) expected = std::max<unsigned>(expected, row[view.sourceX + x * view.step + k]);
                assert(output[x] == expected * 3);
            }
        }
        for (unsigned hits_ : hits) assert(hits_ == 1);
    }
    std::cout << "PASS: Radar wide/zoom layouts cover every screen row once and keep the darkest merged pixel\n";
}

int main(int argc, char **argv) {
    gifDecoding();
    radarLayouts();
    progressiveScan();
    scanStatusIsolation();
    scanFailuresAndBounds();
    clockFormats();
    knownNetworks();
    reconnectPolicy();
    savedNetworkPanels();
    cyclingAndMigration();
    timersAndCache();
    satelliteCoverageAndLayout();
    scaledImagePixels();
    if (argc > 1 && std::string(argv[1]) == "--simulate") {
        SlideshowSettings settings;
        settings.enabled = 1;
        settings.seconds = 5;
        CycleTimer timer;
        unsigned index = 0;
        timer.reset(0, settings.seconds);
        for (uint32_t now = 0; now <= 50000; now += 1000) {
            if (timer.ready(now, settings, false, false)) index = nextSlide(settings.screens, index);
            if (now % 5000 == 0) std::cout << now / 1000 << "s: " << SlideViews[index].name << '\n';
        }
    }
}
