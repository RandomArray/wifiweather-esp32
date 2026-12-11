"""Verify selected slideshow timing, persistent imagery caching, and memory on a board.

Needs internet to warm missing caches. Reboots once using the saved station,
then restores the original slideshow setting. Leave the touchscreen idle.
"""

import argparse
import time

from setup_board import open_board, send
from test_settings import page, tap, receive, status, until


ALL_SCREENS = (1 << 11) - 1
VIEWS = [("now", None), ("history", None), ("moon", None),
         ("solar", 0), ("solar", 1), ("solar", 2), ("solar", 3),
         ("satellite", None), ("radar", None), ("settings", None), ("about", None)]


def configure(port, enabled, seconds, screens=None, bar=None):
    command = {"command": "slideshow", "enabled": enabled, "seconds": seconds}
    if screens is not None:
        command["screens"] = screens
    if bar is not None:
        command["bar"] = bar
    send(port, command)
    receive(port, "SLIDESHOW SAVED")


def identity(reading):
    return reading["page"], int(reading["solar_band"]) if reading["page"] == "solar" else None


def requests(reading):
    return (int(reading["image_requests"]), int(reading["metrics_requests"]), int(reading["satellite_requests"]),
            int(reading["radar_requests"]))


def same_requests(before, after):
    # Radar legitimately refreshes every five minutes, so a long run may see one scheduled update.
    return before[:3] == after[:3] and 0 <= after[3] - before[3] <= 1


def visit_filters(port):
    page(port, "solar")
    for band in range(4):
        tap(port, 42 + 76 * band, 205)
        until(port, f"Solar filter {band} ready",
              lambda s: s["solar_band"] == str(band) and int(s["solar_bytes"]) > 0 and s["solar_pending"] == "0")


def solar_full_screen(port):
    page(port, "solar")
    tap(port, 42, 205)
    until(port, "Solar filter 0 ready", lambda s: s["solar_band"] == "0" and int(s["solar_bytes"]) > 0)
    before = requests(status(port))
    tap(port, 86, 114)
    assert status(port)["solar_full"] == "1"
    tap(port, 196, 205)
    reading = status(port)
    assert reading["solar_full"] == "0" and reading["solar_band"] == "0", reading
    tap(port, 300, 230)
    assert status(port)["solar_full"] == "0" and status(port)["menu"] == "shown"
    page(port, "solar")
    tap(port, 86, 114)
    page(port, "solar")
    assert status(port)["solar_full"] == "1"
    tap(port, 300, 232)
    reading = status(port)
    assert reading["solar_full"] == "0" and reading["menu"] == "hidden", reading
    tap(port, 86, 114)
    page(port, "now")
    assert status(port)["solar_full"] == "0"
    assert requests(status(port)) == before
    print("PASS: Tapping the sun goes full screen; any tap returns without changing filters or downloading", flush=True)


def controls(port):
    page(port, "settings")
    tap(port, 125, 175)
    tap(port, 160, 210)
    assert status(port)["setup"] == "8"


def visit_satellite(port):
    page(port, "satellite")
    until(port, "Satellite cache ready",
          lambda s: int(s["satellite_bytes"]) > 0 and s["satellite_pending"] == "0")
    reading = status(port)
    before = requests(reading)
    original_fit = int(reading["satellite_fit"])
    for fit in (1 - original_fit, original_fit):
        tap(port, 160, 110)
        assert status(port)["satellite_fit"] == str(fit)
    assert requests(status(port)) == before


def visit_radar(port):
    page(port, "radar")
    until(port, "Radar cache ready", lambda s: int(s["radar_bytes"]) > 0 and s["radar_pending"] == "0", timeout=60)
    reading = status(port)
    assert len(reading["radar_site"]) == 4, reading
    before = requests(reading)
    original_zoom = int(reading["radar_zoom"])
    for zoom in (1 - original_zoom, original_zoom):
        tap(port, 160, 110)
        assert status(port)["radar_zoom"] == str(zoom)
    assert requests(status(port)) == before


def bar_controls(port):
    configure(port, False, 5, ALL_SCREENS, bar=True)
    controls(port)
    tap(port, 256, 167)
    reading = status(port)
    assert reading["slide_bar"] == "0" and reading["setup"] == "8", reading
    tap(port, 256, 167)
    assert status(port)["slide_bar"] == "1"
    configure(port, False, 5, bar=False)
    assert status(port)["slide_bar"] == "0"
    for value in (2, "no", 1):
        send(port, {"command": "slideshow", "bar": value})
        try:
            receive(port, "SLIDESHOW SAVED")
        except AssertionError as error:
            assert str(error).startswith("FIELD ERROR:")
        else:
            raise AssertionError(f"Invalid bar value accepted: {value!r}")
    configure(port, False, 5, bar=True)
    print("PASS: Timer bar toggles from the Slideshow panel and serial, rejecting non-boolean values", flush=True)


def selected_controls(port):
    configure(port, False, 5, 1)
    controls(port)
    tap(port, 100, 167)
    assert status(port)["setup"] == "9"
    tap(port, 125, 80)
    assert status(port)["slide_screens"] == "1"
    tap(port, 125, 112)
    assert status(port)["slide_screens"] == "3"
    tap(port, 112, 210)
    tap(port, 112, 210)
    tap(port, 125, 80)
    assert status(port)["slide_screens"] == str(3 | (1 << 8))
    tap(port, 125, 112)
    assert status(port)["slide_screens"] == str(3 | (1 << 8) | (1 << 9))
    tap(port, 125, 144)
    assert status(port)["slide_screens"] == str(3 | (1 << 8) | (1 << 9) | (1 << 10))
    print("PASS: Screen checklist paginates, toggles radar/Settings/About and protects the last selected screen", flush=True)


