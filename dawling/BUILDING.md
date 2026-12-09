# Building GRM Guitar for DAWLing

GRM Guitar plays in DAWLing Phone as a plugin. It is its own small Android app that you install next
to DAWLing; DAWLing finds it and lists it under the instrument type **PLUG**.

## Before the first build

You need Android Studio (the same install that builds DAWLing Phone). Two parts of it are needed:

- **Its Java.** The script finds the copy inside Android Studio by itself.
- **Its Android SDK, with NDK 27.0.12077973 and CMake 3.22.1.**

To check the SDK parts, open Android Studio and go to *Settings → Languages & Frameworks → Android
SDK → SDK Tools*. Tick **Show Package Details**, then make sure both of these are ticked:

- under *NDK (Side by side)*: **27.0.12077973**;
- under *CMake*: **3.22.1**.

DAWLing Phone uses the same NDK, so it's probably already there.

You also need **git** on the PATH (from https://git-scm.com). The build uses it once, to fetch
cppgrm, the GRM engine's header, from GitHub. If you don't want that, see "Without git" below.

## Build it

**Double-click `build-grm.bat`** (in this `dawling` folder), or run it from a terminal:

```
cd C:\gamedev\grm-guitar-vst\dawling
build-grm.bat
```

The first build takes a few minutes, because Gradle and cppgrm are downloaded and the guitar's C++
is compiled for three kinds of phone CPU. The builds after that are faster. When it's done, it
prints where the APK is:

```
android\app\build\outputs\apk\release\app-release.apk
```

## Put it on your phone

1. Plug the phone in over USB, with **USB debugging** on. That's the same setup you use to run
   DAWLing from Android Studio.
2. Run:

   ```
   build-grm.bat install
   ```

   This builds the app and installs it. You can also copy the APK to the phone and open it there,
   or open the `dawling\android` folder in Android Studio and press Run.

## Use it in DAWLing

1. **Build and install DAWLing Phone again first.** The PLUG button and plugin support are new in
   this version.
2. In DAWLing, open an instrument's panel and tap **PLUG**. **GRM Guitar** is in the list.
3. The first time, it takes a moment to start (it solves its strings). The panel then shows
   *Running*, with its CPU use.
4. Play it from the guitar window. With **Follow DAW** on (the Strings tab), it uses the guitar
   window's tuning, strings and frets.

The app also has an icon of its own. Opening it shows its license and where its source is; it has
nothing else to do on its own.

## Options

| | |
|---|---|
| `build-grm.bat clean` | throws the last build away first (use it if something seems stale) |
| `build-grm.bat clean install` | both |
| `JAVA_HOME` | a different Java (17 or newer) |
| `ANDROID_HOME` | the Android SDK, if it isn't in `%LOCALAPPDATA%\Android\Sdk` |
| `CPPGRM_DIR` | a folder with cppgrm's `grm.hpp` (no download) |

## Without git

Without git, the script looks for a copy of cppgrm it can use:

- the VST's own build (`grm-guitar-vst\build\_deps\cppgrm-src`);
- a clone next to this repository (`C:\gamedev\cppgrm`).

You can also set `CPPGRM_DIR` to a folder that has `grm.hpp`.

## If it goes wrong

- **"Java wasn't found" / "the Android SDK wasn't found"**: set `JAVA_HOME` or `ANDROID_HOME` as
  the message says, then run the script again.
- **NDK or CMake "not found" / "failed to install"**: install them from the SDK Manager (see
  "Before the first build").
- **"Could not find git" / an error about cppgrm during CMake**: install git, or see "Without git".
- **The install says `INSTALL_FAILED_UPDATE_INCOMPATIBLE`**: a copy signed differently is already
  on the phone. Uninstall GRM Guitar from the phone and install again.
- **DAWLing doesn't list it**: make sure the DAWLing on the phone is the new build (it has the PLUG
  button). Then tap PLUG again, since the list is read each time.
- **DAWLing says the plugin stopped**: tap **RECONNECT**. If it keeps happening, run
  `adb logcat -b crash` (in the SDK's `platform-tools` folder) right after it happens, and send
  me what it prints.

The desktop (Linux) build, used for DAWLing's tests, is described in `README.md`.
