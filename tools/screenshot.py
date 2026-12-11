"""Save the pixels from the WiFiWeather LCD as a PNG over USB."""

import argparse
import base64
import binascii
from pathlib import Path
import struct
import time
import zlib

from setup_board import open_board, send, wait_for


def read_pixels(port, width, height):
    rows = bytearray()
    deadline = time.monotonic() + 40
    pending = b""
    next_row = 0
    while next_row < height and time.monotonic() < deadline:
        pending += port.readline(1024)
        if len(pending) > 1024:
            raise SystemExit("Invalid screenshot line from the board.")
        if not pending.endswith(b"\n"):
            continue
        line, pending = pending, b""
        if not line.startswith(b"SCREEN_ROW "):
            continue
        parts = line.split(maxsplit=2)
        if len(parts) != 3:
            raise SystemExit(f"Malformed LCD data at row {next_row}.")
        _, number, payload = parts
        if number != str(next_row).encode("ascii"):
            raise SystemExit(f"The LCD capture lost row {next_row}.")
        try:
            row = base64.b64decode(payload.strip(), validate=True)
        except binascii.Error as error:
            raise SystemExit(f"Invalid LCD data at row {next_row}.") from error
        if len(row) != width * 2:
            raise SystemExit(f"The LCD returned an incomplete row {next_row}.")
        rows.append(0)  # PNG filter method 0 for this scanline.
        for (color,) in struct.iter_unpack(">H", row):
            red = color >> 11
            green = (color >> 5) & 63
            blue = color & 31
            rows.extend(((red << 3) | (red >> 2), (green << 2) | (green >> 4), (blue << 3) | (blue >> 2)))
        next_row += 1
    if next_row != height:
        raise SystemExit(f"LCD capture timed out after {next_row} of {height} rows.")
    return rows


def png_chunk(kind, data):
    contents = kind + data
    return struct.pack(">I", len(data)) + contents + struct.pack(">I", zlib.crc32(contents))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="Serial port, for example COM7")
    parser.add_argument("--output", type=Path, default=Path("captures/lcd.png"), help="Path for a new PNG")
    args = parser.parse_args()
    if args.output.exists():
        parser.error("the output file already exists; choose a new path")

    with open_board(args.port) as port:
        send(port, {"command": "screenshot"})
        _, width, height, encoding = wait_for(port, "SCREEN ").split()
        width, height = int(width), int(height)
        if (width, height, encoding) != (320, 240, "RGB565"):
            raise SystemExit("The board returned an unsupported screenshot format.")
        rows = read_pixels(port, width, height)

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("xb") as image:
        image.write(b"\x89PNG\r\n\x1a\n")
        image.write(png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        image.write(png_chunk(b"IDAT", zlib.compress(rows)))
        image.write(png_chunk(b"IEND", b""))
    print(f"Saved {width}x{height} LCD screenshot to {args.output.resolve()}")


if __name__ == "__main__":
    main()