def verify_tour(port, screens):
    configure(port, False, 5, screens)
    controls(port)
    tap(port, 160, 197)
    expected = [view for index, view in enumerate(VIEWS) if screens & (1 << index)]
    expected.append(expected[0])
    current = status(port)
    assert identity(current) == expected[0]
    changed = time.monotonic()
    counters = requests(current)
    for index, target in enumerate(expected[1:], 1):
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            current = status(port)
            if identity(current) != expected[index - 1]:
                break
            time.sleep(0.15)
        assert identity(current) == target, (target, current)
        now = time.monotonic()
        assert 4.4 <= now - changed <= 6.5, (target, now - changed)
        changed = now
    assert same_requests(counters, requests(current)), (counters, requests(current))
    print(f"PASS: Selected {len(expected) - 1}-view tour cycles at five-second intervals without downloads", flush=True)
    return counters


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    args = parser.parse_args()
    with open_board(args.port) as port:
        original = until(port, "Connected with a usable cache",
                         lambda s: s["wifi"] == "connected" and s["cache_ready"] == "1" and s["source"] == "nws")
        try:
            configure(port, False, 5, ALL_SCREENS)
            for value in (0, 4, 301, 65541, -1, "5"):
                send(port, {"command": "slideshow", "seconds": value})
                try:
                    receive(port, "SLIDESHOW SAVED")
                except AssertionError as error:
                    assert str(error).startswith("FIELD ERROR:")
                else:
                    raise AssertionError(f"Invalid interval accepted: {value!r}")
            assert status(port)["slide_seconds"] == "5"
            for value in (0, ALL_SCREENS + 1, -1, "1"):
                send(port, {"command": "slideshow", "screens": value})
                try:
                    receive(port, "SLIDESHOW SAVED")
                except AssertionError as error:
                    assert str(error).startswith("FIELD ERROR:")
                else:
                    raise AssertionError(f"Invalid screen mask accepted: {value!r}")
            print("PASS: Interval validation rejects invalid/overflow values", flush=True)

            visit_filters(port)
            visit_satellite(port)
            visit_radar(port)
            before = status(port)
            visit_filters(port)
            visit_satellite(port)
            visit_radar(port)
            after = status(port)
            assert requests(before) == requests(after)
            assert int(after["cache_hits"]) >= int(before["cache_hits"]) + 4
            assert after["cache_bytes"] == before["cache_bytes"]
            print("PASS: Revisiting all filters, satellite and radar causes zero network requests or cache growth",
                  flush=True)
            solar_full_screen(port)

            subset = (1 << 2) | (1 << 5) | (1 << 8)
            configure(port, False, 10, subset)
            send(port, {"command": "station", "station": original["station"]})
            receive(port, "STATION SAVED")
            until(port, "Saved slideshow interval survives reboot",
                  lambda s: s["slide_seconds"] == "10" and s["slide_screens"] == str(subset) and
                  s["wifi"] == "connected" and s["source"] == "nws")
            visit_filters(port)
            visit_satellite(port)
            visit_radar(port)
            after = status(port)
            assert requests(after) == (0, 0, 0, 0), after
            assert int(after["satellite_cache_hits"]) > 0 and int(after["radar_cache_hits"]) > 0
            print("PASS: Images, radar and shared NOAA metrics survive reboot without downloading again", flush=True)

            selected_controls(port)
            bar_controls(port)
            configure(port, False, 5, ALL_SCREENS)
            controls(port)
            tap(port, 45, 145)
            assert status(port)["slide_seconds"] == "5"
            tap(port, 270, 145)
            assert status(port)["slide_seconds"] == "10"
            tap(port, 45, 145)
            tap(port, 160, 88)
            assert status(port)["slideshow"] == "1"
            time.sleep(36)
            reading = status(port)
            assert reading["setup"] == "8" and reading["slide_paused"] == "1"
            print("PASS: Touch controls save timing and Settings remain paused beyond the idle timeout", flush=True)

            verify_tour(port, ALL_SCREENS)
            counters = verify_tour(port, subset)

            tap(port, 160, 50)
            held = identity(status(port))
            time.sleep(7)
            current = status(port)
            assert identity(current) == held and current["slide_paused"] == "1"
            print("PASS: Touch pauses auto-advance", flush=True)
            until(port, "Slideshow automatically resumes after the interaction grace period",
                  lambda s: identity(s) != held, timeout=36)
            assert same_requests(counters, requests(status(port)))

            configure(port, False, 5, 1 << 2)
            controls(port)
            tap(port, 160, 197)
            time.sleep(7)
            assert status(port)["page"] == "moon"
            print("PASS: A single selected screen stays selected across cycle deadlines", flush=True)

            configure(port, False, 5)
            page(port, "moon")
            time.sleep(6)
            assert status(port)["page"] == "moon"
            print("PASS: Disabled slideshow stays on the selected page", flush=True)
            current = status(port)
            assert int(current["min_heap"]) >= 30000, current
            assert int(current["largest_heap"]) >= 40000, current
            print(f"PASS: Heap minimum {current['min_heap']} bytes; largest block {current['largest_heap']} bytes; "
                  f"cache {current['cache_bytes']} bytes", flush=True)
        finally:
            configure(port, original["slideshow"] == "1", int(original["slide_seconds"]), int(original["slide_screens"]),
                      original["slide_bar"] == "1")
            page(port, "settings")


if __name__ == "__main__":
    main()
