#!/usr/bin/env bash
# Builds the bundled SAMOS test guest image (skeleton userspace + manifest).
set -euo pipefail
ROOT="$(cygpath -m "$(cd "$(dirname "$0")/.." && pwd)")"
SDK="C:/Users/ryanp/AppData/Local/Android/Sdk"
NDK="$SDK/ndk/29.0.14206865"
CLANG="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/aarch64-linux-android31-clang"
STAGE="$ROOT/build/test-image"

rm -rf "$STAGE"
mkdir -p "$STAGE/system/bin" "$STAGE/system/etc"

"$CLANG" -static -O2 -std=c11 -Wall -D__ANDROID_MIN_SDK_VERSION__=31 -o "$STAGE/system/bin/samos-init" \
  "$ROOT/native/test-image/samos_init.c"

printf 'SAMOS Test Guest skeleton (stand-in for the One UI 9.0 / Android 16 image)\n' \
  > "$STAGE/system/etc/samos-release"

cat > "$STAGE/manifest.json" <<'EOF'
{
  "name": "SAMOS Test Guest",
  "imageId": "samos-test-0.1",
  "guestOs": "Android 16 (One UI 9.0 placeholder skeleton)",
  "init": "/system/bin/samos-init",
  "firmwareSwappable": true
}
EOF

python - "$STAGE" "$ROOT/app/assets/guest/test-image.zip" <<'PY'
import os, sys, zipfile
stage, out = sys.argv[1], sys.argv[2]
os.makedirs(os.path.dirname(out), exist_ok=True)
if os.path.exists(out):
    os.remove(out)
with zipfile.ZipFile(out, "w") as z:
    for root, dirs, fs in os.walk(stage):
        for f in sorted(fs):
            p = os.path.join(root, f)
            rel = os.path.relpath(p, stage).replace("\\", "/")
            zi = zipfile.ZipInfo(rel)
            zi.external_attr = ((0o755 if f == "samos-init" else 0o644) << 16)
            zi.compress_type = zipfile.ZIP_DEFLATED
            with open(p, "rb") as fh:
                z.writestr(zi, fh.read())
print("wrote", out, os.path.getsize(out), "bytes")
PY
