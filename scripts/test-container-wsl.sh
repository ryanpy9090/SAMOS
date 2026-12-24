#!/usr/bin/env bash
# SAMOS container end-to-end test (WSL/Linux): boots the guest system UI through
# the REAL guest-runner ptrace container (x86_64 build) and verifies that path
# translation delivers the guest framebuffer + touch input inside the rootfs.
set -euo pipefail
WD="${SAMOS_TEST_DIR:-$(cd "$(dirname "$0")/.." && pwd)/build/wsl-test}"
mkdir -p "$WD"
REPO="$(cd "$(dirname "$0")/.." && pwd)"
STAGE="$WD/rootfs"

rm -rf "$STAGE"
mkdir -p "$STAGE/system/bin" "$STAGE/dev/input"

echo "== build guest (x86_64) =="
gcc -O2 -Wall -static -pthread -o "$STAGE/system/bin/samos-init" "$REPO/native/test-image/samos_ui.c" -lm

cat > "$STAGE/manifest.json" <<'EOF'
{
  "name": "SAMOS One UI 9.0",
  "imageId": "samos-oneui-9.0-0.1.1",
  "guestOs": "One UI 9.0 (Android 16, Galaxy S23 style)",
  "init": "/system/bin/samos-init",
  "firmwareSwappable": true
}
EOF

echo "== build guest-runner (x86_64, standalone) =="
gcc -O2 -Wall -DRUNNER_STANDALONE -o "$WD/guest-runner" "$REPO/native/guest-runner/guest_runner.c"

echo "== boot through ptrace container =="
"$WD/guest-runner" "$STAGE" "$STAGE/system/bin/samos-init" "$WD/boot.log" &
RUNNER_PID=$!
sleep 5

python3 - "$STAGE/dev/fb0" <<'PY'
import struct, sys
with open(sys.argv[1], "rb") as f:
    h = f.read(64)
w = struct.unpack("<16I", h)
assert w[0] == 0x53414D46, "bad magic %x" % w[0]
assert w[2] == 1440 and w[3] == 2304, "bad size"
print("FB OK: magic=%08x %dx%d seq=%d state=%d touches=%d" % (w[0], w[2], w[3], w[5], w[6], w[7]))
assert w[6] == 1, "guest not on home screen (state=%d)" % w[6]
PY

echo "== inject touch (open Calculator) through rootfs/dev/input/touch =="
python3 - "$STAGE/dev/input/touch" <<'PY'
import struct, sys, time
def ev(t, x, y, seq):
    with open(sys.argv[1], "ab") as f:
        f.write(struct.pack("<iiii", t, x, y, seq))
seq = 1
def tap(x, y):
    global seq
    ev(0, x, y, seq); seq += 1; time.sleep(0.05)
    ev(2, x, y, seq); seq += 1; time.sleep(0.15)
tap(474, 846)   # Calculator icon (grid col1 row0)
PY
sleep 1.5

python3 - "$STAGE/dev/fb0" <<'PY'
import struct, sys
with open(sys.argv[1], "rb") as f:
    h = f.read(64)
w = struct.unpack("<16I", h)
print("FB after touch: seq=%d state=%d touches=%d" % (w[5], w[6], w[7]))
assert w[6] == 3, "touch through container did not open an app (state=%d)" % w[6]
assert w[7] >= 2, "no touches recorded"
PY

echo "== boot.log =="
cat "$WD/boot.log"

kill $RUNNER_PID 2>/dev/null || true
wait $RUNNER_PID 2>/dev/null || true
echo "CONTAINER E2E OK"
