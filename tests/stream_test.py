#!/usr/bin/env python3
"""Test tools/colibri_viewer.py without a PC: a film plays the Streamer's part.

    ffmpeg -f lavfi -i testsrc2=size=1280x800:rate=30:duration=20 -c:v libx264 -profile:v baseline \\
           -bf 0 -g 60 -tune zerolatency -x264-params aud=1 film.h264
    python3 tests/stream_test.py film.h264              play it, around and around
    python3 tests/stream_test.py film.h264 --cut 5      the connection breaks after 5 s (the viewer comes back)
    python3 tests/stream_test.py film.h264 --slow 1000  a line of 1000 kbit/s
    python3 tests/stream_test.py film.h264 --end ended  ... or refused: the person at the PC ends it after 5 s
"""
import argparse, os, queue, re, struct, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "tools"))
import colibri_viewer as viewer


def pictures(film):
    """The film's pictures (it was made with aud=1: each begins with an access unit delimiter)."""
    return [p for p in re.split(rb"(?=\x00\x00\x00\x01\x09)", open(film, "rb").read()) if p]


def play(a):
    """What the Streamer does on the PC, on this program's own input and output."""
    out, said, start = sys.stdout.buffer, queue.Queue(), time.monotonic()
    film, number, shown, go, key, sent_at = pictures(a.film), 0, 0, False, True, {}
    threading.Thread(target=lambda: [said.put(line) for line in sys.stdin] and said.put(None), daemon=True).start()

    def send(kind, data):
        p = viewer.packet(kind, data)
        for i in range(0, len(p), 4096):
            out.write(p[i:i + 4096])
            out.flush()
            if a.slow:
                time.sleep(len(p[i:i + 4096]) * 8 / a.slow / 1000)

    out.write(viewer.HELLO)
    send("s", b"asking")
    time.sleep(2)
    send("s", b"on 1280 800")
    at, second, delay, skipped = 0, 0, 0, 0
    while True:
        while not said.empty():
            line = said.get().strip()
            if line == "g": go = True
            if line == "p": go = False
            if line == "k": key, shown = True, number
            if line[:2] == "a ":
                shown = int(line[2:])
                delay = int((time.monotonic() - sent_at.get(shown, time.monotonic())) * 1000)
        now = time.monotonic() - start
        if a.cut and now > a.cut:
            os._exit(255)
        if a.end and now > 5:
            return send("s", a.end.encode())
        if now > second:
            second += 1
            send("i", struct.pack(">Bh", 75, delay))
            print("%3d s: %d sent, %d shown, %d ms, %d times waited" % (now, number, shown, delay, skipped), file=sys.stderr)
        if go and number - shown >= 3:
            skipped += 1
        elif go:
            picture = film[at % len(film)]
            if key and b"\x00\x00\x01\x67" not in picture:      # (a film cannot leave pictures out: on to the next key)
                at += 1
                continue
            key, at, number = False, at + 1, number + 1
            sent_at[number] = time.monotonic()
            send("v", struct.pack(">IB", number, b"\x00\x00\x01\x67" in picture) + picture)
            send("m", struct.pack(">hh", 100 + number % 1000, 300))
        time.sleep(1 / 30)


if __name__ == "__main__":
    a = argparse.ArgumentParser()
    a.add_argument("film")
    a.add_argument("--cut", type=float)
    a.add_argument("--slow", type=float)
    a.add_argument("--end", choices=["ended", "refused"])
    a.add_argument("--no-browser", action="store_true")
    a.add_argument("--play", action="store_true", help=argparse.SUPPRESS)
    a = a.parse_args()
    if a.play:
        play(a)
    else:
        options = {"open_page": lambda link: None} if a.no_browser else {}
        sys.exit(viewer.watch_pc(lambda again: [sys.executable, __file__, "--play"] + sys.argv[1:], **options))
