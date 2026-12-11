# WiFiWeather for ESP32

This port uses the USB-C ESP32-32E 240×320 resistive-touch board. It fetches the latest observation from your chosen National Weather Service station over HTTPS every 15 minutes. The LCD shows the current local time and uses `MM/DD/YYYY` for dates. The ESP32 broadcasts five locked, read-only weather SSIDs on its 2.4 GHz channel. They carry conditions, temperature with dew point, humidity, wind speed with direction, and visibility. This project is a port of the [original WiFiWeather for Onion Omega](https://github.com/RandomArray/wifiweather).

![WiFiWeather Now page showing local time, current conditions, and the weather icon](docs/wifiweather-lcd.png)

The firmware probes for ILI9341 and ST7789 controllers using the board's SPI wiring. The backlight is on GPIO21, and the screen reset shares the ESP32 reset line. [Board pinout](https://www.lcdwiki.com/2.8inch_ESP32-32E_Display)

## Use the touchscreen

Swipe left or right to cycle through pages. Tap the bottom handle or drag upward from it to open the page menu over the current screen. Tap a page to jump to it. Swipe down on the menu, tap above it, or tap **X** to dismiss it.

- **Now** shows the station, local clock, current conditions, and a weather icon.
- **History** graphs temperature and humidity over the last 24 hours. The board takes an initial set of readings from NOAA and saves new readings to flash as they arrive. Gaps in station data can leave breaks in the graph.
- **Moon** shows the estimated phase, illumination, lunar age, waxing or waning trend, and local dates for the next new and full moons.
- **Settings** has four color presets, brightness controls, and a manual weather refresh.
- **About** shows the installed firmware version, display type, station, time zone, and project address.

## Install from a prebuilt release

The [latest GitHub release](https://github.com/RandomArray/wifiweather-esp32/releases/latest) includes a single flashable image for the 4 MB ESP32-32E board, its SHA-256 checksum, USB setup tools, and step-by-step installation instructions.

## Back up and install

Close any serial monitor before connecting. Replace `COM7` with your board's serial port. On Windows with Python installed, run these from the repository directory.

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
```

The `colors` command accepts six-digit HTML hex values for the background, text, and accent. Press Enter at a color prompt to keep that value.

Run `tools/setup_board.py COM7 preview` to send an observation for the saved station from the PC to an unconfigured board for a temporary LCD and SSID check. Resetting the board clears the preview.

## Take an LCD screenshot

On the ILI9341 version of the board, the capture tool reads the current pixels directly from the LCD over USB and saves a 320×240 PNG. Close any serial monitor before running it. A capture takes about 20 seconds.

```powershell
.\.venv\Scripts\python tools/screenshot.py COM7 --output captures/weather.png
```

Choose a new filename for each capture. The `captures` folder is ignored by Git.
