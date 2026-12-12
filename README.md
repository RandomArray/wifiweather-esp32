# WiFiWeather for ESP32

This port uses the USB-C ESP32-32E 240×320 resistive-touch board. It fetches the latest observation from your chosen National Weather Service station over HTTPS every 15 minutes. The LCD shows the current local time and uses `MM/DD/YYYY` for dates. The ESP32 broadcasts five locked, read-only weather SSIDs on its 2.4 GHz channel. They carry conditions, temperature with dew point, humidity, wind speed with direction, and visibility. This project is a port of the [original WiFiWeather for Onion Omega](https://github.com/RandomArray/wifiweather).

![WiFiWeather Now page showing local time, current conditions, and the weather icon](docs/screens/now.png)

The firmware probes for ILI9341 and ST7789 controllers using the board's SPI wiring. The backlight is on GPIO21, and the screen reset shares the ESP32 reset line. [Board pinout](https://www.lcdwiki.com/2.8inch_ESP32-32E_Display)

## Use the touchscreen

Swipe left or right to cycle through pages. Tap the bottom handle or drag upward from it to open the page menu over the current screen. Tap a page to jump to it. Swipe down on the menu, tap above it, or tap **X** to dismiss it. Pages, the menu, and the slideshow share one order: the live weather pages, then the sky imagery (Solar, Satellite, Radar), then Settings and About.

- **Now** shows the station, local clock, current conditions, and a weather icon.
- **History** graphs temperature and humidity over the last 24 hours. The board takes an initial set of readings from NOAA and saves new readings to flash as they arrive. Gaps in station data can leave breaks in the graph.
- **Moon** shows the estimated phase, illumination, lunar age, waxing or waning trend, and local dates for the next new and full moons.
- **Solar** shows the latest NASA SDO image in 171 Å, 193 Å, 304 Å, or visible light. Tap a filter to switch to its cached image. Tap the sun to view it full screen with the band, Kp, and fetch time overlaid; tap anywhere to go back. Full-screen mode stays on while the slideshow steps through filters and resets when you leave Solar. The page also shows the latest NOAA SWPC estimated Kp and reported GOES X-ray flare. [NASA SDO data](https://sdo.gsfc.nasa.gov/data/dataaccess.php) · [NOAA planetary K-index](https://www.swpc.noaa.gov/products/planetary-k-index)
- **Satellite** shows regional NOAA GOES GeoColor imagery selected from the weather station's coordinates. The image fills the 320×240 screen with a center crop and small attribution/time overlays, not the normal clock header. Tap the image to fit the whole square image instead; tap again to fill. The bottom handle and swipes still navigate. Coverage includes the contiguous US, Alaska, Hawaii, and Puerto Rico; unsupported locations show an explicit message. This is a regional cloud view; use **Radar** for precipitation. [NOAA GOES imagery](https://www.star.nesdis.noaa.gov/GOES/)
- **Radar** shows the latest National Weather Service NEXRAD base-reflectivity image (rain, snow, and storms) from the radar site nearest the weather station. The board looks up that site once from the station's coordinates through `api.weather.gov/points`, then downloads the official RIDGE GIF (600×550, about 25–140 KB). A small streaming GIF decoder draws it straight from flash. The default wide view shows the whole region; tap to zoom to the 1:1 center, and tap again to return. The overlay shows the site, the radar sweep time (UTC), and the fetch time. It shows the latest single frame centered on the radar site rather than the station, not an animated loop. [NWS radar](https://radar.weather.gov/)
- **Settings** lets you change Wi-Fi, pick a time zone, change the NOAA station, or open the Display controls. **Clock format** at the bottom switches every clock and timestamp between 12-hour (`09:41 PM`) and 24-hour (`21:41`) time with one tap. The choice is saved right away and survives restarts; 12-hour is the default.
- **About** shows the installed firmware version, display type, station, time zone, and project address.

In **Settings → Wi-Fi**, select a network or tap **Other** to enter a hidden network name. Use the key left of **Space** to switch between lowercase, uppercase, and symbols. The board tests the connection before saving and reconnects to a saved network if the test fails.

### Saved networks

The board remembers up to eight Wi-Fi networks, newest first, so joining a work or guest network no longer replaces your home network. The network list tags entries as **Connected** or **Saved**; tapping a saved network rejoins it without asking for the password again. When the board starts or loses its connection, it first retries the network it last used. If that fails, it scans and tries the saved networks it can see, strongest signal first. Each attempt gives up after 15 seconds, and if none connect the board waits 30 seconds before starting over. Scanning works while disconnected, because the board pauses any pending join before each scan.

Tap **Saved** in the Networks header to review remembered networks. Tap a network once to select it, then tap again to forget it. Forgetting the current network disconnects it and moves on to the next saved one. Firmware before v0.5.0 stored a single network; it is migrated automatically, so join any other networks once more to add them to the list.

When the board restarts without internet access, Now shows the last saved observation instead of **Waiting for weather**, and it doesn't broadcast weather SSIDs until a live reading arrives.

Tap **Show** beside the password heading to check what you typed, then **Hide** to mask it again. Passwords start masked each time you open the editor. Keyboard keys invert their colors while pressed and remain highlighted briefly after release.

Wi-Fi results appear progressively after each short asynchronous channel scan, starting with the current connection's channel when available. You can scroll or select a discovered network before the remaining channels finish. The list keeps stable row positions, merges duplicate names using their strongest signal, and holds up to 24 networks. The scan follows the radio's regulatory channel list; allow roughly 10 seconds for the complete sweep, longer in difficult radio conditions.

Scan progress appears only above the list on the Wi-Fi page, never over the Settings Home buttons or the keyboard. You can go Back while scanning; reopening Wi-Fi resumes that scan and its partial results instead of starting another. **Scan** is ignored while a sweep is running. During a connection test and recovery, navigation is temporarily locked so another scan cannot interrupt the connection. Connecting waits for any scan to finish. A failed sweep keeps its partial results and shows a retry message rather than claiming no networks exist.

In **Settings → Weather station**, enter a NOAA station code or search for a US city or ZIP code. Pick a location and then a nearby station. Location search uses [Open-Meteo](https://open-meteo.com/en/docs/geocoding-api) and the [National Weather Service API](https://www.weather.gov/documentation/services-web-api), so it needs a working Wi-Fi connection. **Time zone** offers US presets, and USB setup supports additional IANA zones. **Display** contains the color presets, brightness, and manual weather refresh.

## Slideshow: a tiny weather observatory

Open **Settings → Display → Slideshow**. Turn auto-cycle on, choose **5–300 seconds** per screen in five-second steps, and use **Choose screens** to include or skip individual views. Each solar filter has its own checkbox. At least one screen must remain selected; **About is deselected by default**. The interval, selections, and enabled state survive restarts; auto-cycle is off by default. **Start tour** immediately begins at the first selected screen.

The available order is **Now → History → Moon → Solar 171 → Solar 193 → Solar 304 → Solar visible → Satellite → Rain radar → Settings → About**, skipping unchecked views. A single selected view stays on screen. Configuration editors are never part of the tour. A small countdown/progress bar shows when the next view is due; full-screen image views use a small corner indicator instead. Set **Timer bar** to **OFF** on the Slideshow panel to hide both for a clean display; the tour keeps running on schedule. Settings saved by older firmware are migrated automatically: your screen choices carry over to the new order, Radar is added to tours from before v0.4.0, and the bar stays on.

Touching the screen pauses the tour for 30 seconds; holding a touch, opening the menu, editing Settings, or testing Wi-Fi keeps it paused. It resumes automatically after interaction, or immediately with **Start tour**. A first-time solar, satellite, or radar download gets a full viewing interval after it finishes rather than disappearing while still loading. Cached views switch without waiting for the network.

### Polite downloads and bounded storage

- Each solar filter downloads at most once every **15 minutes**, only when viewed. Repeated taps and slideshow laps do not force downloads.
- NOAA Kp/flare data are shared by all four filters and refresh at most once every **10 minutes**. Failed requests wait **5 minutes** before retrying. Ordinary weather observations retain their 15-minute refresh schedule.
- Satellite imagery refreshes only when viewed, at most every **10 minutes**, not on each slideshow lap. NOAA's publication cadence varies by sector. The image is tied to the saved station, persists across reboots, and stays visible offline or after a failed refresh. The overlay distinguishes NOAA's file modification time (UTC) from the device's fetch time (local).
- Radar refreshes only while the Radar page is shown, at most every **5 minutes** (NEXRAD scans every 4–10 minutes), and failures wait 5 minutes. The radar-site lookup happens once per station rather than on every refresh. Tapping between wide and zoom views redraws from the cached file without a download. The GIF is capped at **256 KiB**, verified as a complete GIF, and streamed to LittleFS; decoding uses about 18 KiB of temporary RAM rather than a 330 KB frame buffer.
- Compressed JPEGs, radar GIFs, and space-weather readings are cached in flash, survive reboots, and remain viewable offline. Existing images/readings stay visible if a refresh fails.
- JPEGs are capped at **48 KiB each**. Only the selected compressed image stays in RAM; no full-screen framebuffer or four-image RAM cache is allocated. The Kp feed is parsed one reading at a time.
- Satellite JPEGs are **300×300** (**250×250** for Alaska), capped at **256 KiB**, streamed directly to LittleFS, and decoded from flash in small blocks. No satellite-sized RAM buffer is allocated. The worst case is four maximum-sized solar images, satellite and radar files, and one in-flight replacement: about **960 KiB** before small headers and filesystem overhead, still inside the separate 1.375 MiB cache partition.
- Cache replacements use temporary files and rename so an interrupted download does not overwrite the previous good file. Page changes do not write settings to flash.

The board has **4 MiB** of flash, not a 4 MiB application slot. The existing partition layout is unchanged: two **1.25 MiB** firmware slots plus a **1.375 MiB** filesystem, NVS settings, and system data. The v0.5.0 image is **1,134,656 bytes** as `firmware.bin` (**86.57%** of its slot; PlatformIO reports 1,128,073 bytes of program data), leaving **176,064 bytes**, about **172 KiB**, free. Radar support, including the GIF decoder, added about 8 KB; saved networks and reconnect handling added about 10 KB. Static RAM is **58,956 bytes**. On hardware, after a full 11-view tour with all solar filters, satellite, and radar cached (**176 KiB** of LittleFS), the minimum free heap was **95,168 bytes** and the largest free block was **110,580 bytes**. Standard size optimization and already-compressed images keep the firmware small without risky executable compression.

Only a completely erased filesystem partition is automatically initialized as LittleFS. If unknown data prevent mounting, the firmware preserves them, reports the cache as unavailable, and still rate-limits requests. Back up that partition before deliberately initializing it; do not erase the whole chip or use `uploadfs` over a cache you want to retain.

## Screenshots from the board

These are real LCD captures streamed over USB from the board. No simulator images are shown.

| Satellite · fill (default) | Satellite · fit (tap to toggle) |
| --- | --- |
| ![Full-screen NOAA GOES-18 Pacific Southwest GeoColor satellite image](docs/screens/satellite-fill.png) | ![The same satellite image fitted with its full square visible](docs/screens/satellite-fit.png) |
| **Rain radar · wide (default)** | **Rain radar · zoom (tap to toggle)** |
| ![NWS NEXRAD reflectivity from the KNKX San Diego radar, whole region](docs/screens/radar-wide.png) | ![The same KNKX radar image zoomed 1:1 on the radar site](docs/screens/radar-zoom.png) |
| **Radar with an active storm** | **Storm zoomed in** |
| ![KDIX Philadelphia radar showing rain and snow bands](docs/screens/radar-storm.png) | ![Zoomed KDIX precipitation bands near the radar site](docs/screens/radar-storm-zoom.png) |
| **Solar · tap sun for full screen** | **Slideshow controls** |
| ![Full-screen NASA SDO sun image with band, Kp, and fetch time overlays](docs/screens/solar-full.png) | ![Slideshow auto-cycle toggle, seconds per screen, screen chooser, timer bar toggle, and Start tour](docs/screens/slideshow.png) |
| **Choose tour screens** | **Satellite and radar follow Solar** |
| ![Checklist of screens included in the slideshow tour](docs/screens/slideshow-screens.png) | ![Second checklist page: Solar filters followed by Local satellite](docs/screens/slideshow-screens-2.png) |

| Page menu | 24-hour history |
| --- | --- |
| ![Page menu with Solar, Satellite, and Radar before Settings and About](docs/screens/menu.png) | ![24-hour temperature and humidity graphs](docs/screens/history.png) |
| **Moon** | **About** |
| ![Moon phase, illumination, age, and upcoming phase dates](docs/screens/moon.png) | ![About page with firmware version and firmware details](docs/screens/about.png) |
| **Settings · 12-hour clock** | **Settings · 24-hour clock** |
| ![Settings for Wi-Fi, time zone, weather station, display, and clock format](docs/screens/settings.png) | ![Settings with the 24-hour clock selected and the header showing 23:39](docs/screens/settings-24h.png) |
| **Now · 24-hour clock** | **Station finder** |
| ![Current weather with a 24-hour header clock](docs/screens/now-24h.png) | ![NOAA station choices after a San Diego ZIP lookup](docs/screens/station-finder.png) |
| **Time zone choices** | **Display controls** |
| ![US time-zone presets](docs/screens/timezones.png) | ![Color themes, brightness, and manual weather refresh](docs/screens/display.png) |

Wi-Fi name entry, using a fictional network rather than a saved or nearby network:

![On-screen Wi-Fi keyboard with an example network name](docs/screens/wifi-entry.png)

The password examples below use dummy text, not saved credentials. The highlighted key shows tap feedback.

| Show password and pressed key | Hide password |
| --- | --- |
| ![Dummy password visible with the tapped key highlighted](docs/screens/password-visible.png) | ![The same dummy password masked again](docs/screens/password-hidden.png) |

### Solar filters

| 171 Å · Coronal loops | 193 Å · Hot corona |
| --- | --- |
| ![NASA SDO 171 Å solar image and NOAA space weather readings](docs/screens/solar-171.png) | ![NASA SDO 193 Å solar image](docs/screens/solar-193.png) |
| **304 Å · Chromosphere** | **Visible light · Photosphere** |
| ![NASA SDO 304 Å solar image](docs/screens/solar-304.png) | ![NASA SDO visible-light solar image](docs/screens/solar-visible.png) |

## Install from a prebuilt release

The [latest GitHub release](https://github.com/RandomArray/wifiweather-esp32/releases/latest) includes a single flashable image for the 4 MB ESP32-32E board, its SHA-256 checksum, USB setup tools, and step-by-step installation instructions.

## Back up and install

Close any serial monitor before connecting. Replace `COM7` with your board's serial port. The number can change with a different USB port or cable; check **Device Manager → Ports (COM & LPT)** for the CH340 device. On Windows with Python installed, run these from the repository directory.

```powershell
python -m venv .venv
.\.venv\Scripts\python -m pip install platformio 'esptool>=5.7,<6' tzlocal tzdata
New-Item -ItemType Directory -Force backups
.\.venv\Scripts\python -m esptool --chip esp32 --port COM7 --baud 460800 --after no-reset read-flash 0 ALL backups/original.bin
.\.venv\Scripts\python -m esptool --chip esp32 --port COM7 --baud 460800 --after no-reset read-flash 0 ALL backups/original-check.bin
Get-FileHash backups/original.bin,backups/original-check.bin -Algorithm SHA256
```

Check that the two SHA-256 hashes match before uploading. Keep the original flash image private because it includes any saved settings. Use a new filename when backing up another board.

```powershell
.\.venv\Scripts\pio run -t upload --upload-port COM7
.\.venv\Scripts\python tools/setup_board.py COM7 wifi
.\.venv\Scripts\python tools/setup_board.py COM7 status
```

Enter your 2.4 GHz Wi-Fi network, password, NOAA station code, and time zone. Press Enter at the station prompt to keep the current code. New boards default to `KMYF`. Setup suggests the computer's time zone until a zone has been saved. Enter an IANA name such as `America/Los_Angeles` to override it. The board saves the settings and reconnects after restarting. [National Weather Service API documentation](https://www.weather.gov/documentation/services-web-api)

To update individual settings over USB, use these commands from the same Python environment.

```powershell
.\.venv\Scripts\python tools/setup_board.py COM7 station
.\.venv\Scripts\python tools/setup_board.py COM7 timezone
.\.venv\Scripts\python tools/setup_board.py COM7 colors
.\.venv\Scripts\python tools/setup_board.py COM7 clock 24
```

`setup_board.py COM7 wifi` adds the network to the saved list. `networks` lists saved and nearby networks, and `forget` removes a saved network (it prompts for the name, or pass it after the command).

The `colors` command accepts six-digit HTML hex values for the background, text, and accent. Press Enter at a color prompt to keep that value. `clock 12` or `clock 24` sets the clock format, the same as the Settings toggle.

Run `tools/setup_board.py COM7 preview` to send an observation for the saved station from the PC to an unconfigured board for a temporary LCD and SSID check. Resetting the board clears the preview.

## Take an LCD screenshot

On the ILI9341 version of the board, the capture tool reads the current pixels directly from the LCD over USB and saves a 320×240 PNG. Close any serial monitor before running it. A capture takes about 20 seconds.

```powershell
.\.venv\Scripts\python tools/screenshot.py COM7 --output captures/weather.png
```

Choose a new filename for each capture. The `captures` folder is ignored by Git.

## Test Settings on a connected board

Close serial monitors and leave the touchscreen idle while running:

```powershell
.\.venv\Scripts\python tools/test_settings.py COM7
```

This checks progressive scan results and navigation races, recovery after trying a nonexistent network, city/ZIP station search, themes, brightness, manual refresh, and LCD-rendered password masking/key feedback using dummy text. It briefly disconnects Wi-Fi and restores the saved network; it never reads or prints Wi-Fi credentials. Add `--persist` to also test touchscreen station/time-zone changes across reboots, then restore their original values. 

To test saved networks, join a reachable network from the touchscreen list, then check reboot persistence, saved-network fallback, and two-tap forget:

```powershell
.\.venv\Scripts\python tools/test_wifi.py COM7 "Your network"
```

It prompts for the password without echoing it (or reads `WIFIWEATHER_TEST_PASSWORD`) and never prints it. The test also scans while offline, saves a temporary unreachable network to confirm fallback, and then forgets that network.

For timing, caching, reboot persistence, and runtime memory checks:

```powershell
.\.venv\Scripts\python tools/test_slideshow.py COM7
```

With a station in supported satellite coverage, this warms missing solar, satellite, and radar caches, checks screen selections/pagination/last-screen protection, Solar full screen, and the Timer bar toggle, runs the complete and subset tours at five-second intervals, checks single-screen mode and interaction pauses, and confirms that repeated laps and a reboot cause no extra NASA/NOAA/NWS requests while caches are fresh. It restores the original slideshow settings including selections and the Timer bar. USB status includes request-batch counters, cache hits/size, free/minimum heap, and the largest free memory block. Status responses use an FNV-1a checksum; the Python tools report and retry interrupted serial responses rather than mistaking interleaved SDK diagnostics for valid fields.

## Test without the board

A full ESP32 VM does not faithfully emulate this board's SPI display, resistive touch controller, and radio. Instead, the lightweight native harness compiles the **actual production** Settings UI and shared slideshow/cache/imagery policy code, using a fake radio, clock, and drawing recorder. It needs no COM port, network access, or VM.

Use the existing Python environment with PlatformIO installed. The harness uses `clang++` or `g++` if available. If neither is installed, add the optional self-contained compiler:

```powershell
.\.venv\Scripts\python -m pip install ziglang
.\.venv\Scripts\python tools\test_host.py --simulate
.\.venv\Scripts\python -m platformio run
```

The first native build may take a few minutes to populate the compiler cache. Subsequent runs are quick; temporary test executables are removed. Omit `--simulate` to run only regression checks. Tests cover progressive network discovery, scan-status isolation across panels, stable rows/selection, country-channel limits, partial failures, screen-mask migration/selection and page order, 12/24-hour clock formatting, exact dwell/interaction pauses and timer rollover, cache expiry/clock rollback, supported satellite regions, every pixel of cropped/fitted image scaling with bounded output buffers, and the radar GIF decoder. Decoder tests use two real NWS RIDGE radar GIFs in `tests/host/fixtures/`; their decoded pixels must match reference hashes produced independently with Windows GDI+. They also cover interlaced row order, the LZW self-reference case, truncated files, corrupt codes, and wide/zoom radar layouts. Python tests inject interrupted/truncated/checksum-invalid serial replies.

This is a headless behavior simulator, not an interactive replica or a hardware emulator. A successful native test/build does not verify physical Wi-Fi reliability, touch calibration, LCD colors, LittleFS power-loss behavior, or live heap usage. Use `tools/test_settings.py` and `tools/test_slideshow.py` on the board for those checks.
