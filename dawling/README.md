# GRM Guitar for DAWLing

This is GRM Guitar's engine as a **DAWLing plugin**: an instrument that DAWLing Phone plays from its
own Android app, and that DAWLing's desktop build plays from its own executable.

The strings, the frets, the pick or fingers, the palm, the body, the room, the pickups, the
amplifier and the feedback are all GRM Guitar's. Only the plugin around them is new.

GRM Guitar is by Anthony Charretier (innermost47). It is free software under the **GNU AGPL v3 or
later**, and so is this port (see `LICENSE` at the top of the repository). Whoever gets the plugin
can get its complete source: this repository, this folder included.

## What it plays

DAWLing writes the notes. Patterns, the guitar roll and the player network belong to the VST and
aren't here.

- **DAWLing's guitar window.** Each note says its string and fret, and plays there.
  - With **Follow DAW** on (the default), the guitar takes DAWLing's tuning.
  - A string that DAWLing plays at a fret it isn't tuned for gets retuned to match. The networks are
    solved again in the background, and the note plays meanwhile on the guitar as it is.
  - A hand muting a string stops it.
  - A key let go with "let ring" rings on.
- **Every MIDI note, 0 to 127** (**Full range**, on by default). Within the neck a note is played at
  its fret. Past the last fret, the string gets shorter, as if the neck went on. Below the open
  string, the string gets heavier, like a wound bass string. Each note plays at its pitch and
  sounds about as loud as a note on the neck.
- **Bends, a note at a time.** A note's pitch bend bends its own string and nothing else. That
  includes MPE's per-note bends, a MIDI guitar's string bends, and the guitar window's slides.
  - With **Bends: Smooth** (the default), every mode of the ringing string glides to the new pitch,
    as a string pushed across the fret does.
  - With **Fret by fret**, the finger slides along the frets instead, a semitone at a time, with
    no new attack.
- **E-bow** (**Excitation** in the Play tab). A coil holds the string ringing for as long as the
  note is held, with no pick attack:
  - It drives the string at its own frequency (bends included).
  - It swells in over **E-bow swell** and holds the string at a level set by the note's velocity
    and **E-bow power**.
  - **E-bow harmonic** drives the string's second mode instead, an octave up.
  - MPE pressure (or a key's own aftertouch) sets its strength while it's held.
- **Other notes** (the pattern, the keyboard, MIDI without strings) find a string the way the VST's
  MIDI does: the lowest fret, a free string first. Past the neck, they go to the lowest or the
  highest string.
- **Palm mute** (the Palm tab) rests the palm on the strings. DAWLing's palm events do the same.
- **Presets** are the VST's 13 factory presets.
  - While the tuning follows DAWLing, a preset leaves it alone.
  - The Play tab is how you play, so a preset leaves that alone too.

## Its own UI in DAWLing

In DAWLing's instrument panel, GRM Guitar shows its own UI, based on the VST's look:

- the Michroma title, charcoal panels and teal page tabs;
- terracotta knobs and teal switches, drawn as images;
- an output meter;
- the **neck**, a rosewood board. Each string is drawn ringing as it sounds, with a dot where it's
  held.

Tap the neck to pluck a string at the fret under your finger, and slide across the strings to strum.
With the e-bow, a string rings for as long as your finger stays on it.

There are two layouts: one for the panel upright, one for the phone sideways. DAWLing picks the one
that fits and scales it. **PARAMS** in DAWLing's header switches to DAWLing's own view of all the
parameters, and **ITS UI** switches back.

- `skin/grm_ui.json` is the layout.
- `skin/make_skin.py` draws the images from code: `python3 dawling/skin/make_skin.py`, which needs
  Pillow.
- The CMake build embeds both.
- `display()` draws the neck and the meter; `touch()` plays it.
- The format is in the DAWLing SDK's `docs/PLUGIN_UI.md`.

## Parameters

The tabs mirror the VST's: Strings, Attack, Palm, Body, Pickup, Amp, Clean, Lead, Room, Feel and
Output. A new **Play** tab holds how it's played:

- **Excitation**: plucked, E-bow, or E-bow harmonic.
- **E-bow power** and **E-bow swell**.
- **Touch curve**: how velocity becomes force.
- **Bends**: smooth, or fret by fret.
- **Full range**.
- **Finger taps**: how loud a finger is landing or leaving.

There is one new parameter elsewhere: **Reverb length** (Room) cuts the room's response short, which
saves the phone some work.

Each tab's controls all fit on screen in DAWLing's panel, upright or sideways, at the panel's own
size. Holding a small knob still shows its whole name.

A change that needs new networks (strings, attack, palm, body, room, amplifier) is solved on a
worker thread:

1. First quickly, without the palm and the room.
2. Then all of it.

The panel shows "Solving…" while that runs. A render to a file waits until the networks are done.

## Building

**Android.** Run `dawling\build-grm.bat` (or `build-grm.bat install` with the phone plugged in).
[BUILDING.md](BUILDING.md) explains it step by step: what Android Studio needs, installing, and
using it in DAWLing. You can also open `dawling/android` in Android Studio and run *app*. Then, in
DAWLing, set an instrument's type to **PLUG** and pick GRM Guitar.

- CMake fetches cppgrm from GitHub, as the VST's build does (git needed). For an offline build, set
  `grm.cppgrm` in `gradle.properties` to a local copy.
- Publishing a changed version? Put your fork's address in `dawlingPlugin.source`. It is shown in
  DAWLing and on the app's screen.

**Desktop (Linux, macOS).** Build it:

```
cmake -S dawling -B dawling/build -G Ninja && cmake --build dawling/build
```

That makes `dawling/build/grmguitar.dplug`. Then point DAWLing's desktop build at it:

```
DAWLING_PLUGIN_PATH=dawling/build harness out grm
```

## Files

| | |
|---|---|
| `grm_dawling.cpp` | the plugin: parameters, worker, notes on the strings, the body and room convolutions |
| `CMakeLists.txt` | builds it, with the presets built in |
| `build-grm.bat`, `BUILDING.md` | builds the Android app on Windows (and installs it), and how |
| `skin/` | its own UI in DAWLing: the layout (`grm_ui.json`), its images, and the script that draws them |
| `android/` | the plugin app |
| `sdk/` | a copy of the DAWLing plugin SDK (MIT) |

Outside this folder, the engine has a few additions for live playing. All of them are public
methods, and nothing the VST already does changes:

- **`core/engine.hpp`**:
  - `pluck_pitch` and `land_pitch`: any pitch on any string (`place_for` makes the string sound it).
  - `fret_string`: a finger landing on, or leaving, a ringing string. It uses the same physics as the
    guitar roll's hammer-ons.
  - `bend_string`.
  - `ebow_string`: the e-bow's coil, driven in `synth()` through the strings' existing feedback
    input.
- **`core/voice.hpp`**: `StringVoice::set_bend` (every mode glides; a mode bent past the Nyquist
  frequency is silenced) and `mode_hz`.

## Speed

A six-string strum with the body and the room takes about 8 to 13 % of one desktop core when built with
clang -O3 (the Android NDK's compiler). On a phone, expect two to four times that.

GCC's vectorizer slows the strings' loop down five times on x86 without FMA (46 % against 8 %), so
the desktop CMake turns it off for GCC. The VST's own build targets x86-64-v3, which has FMA, so it
doesn't run into this unless built with `GRMG_PORTABLE_CPU`.
