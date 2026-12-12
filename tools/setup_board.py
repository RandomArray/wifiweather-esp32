"""Configure a WiFiWeather board or preview a NOAA reading over USB."""

import argparse
from getpass import getpass
from importlib.resources import files
import json
import re
import sys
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


class GarbledRequest(SystemExit):
    """The board received a corrupted line, usually while rebooting or busy."""


def wait_for(port, prefix, timeout=5, echo=True):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = port.readline().decode("utf-8", "replace").strip()
        if line == "FIELD ERROR: invalid request":
            raise GarbledRequest("invalid request")
        if line.startswith("FIELD ERROR:"):
            raise SystemExit(line.removeprefix("FIELD ERROR: "))
        if line.startswith(prefix):
            if echo:
                print(line)
            return line
    raise TimeoutError("WiFiWeather did not reply. Check the COM port and close other serial monitors.")


def read_status(port):
    for _ in range(3):
        send(port, {"command": "status"})
        try:
            line = wait_for(port, "STATUS ", echo=False)
        except (TimeoutError, GarbledRequest):
            print("Status response missing or interrupted; retrying.", file=sys.stderr)
            continue
        body, separator, checksum = line.rpartition(" crc=")
        if separator:
            calculated = 2166136261
            for byte in body.encode("utf-8"):
                calculated = ((calculated ^ byte) * 16777619) & 0xffffffff
            valid = checksum.upper() == f"{calculated:08X}"
        else:
            body = line
            valid = bool(re.search(r"\bversion=0\.[0-3]\.", line)) and "slideshow=" not in line
        fields = body.split()[1:]
        if valid and fields and all("=" in field for field in fields):
            return dict(field.split("=", 1) for field in fields)
        print("Serial diagnostics interrupted status; retrying.", file=sys.stderr)
    raise RuntimeError("Unable to read valid board status after three attempts.")


def prompt_station(current):
    station = input(f"NOAA weather station code [{current}]: ").strip()
    if not station:
        return current
    if len(station) > 16 or not station.isascii() or not station.isalnum():
        raise SystemExit("Station code must contain 1 to 16 ASCII letters or digits.")
    return station.upper()


def timezone_settings(name):
    if not re.fullmatch(r"[A-Za-z0-9_+\-]+(?:/[A-Za-z0-9_+\-]+)*", name) or len(name) >= 48:
        raise SystemExit("Enter an IANA time zone such as America/Los_Angeles or UTC.")
    try:
        data = files("tzdata.zoneinfo").joinpath(*name.split("/")).read_bytes()
    except ModuleNotFoundError as error:
        raise SystemExit("Install the time-zone data with python -m pip install tzdata.") from error
    except (FileNotFoundError, IsADirectoryError) as error:
        raise SystemExit(f"Unknown IANA time zone: {name}") from error
    _, rule, tail = data.rsplit(b"\n", 2)
    if tail or not rule or len(rule) >= 96:
        raise SystemExit(f"This board cannot use the time-zone rule for {name}.")
    return {"timezone": name, "timezone_rule": rule.decode("ascii")}


def prompt_timezone(current):
    try:
        from tzlocal import get_localzone_name

        local = get_localzone_name()
    except (ImportError, OSError, ValueError, KeyError):
        local = current
    default = local if current == "UTC" else current
    return timezone_settings(input(f"IANA time zone [{default}]: ").strip() or default)


def prompt_credentials(current_station, current_zone):
    ssid = input("2.4 GHz Wi-Fi network name: ")
    password = getpass("Wi-Fi password (empty for an open network): ")
    if not 1 <= len(ssid.encode("utf-8")) <= 32:
        raise SystemExit("The network name must contain 1 to 32 bytes.")
    if password and not 8 <= len(password.encode("utf-8")) <= 64:
        raise SystemExit("The password must contain 8 to 64 bytes.")
    return {
        "command": "wifi", "ssid": ssid, "password": password,
        "station": prompt_station(current_station), **prompt_timezone(current_zone),
    }


