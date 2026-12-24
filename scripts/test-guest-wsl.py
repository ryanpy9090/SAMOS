#!/usr/bin/env python3
"""SAMOS guest OS headless test harness (runs inside WSL/Linux).

Launches the guest system UI with framebuffers redirected to /tmp files,
injects touch events, and dumps the guest framebuffer to PNG images so the
One UI rendering can be verified without a device.

Usage: python3 test-guest-wsl.py [binary] [outdir]
"""
import os
import struct
import subprocess
import sys
import time
import zlib

FB_W, FB_H = 1440, 2304
FB_HDR = 64
BIN = sys.argv[1] if len(sys.argv) > 1 else "/tmp/samos-test/samos-ui"
OUT = sys.argv[2] if len(sys.argv) > 2 else "/tmp/samos-test/shots"
FB = "/tmp/samos-test/fb0"
TOUCH = "/tmp/samos-test/touch"

os.makedirs(OUT, exist_ok=True)
for f in (FB, TOUCH):
    if os.path.exists(f):
        os.remove(f)

env = dict(os.environ, SAMOS_FB=FB, SAMOS_TOUCH=TOUCH)
proc = subprocess.Popen([BIN], env=env, stdout=open("/tmp/samos-test/guest.out", "wb"),
                        stderr=subprocess.STDOUT)


def read_header():
    with open(FB, "rb") as f:
        h = f.read(FB_HDR)
    words = struct.unpack("<16I", h)
    return words  # magic, ver, w, h, fmt, seq, state, touches


def wait_state(state, timeout=10):
    t0 = time.time()
    while time.time() - t0 < timeout:
        try:
            w = read_header()
            if w[6] == state and w[5] > 0:
                return w
        except FileNotFoundError:
            pass
        time.sleep(0.05)
    raise SystemExit("timeout waiting for state %d (header: %s)" % (state, w if 'w' in dir() else None))


def tap(x, y):
    write_ev(0, x, y)
    time.sleep(0.06)
    write_ev(2, x, y)
    time.sleep(0.12)


def swipe(x0, y0, x1, y1, steps=8):
    write_ev(0, x0, y0)
    time.sleep(0.05)
    for i in range(1, steps + 1):
        write_ev(1, x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps)
        time.sleep(0.03)
    write_ev(2, x1, y1)
    time.sleep(0.15)


_ev_seq = [1]

def write_ev(t, x, y):
    with open(TOUCH, "ab") as f:
        f.write(struct.pack("<iiii", t, int(x), int(y), _ev_seq[0]))
    _ev_seq[0] += 1


def shot(name, min_seq=None):
    time.sleep(0.35)
    w = read_header()
    if min_seq is not None and w[5] < min_seq:
        print("WARN: %s seq %d < %d" % (name, w[5], min_seq))
    with open(FB, "rb") as f:
        data = f.read()
    px = data[FB_HDR:]
    # PNG: RGBA8, no interlace
    raw = b"".join(b"\x00" + px[y * FB_W * 4:(y + 1) * FB_W * 4] for y in range(FB_H))
    def chunk(tag, payload):
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)
    ihdr = struct.pack(">IIBBBBB", FB_W, FB_H, 8, 6, 0, 0, 0)
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
           + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
    path = os.path.join(OUT, name + ".png")
    with open(path, "wb") as f:
        f.write(png)
    print("shot %-18s state=%d seq=%d touches=%d -> %s" % (name, w[6], w[5], w[7], path))
    return w


def wait_boot_done():
    wait_state(1, timeout=10)
    time.sleep(0.5)


