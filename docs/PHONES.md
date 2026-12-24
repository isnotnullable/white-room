# Phones and tablets

The Android and iPhone versions are the same program with a layout for small
screens and touch. What only they have is in `src/mobile/`, `src/app/touch.c`
and `src/app/phone_files.cpp`.

## Using it

| | |
| --- | --- |
| One finger | Uses the tool |
| Two fingers | Move and zoom |
| Tap with two, three fingers | Undo, redo |
| Tap the chosen tool again | Its settings |
| A pen | Draws. From then on one finger moves the view, until you switch on View > Draw with fingers |

Pictures are kept inside the app. File > Open lists them and can also fetch one
from the system. Export hands a copy to the system: another folder or app, or
Photos on an iPhone. Unsaved work is kept when the system ends the app.

Local AI models run inside the app. They need a lot of memory, so the large ones
suit few phones. On an iPhone they are the only part that differs: ONNX Runtime
is linked into the program, and is version 1.30.0, the newest Microsoft offers
there.

There is no printing.

## Android

Android 8 or newer, on a 64-bit ARM or x86 processor. To build, you need the
Android SDK with platform 36, NDK 28.2.13676358 and CMake 3.31.6, Java 17 and
Gradle 8.14.

```sh
gradle -p android assembleDebug
```

The apps end up in `android/app/build/outputs/apk`. For one that can replace an
earlier version, sign it with your own key:

```sh
gradle -p android assembleRelease -PkeyFile=/path/key.p12 -PkeyPassword=...
```

## iPhone and iPad

iOS 15.1 or newer. You need a Mac with Xcode.

```sh
cmake -S . -B phone -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 -DIE_BUILD_TESTS=OFF
open phone/whiteroom.xcodeproj
```

Choose your team under Signing & Capabilities, then run it on your phone. A free
Apple account is enough for that. TestFlight and the App Store need a paid one.

## Trying it without a phone

`-DIE_PHONE_PREVIEW=ON` builds the phone version as a desktop program, and
`whiteroom --phone 412 892` gives it a phone's size. `tests/phone/` holds the
scripts that GitHub runs on an emulated Android phone, an iPhone and an iPad.
