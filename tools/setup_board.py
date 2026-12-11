"""Configure a WiFiWeather board or preview a NOAA reading over USB."""

import argparse
from getpass import getpass
import json
import time
from urllib.request import Request, urlopen

import serial


def open_board(device):
    port = serial.Serial(baudrate=115200, timeout=0.25)
    port.port = device
    port.dtr = False
    port.rts = False
    port.open()
    time.sleep(0.3)
    return port


def send(port, data):
    port.write((json.dumps(data, ensure_ascii=False) + "\n").encode("utf-8"))
    port.flush()


def wait_for(port, prefix, timeout=5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = port.readline().decode("utf-8", "replace").strip()
        if line.startswith("FIELD ERROR:"):
            raise SystemExit(line.removeprefix("FIELD ERROR: "))
        if line.startswith(prefix):
            print(line)
            return line
    raise SystemExit("WiFiWeather did not reply. Check the COM port and close other serial monitors.")


def prompt_station(current):
    station = input(f"NOAA weather station code [{current}]: ").strip()
    if not station:
        return current
    if len(station) > 16 or not station.isascii() or not station.isalnum():
        raise SystemExit("Station code must contain 1 to 16 ASCII letters or digits.")
    return station.upper()


def prompt_credentials(current_station):
    ssid = input("2.4 GHz Wi-Fi network name: ")
    password = getpass("Wi-Fi password (empty for an open network): ")
    if not 1 <= len(ssid.encode("utf-8")) <= 32:
        raise SystemExit("The network name must contain 1 to 32 bytes.")
    if password and not 8 <= len(password.encode("utf-8")) <= 64:
        raise SystemExit("The password must contain 8 to 64 bytes.")
    return {"command": "wifi", "ssid": ssid, "password": password, "station": prompt_station(current_station)}


def get_preview(station):
    request = Request(
        f"https://api.weather.gov/stations/{station}/observations/latest",
        headers={"User-Agent": "WiFiWeather/1.0 (https://github.com/RandomArray/wifiweather)"},
    )
    with urlopen(request, timeout=12) as response:
        properties = json.load(response)["properties"]
    fields = (
        "timestamp", "textDescription", "temperature", "dewpoint", "relativeHumidity",
        "windSpeed", "windDirection", "visibility",
    )
    return {"command": "preview", "station": station, "properties": {key: properties.get(key) for key in fields}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="Serial port, for example COM7")
    parser.add_argument("action", choices=("wifi", "station", "status", "preview"))
    args = parser.parse_args()

    with open_board(args.port) as port:
        send(port, {"command": "status"})
        status = dict(field.split("=", 1) for field in wait_for(port, "STATUS ").split()[1:])
        if args.action == "status":
            return

        station = status.get("station")
        if args.action == "preview":
            command, reply = get_preview(station or "KMYF"), "Weather observation "
        elif not station:
            raise SystemExit("Update the board firmware to configure its weather station.")
        elif args.action == "wifi":
            command, reply = prompt_credentials(station), "WIFI SAVED"
        else:
            command, reply = {"command": "station", "station": prompt_station(station)}, "STATION SAVED"

        send(port, command)
        wait_for(port, reply)
        if args.action == "preview":
            for _ in range(7):
                wait_for(port, "SSID ")


if __name__ == "__main__":
    main()