try:
    wait_boot_done()
    shot("01_home")

    # app drawer via swipe up
    swipe(720, 1900, 720, 1200)
    wait_state(2)
    shot("02_drawer")
    swipe(720, 900, 720, 1700)  # swipe down closes
    wait_state(1)
    time.sleep(0.3)

    # calculator: grid col1 row0 -> center (474, 846)
    tap(474, 846)
    wait_state(3)
    time.sleep(0.3)
    shot("03_calculator")
    # 7 8 x 6 =  => 468 (keypad geometry: gx=157.5, gy=760, cell 348x258)
    gx, gy, bw, bh, gap = (FB_W - 4 * 330 - 3 * 18) // 2, 760, 330, 240, 18
    def key(r, c):
        tap(gx + c * (bw + gap) + bw / 2, gy + r * (bh + gap) + bh / 2)
    key(1, 0)  # 7
    key(1, 1)  # 8
    key(1, 3)  # *
    key(2, 2)  # 6
    key(4, 3)  # =
    time.sleep(0.3)
    shot("04_calculator_468")

    # home via gesture bar, then Settings (grid col0 row0 center 180,846)
    tap(720, FB_H - 54)
    wait_state(1)
    tap(180, 846)
    wait_state(3)
    shot("05_settings")
    # Display row (y 920..1110)
    tap(720, 1015)
    time.sleep(0.3)
    shot("06_display")
    # dark mode toggle (x FB_W-196=1244, y 400)
    tap(1244, 400)
    time.sleep(0.4)
    shot("07_display_dark")
    tap(100, 180)  # back
    time.sleep(0.3)
    shot("08_settings_dark")
    tap(720, FB_H - 54)  # home
    wait_state(1)
    # reset light mode for remaining shots
    tap(180, 846); wait_state(3)
    tap(720, 1015)
    tap(1244, 400)
    tap(100, 180)
    tap(720, FB_H - 54)
    wait_state(1)

    # Messages from dock (dock icons x = 356, 588, 820, 1052; y center 2030)
    tap(588, 2030)
    wait_state(3)
    shot("09_messages")
    tap(720, 440)  # open first chat
    time.sleep(0.3)
    shot("10_chat")
    tap(720, FB_H - 108 - 160 + 55)  # input bar -> keyboard
    time.sleep(0.3)
    shot("11_keyboard")
    # type "hi"
    ky = FB_H - 108 - 500
    kw, gap = 118, 10
    x0 = (FB_W - (10 * kw + 9 * gap)) // 2
    tap(x0 + 0 * (kw + gap) + kw / 2, ky + 60)   # q
    tap(x0 + 7 * (kw + gap) + kw / 2, ky + 60)   # i
    tap(FB_W - 180, ky + 3 * 130 + 60)           # send
    time.sleep(0.3)
    shot("12_chat_sent")

    # Camera from dock
    tap(720, FB_H - 54)
    wait_state(1)
    tap(820, 2030)
    wait_state(3)
    time.sleep(0.3)
    shot("13_camera")
    tap(720, FB_H - 360)  # shutter
    time.sleep(0.8)
    shot("14_camera_captured")

    # Gallery from dock
    tap(720, FB_H - 54)
    wait_state(1)
    tap(1052, 2030)
    wait_state(3)
    time.sleep(0.5)
    shot("15_gallery")
    tap(720, 700)  # open first photo
    time.sleep(0.3)
    shot("16_photo_view")
    tap(100, 180)
    tap(720, FB_H - 54)

    # Clock (grid col2 row0: center (900, 846))
    wait_state(1)
    tap(900, 846)
    wait_state(3)
    time.sleep(0.3)
    shot("17_clock")

    # Phone from dock: dial 505
    tap(720, FB_H - 54)
    wait_state(1)
    tap(356, 2030)
    wait_state(3)
    tap(720, 480 + 1 * 300 + 150)   # '5'
    tap(720, 480 + 3 * 300 + 150)   # '0'
    tap(720, 480 + 1 * 300 + 150)   # '5'
    time.sleep(0.3)
    shot("18_phone_dial")
    tap(720, 480 + 4 * 300 + 140)   # call
    time.sleep(0.5)
    shot("19_calling")
    tap(720, FB_H - 420)            # end call -> home
    wait_state(1)
    shot("20_back_home")

    print("SCENARIO OK")
finally:
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except Exception:
        proc.kill()
    with open("/tmp/samos-test/guest.out") as f:
        print("---- guest stdout ----")
        print(f.read())
