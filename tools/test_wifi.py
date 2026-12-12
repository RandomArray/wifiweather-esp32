"""Exercise saved Wi-Fi networks on a WiFiWeather board over USB.

Joins NETWORK from the touchscreen list, checks it is remembered, then saves an
unreachable decoy as the most recent network and verifies the board falls back
to NETWORK on its own. The decoy is forgotten from the Saved panel afterwards.
Set WIFIWEATHER_TEST_PASSWORD to skip the password prompt. Credentials are never
written to disk or printed.
"""

import argparse
from getpass import getpass
import json
import os
import time
import uuid

from setup_board import open_board, send, wait_for
from test_settings import page, receive, status, tap, type_text, until

ROW_TOP, ROW_HEIGHT, ROWS = 69, 32, 4


def networks(port):
    send(port, {"command": "networks"})
    return json.loads(wait_for(port, "NETWORKS ", echo=False).removeprefix("NETWORKS "))


def tap_row(port, index, count):
    """Page a Settings list to a row and tap it."""
    for _ in range(index // ROWS):
        tap(port, 115, 210)
    tap(port, 160, ROW_TOP + (index % ROWS) * ROW_HEIGHT + 12)
    assert index < count


def join_from_list(port, ssid, password):
    page(port, "settings")
    tap(port, 125, 80)
    until(port, "Wi-Fi list opens and scans", lambda s: s["setup"] == "2")
    until(port, "Scan finishes", lambda s: s["scan"] == "0", timeout=40)
    nearby = [entry["ssid"] for entry in networks(port)["nearby"]]
    assert ssid in nearby, f"{ssid!r} not in range"
    tap_row(port, nearby.index(ssid), len(nearby))
    current = status(port)
    if current["setup"] == "7":
        type_text(port, password)
        tap(port, 275, 210)
    else:
        assert current["wifi_trial"] != "0", current
    receive(port, "WIFI SAVED", timeout=40)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("network", help="Wi-Fi network in range to join from the touchscreen")
    args = parser.parse_args()
    password = os.environ.get("WIFIWEATHER_TEST_PASSWORD") or getpass(f"Password for {args.network}: ")
    with open_board(args.port) as port:
        before = until(port, "Board reports saved networks", lambda s: "known" in s)
        if before["wifi"] != "connected":
            until(port, "Offline board still scans for networks",
                  lambda s: int(s["scan_networks"]) > 0, timeout=90)
        report = networks(port)
        if args.network in report["saved"]:
            print(f"NOTE: {args.network} is already saved; testing one-tap rejoin")
        join_from_list(port, args.network, password)
        joined = until(port, "Joined from the touchscreen list and rebooted",
                       lambda s: s["wifi"] == "connected" and s["link"] == "4", timeout=60)
        report = networks(port)
        assert report["saved"][0] == args.network and report["connected"] == args.network
        print(f"PASS: {args.network} remembered first among {joined['known']} saved networks", flush=True)

        page(port, "settings")
        tap(port, 125, 80)
        until(port, "Scan finishes", lambda s: s["scan"] == "0", timeout=40)
        nearby = [entry["ssid"] for entry in networks(port)["nearby"]]
        tap_row(port, nearby.index(args.network), len(nearby))
        current = status(port)
        assert current["wifi_trial"] == "0" and current["setup"] == "2"
        print("PASS: Tapping the connected network keeps the connection", flush=True)

        decoy = "ww-test-" + uuid.uuid4().hex[:8]
        send(port, {"command": "wifi", "ssid": decoy, "password": "not-a-real-key"})
        receive(port, "WIFI SAVED")
        started = time.monotonic()
        until(port, "Unreachable newest network falls back to a saved one in range",
              lambda s: s["wifi"] == "connected", timeout=120)
        print(f"PASS: Reconnected after {time.monotonic() - started:.0f} s", flush=True)
        report = networks(port)
        assert report["connected"] == args.network and report["saved"][0] == args.network
        assert report["saved"][1] == decoy
        print("PASS: The network that worked moves back to the front", flush=True)

        page(port, "settings")
        tap(port, 125, 80)
        tap(port, 210, 48)
        until(port, "Saved panel lists every network",
              lambda s: s["setup"] == "10" and s["setup_count"] == str(len(report["saved"])))
        tap_row(port, 1, len(report["saved"]))
        assert networks(port)["saved"] == report["saved"], "one tap must not forget"
        tap_row(port, 1, len(report["saved"]))
        receive(port, "NETWORK FORGOTTEN")
        after = networks(port)
        assert decoy not in after["saved"] and after["saved"][0] == args.network
        assert status(port)["wifi"] == "connected"
        print("PASS: Two taps forget a saved network without dropping the connection", flush=True)
        page(port, "now")


if __name__ == "__main__":
    main()
