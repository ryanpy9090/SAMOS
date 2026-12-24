# SAMOS

SAMOS is an original, GPL-3.0 Android app that runs an unmodified Samsung One UI 9.0
guest (the Galaxy S23 OS, Android 16-based) **inside the app** — the same concept as
tiann/iDroid (which runs unmodified iOS inside an Android app), but implemented
completely from scratch: no fork of iDroid/Ridroid, no copied code or source files.

- Package: `com.samos.app` — versionName `0.1-beta`, versionCode 1, app label **SAMOS**
- Primary target device: **Xiaomi Pad 6** (Snapdragon 870, Adreno 650, Vulkan 1.1.128).
  Any GPU capability check must treat Vulkan 1.2/1.3-only features (`shaderInt64`,
  `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`, ...) as **optional with
  fallbacks** — never required.
- License: GPL-3.0 (full text in `LICENSE`, also bundled in the app under
  Settings > About > Open GPL-3.0 license).

## Guest OS (v0.1-beta substitution notice)

The v0.1-beta guest is a **real guest boot through the container pipeline** using a
small bundled skeleton image (a static guest init binary + manifest). The full
**Android 16** guest (the version One UI 9.0 is based on) is the target guest; the
image pipeline is **firmware-swappable** — Samsung's actual Galaxy S23 One UI 9.0
image drops in later as a `.zip` with a `manifest.json` (`name` / `guestOs` / `init`),
no code changes needed. This substitution is explicit by design in v0.1-beta.

## Architecture

- **Host app** (One UI style, original code):
  - Boot screen: progress ring + "Starting One UI 9.0" (`BootActivity`, `ProgressRingView`).
  - Full-screen `SurfaceView` displaying the guest display (`GuestDisplayActivity`;
    renders the live guest console in v0.1-beta; guest framebuffer bridge is staged).
  - Setup flow obtaining the guest system image: bundled small test image or
    download URL (`SetupActivity`, `GuestBootManager`).
  - SAMOS Settings: dark mode (follow system / dark / light), wallpaper, grid size,
    About with GPL-3.0 (`SettingsActivity`).
  - Home shell while the guest is not running: pages of app icons, dock, swipe-up
    app drawer with search, long-press menu (App info / Uninstall), One UI-style
    clock widget (`LauncherActivity`, `WorkspaceView`, `DrawerView`, `ClockWidgetView`).

- **Guest pipeline** (original, no external code):
  - `native/guest-runner/guest_runner.c` — an original ptrace-based
    path-translating container ("mini-proot"): forks a child, traces its syscalls,
    rewrites absolute path arguments into the guest rootfs, and execs the guest init.
  - Image lifecycle: acquire (asset or URL) -> unpack with zip-slip guard ->
    `manifest.json` describes the firmware (`init` entry point).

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

Pipeline: aapt2 compile/link -> javac -> d8 -> zip -> zipalign -> apksigner
(keystore: `ridroid-new-key.keystore`, alias `debug`). Output: `dist/SAMOS.apk`.

## Repo layout

```
app/AndroidManifest.xml        app sources + resources + assets (test image, license)
app/src/com/samos/app/*.java   host app (launcher shell, boot, setup, settings, guest bridge)
native/guest-runner/           original ptrace container guest-runner (C, aarch64)
native/test-image/             guest skeleton init source
scripts/build-apk.sh           full no-Gradle build pipeline
scripts/make-test-image.sh     builds + packs the bundled test guest image
LICENSE                        GPL-3.0 full text
dist/SAMOS.apk                 signed release APK
```
