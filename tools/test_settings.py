"""Exercise touchscreen Settings over USB without reading Wi-Fi credentials.

The failed-connection test briefly disconnects Wi-Fi, then checks recovery.
--persist also tests station/time-zone saves and restores their original values.
Close serial monitors and leave the touchscreen idle while this runs.
"""

import argparse
import time
import uuid

from setup_board import open_board, send, timezone_settings, read_status
from screenshot import read_pixels


KEYBOARD = (
    ("1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm-_."),
    ("1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM-_."),
    ("!@#$%^&*()", "~`-_=+[]{}", "\\|;:'\",.<>", "/?"),
)


def receive(port, prefix, timeout=5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = port.readline().decode("utf-8", "replace").strip()
        if line.startswith("FIELD ERROR:"):
            raise AssertionError(line)
        if line.startswith(prefix):
            return line
    raise TimeoutError(f"Board did not reply with {prefix!r}")


def status(port):
    return read_status(port)


def until(port, title, predicate, timeout=100):
    deadline = time.monotonic() + timeout
    latest = {}
    while time.monotonic() < deadline:
        try:
            latest = status(port)
        except TimeoutError:
            continue
        if predicate(latest):
            print(f"PASS: {title}", flush=True)
            return latest
        time.sleep(0.3)
    raise AssertionError(f"{title}: {latest}")


def page(port, name):
    send(port, {"command": "page", "page": name})
    receive(port, "PAGE ")
    time.sleep(0.1)


def tap(port, x, y):
    send(port, {"command": "tap", "x": x, "y": y})
    receive(port, "TAP")
    time.sleep(0.08)


def type_text(port, text, mode=0):
    for character in text:
        if character == " ":
            tap(port, 115, 210)
            continue
        target = next(k for k in (mode, 0, 1, 2) if any(character in row for row in KEYBOARD[k]))
        while mode != target:
            tap(port, 35, 210)
            mode = (mode + 1) % 3
        for row, characters in enumerate(KEYBOARD[mode]):
            if character in characters:
                tap(port, (320 - 30 * len(characters)) // 2 + 30 * characters.index(character) + 15,
                    87 + 28 * row)
                break


def lookup(port, query):
    page(port, "settings")
    tap(port, 125, 143)
    tap(port, 125, 80)
    type_text(port, query)
    tap(port, 275, 210)
    until(port, f"Location lookup: {query}", lambda s: s["setup"] == "5" and int(s["setup_count"]) > 0)
    tap(port, 125, 80)
    until(port, f"NOAA stations: {query}", lambda s: s["setup"] == "6" and int(s["setup_count"]) > 1)


def display_controls(port, original):
    colors = ("background", "text", "accent")
    try:
        page(port, "settings")
        tap(port, 125, 175)
        previous = None
        for theme in range(4):
            tap(port, 42 + theme * 76, 96)
            reading = status(port)
            current = tuple(reading[key] for key in colors)
            assert current != previous
            previous = current
        print("PASS: All four display themes selectable", flush=True)
    finally:
        send(port, {"command": "colors", **{key: int(original[key], 16) for key in colors}})
        receive(port, "COLORS SAVED")
    brightness = int(original["brightness"])
    direction = 1 if brightness <= 223 else -1
    tap(port, 235 if direction == 1 else 80, 146)
    assert int(status(port)["brightness"]) == brightness + 32 * direction
    tap(port, 80 if direction == 1 else 235, 146)
    assert int(status(port)["brightness"]) == brightness
    if brightness in (32, 255):
        tap(port, 80 if brightness == 32 else 235, 146)
        assert int(status(port)["brightness"]) == brightness
        print("PASS: Brightness clamps at the boundary", flush=True)
    print("PASS: Brightness changes and restores", flush=True)
    tap(port, 160, 185)
    receive(port, "Weather observation ", timeout=100)
    until(port, "Manual refresh opens live weather", lambda s: s["page"] == "now" and s["source"] == "nws")


def clock_controls(port, original):
    other = "24" if original["clock_hours"] == "12" else "12"
    page(port, "settings")
    for hours in (other, original["clock_hours"]):
        tap(port, 270 if hours == "24" else 180, 210)
        reading = status(port)
        assert reading["clock_hours"] == hours and reading["setup"] == "0", reading
    for value in (0, 13, "24", True):
        send(port, {"command": "clock", "hours": value})
        try:
            receive(port, "CLOCK SAVED")
        except AssertionError as error:
            assert str(error).startswith("FIELD ERROR:")
        else:
            raise AssertionError(f"Invalid clock format accepted: {value!r}")
    assert status(port)["clock_hours"] == original["clock_hours"]
    print("PASS: Settings clock format toggles 12/24-hour and serial rejects invalid formats", flush=True)
    return other


def keyboard_controls(port, original):
    def pixels():
        send(port, {"command": "screenshot"})
        assert receive(port, "SCREEN ").split() == ["SCREEN", "320", "240", "RGB565"]
        return read_pixels(port, 320, 240)

    def glyph(image, column):
        return b"".join(image[y * 961 + 1 + (12 + column * 6) * 3:
                              y * 961 + 1 + (18 + column * 6) * 3] for y in range(59, 67))

    page(port, "settings")
    tap(port, 125, 80)
    until(port, "Wi-Fi scan before keyboard checks", lambda s: s["scan"] == "0")
    tap(port, 275, 210)
    type_text(port, "example-network")
    tap(port, 275, 210)
    type_text(port, "Example123!")
    tap(port, 220, 48)
    tap(port, 25, 87)
    visible = pixels()
    assert glyph(visible, 0) != glyph(visible, 1)
    key_pixel = 79 * 961 + 1 + 14 * 3
    assert visible[key_pixel:key_pixel + 3] == bytes.fromhex(original["text"])
    print("PASS: Password Show and key highlight rendered on the LCD", flush=True)
    tap(port, 220, 48)
    hidden = pixels()
    assert all(glyph(hidden, column) == glyph(hidden, 0) for column in range(1, 12))
    assert hidden[key_pixel:key_pixel + 3] != visible[key_pixel:key_pixel + 3]
    print("PASS: Password Hide restores masking and key highlight clears", flush=True)
    page(port, "settings")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--persist", action="store_true", help="Test station/time-zone writes, then restore them")
    args = parser.parse_args()
    with open_board(args.port) as port:
        original = until(port, "Saved Wi-Fi connected", lambda s: s["wifi"] == "connected")
        # Validate restoration data before changing any persistent settings.
        original_zone = timezone_settings(original["timezone"]) if args.persist else None
        if "slideshow" in original:
            send(port, {"command": "slideshow", "enabled": False})
            receive(port, "SLIDESHOW SAVED")
        try:
            page(port, "settings")
            tap(port, 125, 80)
            tap(port, 200, 210)
            tap(port, 280, 48)
            until(port, "Back during scan preserves Settings rows",
                  lambda s: s["setup"] == "0" and s["setup_count"] == "4" and s["scan"] == "0")
            tap(port, 125, 80)
            tap(port, 200, 210)
            until(port, "Partial Wi-Fi results appear before the scan completes",
                  lambda s: s["scan"] == "1" and int(s["scan_networks"]) > 0 and
                  s["setup_count"] == s["scan_networks"], timeout=20)
            until(port, "Re-entering and rescanning returns networks",
                  lambda s: s["setup"] == "2" and s["scan"] == "0" and int(s["setup_count"]) > 0)
            tap(port, 200, 210)
            tap(port, 275, 210)
            type_text(port, "ww-test-" + uuid.uuid4().hex[:8])
            until(port, "Scan completion does not replace the keyboard",
                  lambda s: s["setup"] == "7" and s["setup_count"] == "0" and s["scan"] == "0")
            tap(port, 275, 210)
            tap(port, 275, 210)
            until(port, "Candidate connection starts", lambda s: s["wifi_trial"] != "0")
            tap(port, 160, 232)
            current = status(port)
            assert current["menu"] == "hidden" and current["setup_busy"] == "1"
            until(port, "Failed connection restores saved Wi-Fi",
                  lambda s: s["wifi_trial"] == "0" and s["wifi"] == "connected" and s["setup_busy"] == "0")
            for query in ("San Diego", "92123"):
                lookup(port, query)
            display_controls(port, original)
            other_clock = clock_controls(port, original)
            keyboard_controls(port, original)
            if args.persist:
                station = "KSAN" if original["station"] != "KSAN" else "KMYF"
                page(port, "settings")
                tap(port, 270 if other_clock == "24" else 180, 210)
                tap(port, 125, 143)
                tap(port, 125, 111)
                type_text(port, station, mode=1)
                tap(port, 275, 210)
                receive(port, "STATION SAVED")
                until(port, "Touchscreen station selection and clock format survive reboot",
                      lambda s: s["station"] == station and s["wifi"] == "connected" and
                      s["clock_hours"] == other_clock)
                page(port, "settings")
                tap(port, 125, 111)
                tap(port, 125, 80 if original["timezone"] != "America/New_York" else 111)
                receive(port, "TIMEZONE SAVED")
                until(port, "Touchscreen time zone survives reboot",
                      lambda s: s["timezone"] != original["timezone"] and s["wifi"] == "connected")
        finally:
            until(port, "Connection test finished before cleanup", lambda s: s["wifi_trial"] == "0")
            if args.persist:
                current = status(port)
                if current["station"] != original["station"]:
                    send(port, {"command": "station", "station": original["station"]})
                    receive(port, "STATION SAVED")
                    until(port, "Original station restored", lambda s: s["station"] == original["station"])
                current = status(port)
                if current["timezone"] != original["timezone"]:
                    send(port, {"command": "timezone", **original_zone})
                    receive(port, "TIMEZONE SAVED")
                    until(port, "Original time zone restored", lambda s: s["timezone"] == original["timezone"])
            page(port, "settings")
            if status(port)["clock_hours"] != original["clock_hours"]:
                send(port, {"command": "clock", "hours": int(original["clock_hours"])})
                receive(port, "CLOCK SAVED")
            if "slideshow" in original:
                send(port, {"command": "slideshow", "enabled": original["slideshow"] == "1"})
                receive(port, "SLIDESHOW SAVED")
        final = until(port, "Live weather and saved settings intact",
                      lambda s: s["wifi"] == "connected" and s["source"] == "nws")
        assert final["station"] == original["station"] and final["timezone"] == original["timezone"]
        assert all(final[key] == original[key] for key in ("background", "text", "accent", "brightness", "clock_hours"))


if __name__ == "__main__":
    main()
