#!/usr/bin/env bash
# Builds the bundled SAMOS guest OS image: the One UI 9.0 style system UI
# (samos_ui.c) statically linked for arm64, plus the dev/ shared-memory and
# touch-input directories the guest uses, plus manifest.json.
set -euo pipefail
ROOT="$(cygpath -m "$(cd "$(dirname "$0")/.." && pwd)")"
SDK="C:/Users/ryanp/AppData/Local/Android/Sdk"
NDK="$SDK/ndk/29.0.14206865"
CLANG="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/aarch64-linux-android31-clang"
STAGE="$ROOT/build/test-image"

rm -rf "$STAGE"
mkdir -p "$STAGE/system/bin" "$STAGE/system/etc" "$STAGE/dev/input"

echo "-- compiling guest system UI (aarch64, static) --"
"$CLANG" -static -O2 -std=c11 -Wall -D__ANDROID_MIN_SDK_VERSION__=31 \
  -o "$STAGE/system/bin/samos-init" \
  "$ROOT/native/test-image/samos_ui.c" -lm

printf 'SAMOS One UI 9.0 guest (Galaxy S23 style, Android 16) - bundled image v0.1.1\n' \
  > "$STAGE/system/etc/samos-release"

cat > "$STAGE/manifest.json" <<'EOF'
{
  "name": "SAMOS One UI 9.0",
  "imageId": "samos-oneui-9.0-0.1.1",
  "guestOs": "One UI 9.0 (Android 16, Galaxy S23 style)",
  "init": "/system/bin/samos-init",
  "firmwareSwappable": true
}
EOF

python - "$STAGE" "$ROOT/app/assets/guest/oneui-image.zip" <<'PY'
import os, sys, zipfile
stage, out = sys.argv[1], sys.argv[2]
os.makedirs(os.path.dirname(out), exist_ok=True)
if os.path.exists(out):
    os.remove(out)
with zipfile.ZipFile(out, "w") as z:
    # explicit directory entries (the guest needs dev/ and dev/input/ to exist)
    for root, dirs, fs in os.walk(stage):
        for d in sorted(dirs):
            p = os.path.join(root, d)
            rel = os.path.relpath(p, stage).replace("\\", "/") + "/"
            zi = zipfile.ZipInfo(rel)
            zi.external_attr = (0o755 << 16) | 0x10
            zi.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(zi, b"")
        for f in sorted(fs):
            p = os.path.join(root, f)
            rel = os.path.relpath(p, stage).replace("\\", "/")
            zi = zipfile.ZipInfo(rel)
            zi.external_attr = (0o755 if f == "samos-init" else 0o644) << 16
            zi.compress_type = zipfile.ZIP_DEFLATED
            with open(p, "rb") as fh:
                z.writestr(zi, fh.read())
print("wrote", out, os.path.getsize(out), "bytes")
PY
