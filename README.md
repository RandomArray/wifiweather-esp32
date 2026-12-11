# WiFiWeather for ESP32

This port uses the USB-C ESP32-32E 240×320 resistive-touch board. It fetches the latest observation from your chosen National Weather Service station over HTTPS every 15 minutes and shows it on the LCD. Observation dates use `MM/DD/YYYY`. The ESP32 advertises seven weather SSIDs on its current 2.4 GHz channel. They show as locked in Wi-Fi scans. The board runs in station-only mode, so the weather names cannot be joined and have no passwords. This project is a port of the [original WiFiWeather for Onion Omega](https://github.com/RandomArray/wifiweather).

![WiFiWeather LCD showing the temperature, conditions, humidity, dew point, wind, and visibility](docs/wifiweather-lcd.png)

The firmware probes for ILI9341 and ST7789 controllers using the board's SPI wiring. The backlight is on GPIO21, and the screen reset shares the ESP32 reset line. [Board pinout](https://www.lcdwiki.com/2.8inch_ESP32-32E_Display)

## Install from a prebuilt release

The [latest GitHub release](https://github.com/RandomArray/wifiweather-esp32/releases/latest) includes a single flashable image for the 4 MB ESP32-32E board, its SHA-256 checksum, USB setup tools, and step-by-step installation instructions.

## Back up and install

Close any serial monitor before connecting. Replace `COM7` with your board's serial port. On Windows with Python installed, run these from the repository directory.

```powershell
python -m venv .venv
.\.venv\Scripts\python -m pip install platformio 'esptool>=5,<6'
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

Enter your 2.4 GHz Wi-Fi network, password, and NOAA station code. Press Enter at the station prompt to keep the current code. New boards default to `KMYF`. The board saves the settings in flash and reconnects after a restart. To change just the station, run `tools/setup_board.py COM7 station` with the same Python interpreter. [National Weather Service API documentation](https://www.weather.gov/documentation/services-web-api)

Run `tools/setup_board.py COM7 preview` to send an observation for the saved station from the PC to an unconfigured board for a temporary LCD and SSID check. Resetting the board clears the preview.

## Take an LCD screenshot

On the ILI9341 version of the board, the capture tool reads the current pixels directly from the LCD over USB and saves a 320×240 PNG. Close any serial monitor before running it. A capture takes about 20 seconds.

```powershell
.\.venv\Scripts\python tools/screenshot.py COM7 --output captures/weather.png
```

Choose a new filename for each capture. The `captures` folder is ignored by Git.
