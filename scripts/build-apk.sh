#!/usr/bin/env bash
# SAMOS build pipeline (no Gradle): aapt2 + javac + d8 + zipalign + apksigner.
set -euo pipefail
ROOT="$(cygpath -m "$(cd "$(dirname "$0")/.." && pwd)")"
SDK="C:/Users/ryanp/AppData/Local/Android/Sdk"
BT="$SDK/build-tools/37.0.0"
PLATFORM="$SDK/platforms/android-37.0/android.jar"
NDK="$SDK/ndk/29.0.14206865"
CLANG="$NDK/toolchains/llvm/prebuilt/windows-x86_64/bin/aarch64-linux-android31-clang"
KS="C:/Users/ryanp/Documents/Ridroid-Releases-Backup/ridroid-new-key.keystore"
OUTDIR="C:/Users/ryanp/SAMOS"
BUILD="$ROOT/build"

echo "== [1/7] native guest runner (arm64-v8a) =="
rm -rf "$BUILD"
mkdir -p "$BUILD/lib/arm64-v8a" "$BUILD/classes" "$BUILD/gen" "$BUILD/classes" "$BUILD/gen"
"$CLANG" -shared -fPIC -O2 -std=c11 -Wall -llog -D__ANDROID_MIN_SDK_VERSION__=31 \
  -o "$BUILD/lib/arm64-v8a/libguestrunner.so" \
  "$ROOT/native/guest-runner/guest_runner.c"

echo "== [2/7] bundled test guest image =="
"$ROOT/scripts/make-test-image.sh"

echo "== [3/7] resources (aapt2 compile+link) =="
cp "$ROOT/LICENSE" "$ROOT/app/assets/gpl-3.0.txt"
"$BT/aapt2.exe" compile --dir "$ROOT/app/res" -o "$BUILD/res.zip"
"$BT/aapt2.exe" link -o "$BUILD/base.apk" \
  -I "$PLATFORM" \
  --manifest "$ROOT/app/AndroidManifest.xml" \
  -A "$ROOT/app/assets" \
  --java "$BUILD/gen" \
  --min-sdk-version 31 --target-sdk-version 28 \
  "$BUILD/res.zip"

echo "== [4/7] java sources (javac) =="
find "$ROOT/app/src" "$BUILD/gen" -name '*.java' | sed 's|\\|/|g' > "$BUILD/sources.txt"
cat > "$BUILD/javac.args" <<EOF
-d "$BUILD/classes"
-cp "$PLATFORM"
-source 8
-target 8
-encoding UTF-8
EOF
javac @"$BUILD/javac.args" @"$BUILD/sources.txt"

echo "== [5/7] dex (d8) =="
"$BT/d8.bat" --release --min-api 31 --lib "$PLATFORM" --output "$BUILD" \
  $(find "$BUILD/classes" -name '*.class')

echo "== [6/7] package (dex + native lib) =="
cd "$BUILD"
if command -v zip >/dev/null 2>&1; then
  zip -q -X base.apk classes.dex lib/arm64-v8a/libguestrunner.so
else
  python - "$BUILD" <<'PY'
import os, sys, zipfile
b = sys.argv[1]
with zipfile.ZipFile(os.path.join(b, "base.apk"), "a") as z:
    for rel in ("classes.dex", "lib/arm64-v8a/libguestrunner.so"):
        zi = zipfile.ZipInfo(rel)
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.external_attr = 0o644 << 16
        with open(os.path.join(b, rel.replace("/", os.sep)), "rb") as f:
            z.writestr(zi, f.read())
print("appended via python zipfile")
PY
fi

echo "== [7/7] align + sign =="
"$BT/zipalign.exe" -f 4 base.apk aligned.apk
mkdir -p "$ROOT/dist"
"$BT/apksigner.bat" sign \
  --ks "$KS" --ks-pass pass:android --key-pass pass:android --ks-key-alias debug \
  --out "$ROOT/dist/SAMOS.apk" aligned.apk
mkdir -p "$OUTDIR"
cp "$ROOT/dist/SAMOS.apk" "$OUTDIR/SAMOS.apk"
echo "OK: $ROOT/dist/SAMOS.apk"
