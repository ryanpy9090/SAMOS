# SAMOS

SAMOS is an original, GPL-3.0 Android app that runs a full **One UI 9.0 style guest
OS** (Galaxy S23 style, Android 16) **inside the app** — the same concept as
tiann/iDroid (which runs unmodified iOS inside an Android app), but implemented
completely from scratch: no fork of iDroid/Ridroid, no copied code or source files.

- Package: `com.samos.app` — versionName `0.1.1-beta`, versionCode 2, app label **SAMOS**
- Primary target device: **Xiaomi Pad 6** (Snapdragon 870, Adreno 650, Vulkan 1.1.128).
  Any GPU capability check must treat Vulkan 1.2/1.3-only features (`shaderInt64`,
  `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`, ...) as **optional with
  fallbacks** — never required.
- License: GPL-3.0 (full text in `LICENSE`, also bundled in the app under
  Settings > About > Open GPL-3.0 license).

## Guest OS (v0.1.1-beta — bundled, working)

The guest OS is **bundled inside the APK** (`assets/guest/oneui-image.zip`, ~1 MB)
and **auto-installs on first run** — no URL, no download, no setup choices. It
boots through the no-root ptrace container and is a real, interactive system:

- Samsung-style boot animation -> One UI 9.0 home screen (status bar, large clock
  widget, app grid, frosted dock pill, gesture bar), swipe-up app drawer.
- Samsung-style system apps, all touch-interactive: **Phone** (dialpad + call
  screen), **Messages** (chats + on-screen keyboard + send), **Camera** (viewfinder,
  shutter, captures land in the gallery), **Gallery** (procedural photos, fullscreen
  view), **Calculator** (working arithmetic), **Clock** (live analog face + alarms),
  **Notes** (create/edit via keyboard), **Settings** (working Dark mode, brightness
  slider, connections toggles, battery, About phone).
- The guest renders its own UI into a shared framebuffer file and reads touch
  events from a shared input file — the host just displays the framebuffer and
  forwards touches (details below).

The image pipeline stays **firmware-swappable**: any `.zip` with a `manifest.json`
(`name` / `guestOs` / `init`) can replace the bundled image later, including a
fuller Android 16 based build.

## Architecture

- **Host app** (One UI style, original code):
  - Boot screen: progress ring + status (`BootActivity`, `ProgressRingView`);
    on first run it auto-installs the bundled guest image, then boots the guest.
  - Full-screen immersive `SurfaceView` (`GuestDisplayActivity`) that memory-maps
    the guest framebuffer (`guestRoot/dev/fb0`: 64-byte header + RGBA8888 pixels,
    seq counter for frame updates), letterboxes it to the surface, and forwards
    touch input as 16-byte little-endian events (`type, x, y, seq`) into
    `guestRoot/dev/input/touch`. Falls back to a live boot-log console until the
    guest framebuffer appears.
  - SAMOS Settings: dark mode (follow system / dark / light), wallpaper, grid size,
    About with GPL-3.0 (`SettingsActivity`).
  - Home shell while the guest is not running: pages of app icons, dock, swipe-up
    app drawer with search, long-press menu (App info / Uninstall), One UI-style
    clock widget (`LauncherActivity`, `WorkspaceView`, `DrawerView`, `ClockWidgetView`).

- **Guest pipeline** (original, no external code):
  - `native/guest-runner/guest_runner.c` — an original ptrace-based
    path-translating container ("mini-proot"): forks a child, traces its syscalls,
    rewrites absolute path arguments into the guest rootfs, and execs the guest
    init. (Also builds for x86_64 with `-DRUNNER_STANDALONE` for host-side tests.)
  - `native/test-image/samos_ui.c` — the bundled guest OS itself: a self-contained
    software-rendered One UI 9.0 style system UI (static bionic binary for
    arm64-v8a) that shares its framebuffer and touch input through files under
    the guest rootfs `dev/` directory.
  - Image lifecycle: bundled asset -> unpack with zip-slip guard ->
    `manifest.json` describes the firmware (`init` entry point).

## Verification (host-side, no device needed)

- `scripts/test-guest-wsl.py` — runs the guest UI standalone on Linux (WSL),
  injects touch events, dumps the framebuffer to PNGs (home, drawer, every app,
  dark mode, keyboard input, camera capture) and asserts header state transitions.
- `scripts/test-container-wsl.sh` — builds the **real** ptrace container for
  x86_64 plus a static guest, boots the guest **through the container**, and
  verifies that guest paths (`/dev/fb0`, `/dev/input/touch`) are translated into
  the rootfs and that touch input drives the guest UI.

## Root requirements

**No root required.** Everything runs unprivileged inside the app's own data
directory. `targetSdk` is deliberately **28** (with `minSdkVersion` 31) because
Android 10+ SELinux (`untrusted_app_29+`) blocks `exec()` of binaries inside the app
home directory for apps targeting API 29+; the no-root guest container needs that
`exec()` permission to launch guest binaries.

## Build (no Gradle)

Requirements on Windows: Android SDK (build-tools 37.0.0, platform android-37.0),
NDK 29.0.14206865, JDK 11+ on PATH, Info-ZIP `zip` (or python as fallback).

```sh
scripts/build-apk.sh
```

Pipeline: guest image build (NDK clang, static aarch64) -> aapt2 compile/link ->
javac -> d8 -> zip -> zipalign -> apksigner (keystore: `ridroid-new-key.keystore`,
alias `debug`). Output: `dist/SAMOS.apk` (also copied to `C:/Users/ryanp/SAMOS/SAMOS.apk`).

## Repo layout

```
app/AndroidManifest.xml        app sources + resources + assets (bundled guest image, license)
app/src/com/samos/app/*.java   host app (launcher shell, boot, settings, guest display bridge)
native/guest-runner/           original ptrace container guest-runner (C, aarch64 + x86_64 test build)
native/test-image/samos_ui.c   the bundled One UI 9.0 style guest OS (C, static arm64)
scripts/build-apk.sh           full no-Gradle build pipeline
scripts/make-test-image.sh     builds + packs the bundled guest OS image
scripts/test-guest-wsl.py      headless guest UI verification (PNG framebuffer dumps)
scripts/test-container-wsl.sh  ptrace container end-to-end verification
LICENSE                        GPL-3.0 full text
dist/SAMOS.apk                 signed release APK
```
