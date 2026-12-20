"""Replay Annex-B clips with access-unit delimiters over WCM1 on localhost."""

import argparse
from fractions import Fraction
from pathlib import Path
import re
import socket
import struct
import time


START_CODE = re.compile(b"\x00\x00\x00?\x01")


def load_clip(path, fps):
    source = path.read_bytes()
    markers = list(START_CODE.finditer(source))
    if not markers or markers[0].start():
        raise ValueError(f"{path}: expected Annex-B H.264")

    frames = []
    config = []
    config_types = set()
    access_unit = []
    keyframe = False
    has_picture = False
    has_delimiter = False
    for index, marker in enumerate(markers):
        end = markers[index + 1].start() if index + 1 < len(markers) else len(source)
        if marker.end() == end:
            raise ValueError(f"{path}: empty NAL unit")
        kind = source[marker.end()] & 31
        nal = source[marker.start():end]
        if kind == 9:
            if has_picture:
                frames.append((keyframe, b"".join(access_unit)))
            access_unit = []
            keyframe = False
            has_picture = False
            has_delimiter = True
        if kind in (7, 8) and not frames and not has_picture:
            config.append(nal)
            config_types.add(kind)
        if kind in (1, 5):
            if not has_delimiter:
                raise ValueError(f"{path}: encode with access-unit delimiters (aud=1)")
            has_picture = True
            keyframe = keyframe or kind == 5
        access_unit.append(nal)
    if has_picture:
        frames.append((keyframe, b"".join(access_unit)))
    if not frames or not frames[0][0] or config_types != {7, 8}:
        raise ValueError(f"{path}: expected SPS/PPS, AUD and an initial IDR frame")
    return b"".join(config), frames, fps


def send_packet(connection, flags, pts_us, payload):
    connection.sendall(struct.pack(">IBq", len(payload), flags, pts_us) + payload)


def replay(connection, clips):
    connection.sendall(b"WCM1")
    start = time.monotonic()
    elapsed = Fraction()
    while True:
        for config, frames, fps in clips:
            send_packet(connection, 2, 0, config)
            for keyframe, payload in frames:
                delay = start + float(elapsed) - time.monotonic()
                if delay > 0:
                    time.sleep(delay)
                send_packet(connection, int(keyframe), int(elapsed * 1_000_000), payload)
                elapsed += 1 / fps


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=9001)
    parser.add_argument("--clip", nargs=2, action="append", required=True, metavar=("FPS", "FILE"))
    args = parser.parse_args()
    try:
        clips = []
        for rate, path in args.clip:
            fps = Fraction(rate)
            if fps <= 0:
                raise ValueError("FPS must be positive")
            clips.append(load_clip(Path(path), fps))
    except (OSError, ValueError, ZeroDivisionError) as error:
        parser.error(str(error))

    with socket.socket() as server:
        server.bind(("127.0.0.1", args.port))
        server.listen(1)
        print(f"WCM1 listening on 127.0.0.1:{args.port}", flush=True)
        while True:
            connection, _ = server.accept()
            with connection:
                connection.settimeout(5)
                try:
                    replay(connection, clips)
                except (ConnectionError, TimeoutError):
                    pass


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