def prompt_colors(status):
    colors = {"command": "colors"}
    for name in ("background", "text", "accent"):
        value = input(f"{name.capitalize()} color [#{status[name]}]: ").strip().removeprefix("#")
        if value:
            if not re.fullmatch(r"[0-9A-Fa-f]{6}", value):
                raise SystemExit("Colors must contain six hexadecimal digits, such as #124670.")
            colors[name] = int(value, 16)
    return colors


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


def read_networks(port):
    send(port, {"command": "networks"})
    return json.loads(wait_for(port, "NETWORKS ", echo=False).removeprefix("NETWORKS "))


def show_networks(report):
    print("Saved networks (newest first):")
    for name in report["saved"] or ["(none)"]:
        print(f"  {name}{'  [connected]' if name == report['connected'] else ''}")
    if report["nearby"]:
        print("In range from the last scan:")
        for entry in report["nearby"]:
            saved = "  [saved]" if entry["ssid"] in report["saved"] else ""
            print(f"  {entry['ssid']}  {entry['rssi']} dBm{'' if entry['secured'] else '  open'}{saved}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="Serial port, for example COM7")
    parser.add_argument("action", choices=("wifi", "networks", "forget", "station", "timezone", "colors", "clock",
                                           "page", "status", "preview"))
    parser.add_argument("value", nargs="?", metavar="page|hours|ssid",
                        help="page name for page (now, history, moon, solar, satellite, radar, settings, about, menu); "
                             "12 or 24 for clock; saved network name for forget")
    args = parser.parse_args()
    pages = ("now", "history", "moon", "solar", "satellite", "radar", "settings", "about", "menu")
    if args.action in ("page", "clock") and not args.value:
        parser.error(f"the {args.action} command needs a value")
    if args.action not in ("page", "clock", "forget") and args.value:
        parser.error("only the page, clock, and forget commands take a value")
    if args.action == "page" and args.value not in pages:
        parser.error(f"choose a page from: {', '.join(pages)}")
    if args.action == "clock" and args.value not in ("12", "24"):
        parser.error("clock format must be 12 or 24")

    with open_board(args.port) as port:
        status = read_status(port)
        if args.action == "status":
            print("STATUS " + " ".join(f"{key}={value}" for key, value in status.items()))
            return

        station = status.get("station")
        if args.action == "preview":
            command, reply = get_preview(station or "KMYF"), "Weather observation "
        elif not station:
            raise SystemExit("Update the board firmware to configure its weather station.")
        elif args.action == "wifi":
            command, reply = prompt_credentials(station, status.get("timezone", "UTC")), "WIFI SAVED"
        elif args.action == "station":
            command, reply = {"command": "station", "station": prompt_station(station)}, "STATION SAVED"
        elif "timezone" not in status:
            raise SystemExit("Update the board firmware to use this command.")
        elif args.action == "timezone":
            command, reply = {"command": "timezone", **prompt_timezone(status["timezone"])}, "TIMEZONE SAVED"
        elif args.action == "colors":
            command, reply = prompt_colors(status), "COLORS SAVED"
        elif args.action in ("networks", "forget"):
            if "known" not in status:
                raise SystemExit("Update the board firmware to manage saved networks.")
            report = read_networks(port)
            if args.action == "networks":
                show_networks(report)
                return
            name = args.value
            if not name:
                show_networks(report)
                name = input("Network to forget: ").strip()
            if name not in report["saved"]:
                raise SystemExit(f"{name!r} is not a saved network.")
            command, reply = {"command": "forget", "ssid": name}, "NETWORK FORGOTTEN"
        elif args.action == "clock":
            if "clock_hours" not in status:
                raise SystemExit("Update the board firmware to choose a 12/24-hour clock.")
            command, reply = {"command": "clock", "hours": int(args.value)}, "CLOCK SAVED"
        else:
            command, reply = {"command": "page", "page": args.value}, "PAGE "

        send(port, command)
        wait_for(port, reply)
        if args.action == "preview":
            for _ in range(5 if "version" in status else 7):
                wait_for(port, "SSID ")


if __name__ == "__main__":
    try:
        main()
    except (TimeoutError, RuntimeError) as error:
        raise SystemExit(str(error)) from error
