"""Build and run production UI/policy tests without a board. Optional --simulate prints a tour."""

import argparse
from contextlib import redirect_stderr
from io import StringIO
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from setup_board import read_status

ROOT = Path(__file__).resolve().parents[1]


def framed(body):
    checksum = 2166136261
    for byte in body.encode():
        checksum = ((checksum ^ byte) * 16777619) & 0xffffffff
    return f"{body} crc={checksum:08X}"


class FakePort:
    def __init__(self, *lines):
        self.lines = iter(line for message in lines for line in message.splitlines())
        self.writes = []

    def write(self, data):
        self.writes.append(data)

    def flush(self):
        pass

    def readline(self):
        return (next(self.lines) + "\n").encode()


class StatusTransport(unittest.TestCase):
    def test_checksum_discards_interleaved_and_truncated_responses(self):
        body = "STATUS wifi=connected version=0.4.0+dev.1 slideshow=1 slide_screens=767"
        interrupted = framed(body).replace("wifi=connected", "wifi=con[E][ssl_client.cpp]failed\nnected")
        for corrupt in (interrupted, body, "STATUS wifi=connected", framed(body)[:-1] + "X", framed(body + " malformed")):
            with self.subTest(corrupt=corrupt), redirect_stderr(StringIO()) as warning:
                port = FakePort(corrupt, framed(body))
                self.assertEqual(read_status(port)["slide_screens"], "767")
                self.assertEqual(len(port.writes), 2)
                self.assertIn("interrupted", warning.getvalue())

    def test_retries_are_bounded_and_fail_explicitly(self):
        port = FakePort(*["STATUS corrupt"] * 3)
        with redirect_stderr(StringIO()), self.assertRaises(RuntimeError):
            read_status(port)
        self.assertEqual(len(port.writes), 3)

    def test_garbled_request_is_resent(self):
        body = "STATUS wifi=connected version=0.5.0 page=now"
        port = FakePort("FIELD ERROR: invalid request", framed(body))
        with redirect_stderr(StringIO()):
            self.assertEqual(read_status(port)["page"], "now")
        self.assertEqual(len(port.writes), 2)

    def test_timeout_retries_and_legacy_compatibility(self):
        legacy = "STATUS wifi=connected version=0.3.0 page=now"
        port = FakePort(legacy)
        with patch("setup_board.wait_for", side_effect=[TimeoutError(), legacy]), redirect_stderr(StringIO()):
            self.assertEqual(read_status(port)["page"], "now")
        self.assertEqual(len(port.writes), 2)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--simulate", action="store_true")
    args = parser.parse_args()
    compiler = shutil.which("clang++") or shutil.which("g++")
    if compiler:
        command = [compiler]
    else:
        try:
            import ziglang
        except ImportError as error:
            raise SystemExit("Install a C++ compiler, or run: python -m pip install ziglang") from error
        command = [sys.executable, "-m", "ziglang", "c++"]
    with tempfile.TemporaryDirectory(prefix="wifiweather-host-") as directory:
        executable = Path(directory) / ("behavior.exe" if sys.platform == "win32" else "behavior")
        subprocess.run(command + [
            "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O0", "-g", "-D_POSIX_THREAD_SAFE_FUNCTIONS",
            "-I", str(ROOT / "tests" / "host" / "fakes"), "-I", str(ROOT / "src"),
            f'-DHOST_FIXTURES="{(ROOT / "tests" / "host" / "fixtures").as_posix()}"',
            str(ROOT / "tests" / "host" / "behavior.cpp"), str(ROOT / "src" / "setup_ui.cpp"),
            str(ROOT / "src" / "view_policy.cpp"), str(ROOT / "src" / "gif_decoder.cpp"),
            str(ROOT / "src" / "clock.cpp"), str(ROOT / "src" / "wifi_networks.cpp"), "-o", str(executable),
        ], check=True, cwd=ROOT)
        subprocess.run([str(executable)] + (["--simulate"] if args.simulate else []), check=True)
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(StatusTransport))
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
