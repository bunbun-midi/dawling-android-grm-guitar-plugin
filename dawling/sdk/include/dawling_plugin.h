/*
 * DAWLing plugin format, version 1: the C interface a plugin exports.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 the DAWLing Phone authors
 *
 * A DAWLing plugin is an instrument that runs in its own process (on Android: its own app, a bound
 * service; on a desktop: its own executable). DAWLing talks to it through shared memory only
 * (dpl_protocol.h): notes and parameter changes go in, audio comes out. The plugin never links with
 * DAWLing and DAWLing never links with the plugin, so each keeps its own license.
 *
 * A plugin provides one function, dawling_plugin_entry(), returning a table of functions. The SDK
 * (dawling_plugin.hpp, dpl_server.cpp) implements the process side: a plugin written with the C++
 * helper only fills in a class.
 *
 * Notes are MIDI keys (60 = middle C, which DAWLing's pattern writes C-5). Every note carries an id
 * chosen by the host, unique while it sounds; the note's events (off, bends) name it by that id.
 * Notes may also carry where a guitar plays them: the string (0 = the lowest-pitched string) and the
 * fret, and how (pick or fingers, a strum's direction, a hammer-on, a dead note, a palm on it).
 */
#ifndef DAWLING_PLUGIN_H
#define DAWLING_PLUGIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DPL_ABI_VERSION 1

/* ---- events ---- */
enum dpl_event_type {
    DPL_EVENT_NOTE_ON = 1,       /* id, key, value = velocity 0..1, string, fret, flags (DPL_NOTE_*) */
    DPL_EVENT_NOTE_OFF = 2,      /* id, value = release velocity 0..1, flags (DPL_OFF_*) */
    DPL_EVENT_NOTE_BEND = 3,     /* id, value = semitones from its key, value2 = glide time (ms) */
    DPL_EVENT_NOTE_GAIN = 4,     /* id, value = gain (1: as played) */
    DPL_EVENT_NOTE_PAN = 5,      /* id, value = pan 0..1 (0.5 centre) */
    DPL_EVENT_PARAM = 6,         /* id = parameter index, value = its value (in its own units) */
    DPL_EVENT_ALL_NOTES_OFF = 7, /* value 1: at once (a panic), 0: released */
    DPL_EVENT_PALM = 8,          /* value = how much a palm rests on the strings, 0..1 */
    DPL_EVENT_STRING_TUNING = 9, /* string, key = that string's open note (the host's guitar tuning) */
    DPL_EVENT_SUSTAIN = 10,      /* value 0 / 1 */
    DPL_EVENT_TOUCH = 11         /* the plugin's own UI touched: id = its custom widget's id, flags = phase
                                    (DPL_TOUCH_*), value / value2 = x / y in the widget's units, key = the finger */
};

#define DPL_TOUCH_DOWN   1u
#define DPL_TOUCH_MOVE   2u
#define DPL_TOUCH_UP     3u
#define DPL_TOUCH_CANCEL 4u

/* ---- the display: what a plugin's custom widgets show, and its live values ----
   A frame is little-endian 32-bit words:
     DPL_DISPLAY_MAGIC, nvalues, nvalues floats (the UI's "values", by index),
     ncanvases, then per canvas: its widget id, its word count, its commands.
   A command is a word (op | nargs << 16) then nargs words: floats, but colors are 0xAARRGGBB words and
   counts are integers. Coordinates are the widget's own units (its rect in the layout: 0..w, 0..h). */
#define DPL_DISPLAY_MAGIC 0x444C5044u
enum dpl_draw_op {
    DPL_DRAW_RECT = 1,          /* x y w h color */
    DPL_DRAW_RRECT = 2,         /* x y w h radius color */
    DPL_DRAW_RRECT_STROKE = 3,  /* x y w h radius width color */
    DPL_DRAW_LINE = 4,          /* x0 y0 x1 y1 width color */
    DPL_DRAW_CIRCLE = 5,        /* cx cy r color */
    DPL_DRAW_ARC = 6,           /* cx cy r a0 a1 width color (radians, 0: right, clockwise on screen) */
    DPL_DRAW_POLYLINE = 7,      /* n(int) width color, then n points (x y) */
    DPL_DRAW_TEXT = 8,          /* x baseline size color align(0 l 1 c 2 r) font(0 ui 1 mono) nbytes(int), then the UTF-8 bytes, padded to a word */
    DPL_DRAW_IMAGE = 9,         /* image(int: the UI's image index) frame(int) frames(int) x y w h alpha: one frame of a vertical strip */
    DPL_DRAW_TRIANGLE = 10,     /* x0 y0 x1 y1 x2 y2 color */
    DPL_DRAW_GRADIENT = 11,     /* x y w h top bottom (colors): a vertical gradient */
    DPL_DRAW_CLIP = 12,         /* x y w h: what follows is clipped there (nests) */
    DPL_DRAW_UNCLIP = 13        /* (none) */
};

/* NOTE_ON flags */
#define DPL_NOTE_FINGER      0x0001u /* plucked with a finger (else a pick, or the plugin's default) */
#define DPL_NOTE_PICK        0x0002u
#define DPL_NOTE_STRUM_DOWN  0x0004u /* part of a strum: a downstroke */
#define DPL_NOTE_STRUM_UP    0x0008u /* part of a strum: an upstroke */
#define DPL_NOTE_LEGATO      0x0010u /* a hammer-on / pull-off: the string isn't struck again */
#define DPL_NOTE_DEAD        0x0020u /* a dead note: the finger only rests on the string */
#define DPL_NOTE_PALM        0x0040u /* palm-muted */
#define DPL_NOTE_SLIDE       0x0080u /* slid into from the note before on its string */
#define DPL_NOTE_FROM_SONG   0x0100u /* played by the song (else live, by a hand) */
#define DPL_NOTE_HAS_STRING  0x0200u /* string and fret are set */

/* NOTE_OFF flags */
#define DPL_OFF_HAND_MUTE    0x0001u /* stopped by a flat hand (not just a finger lifting) */
#define DPL_OFF_LET_RING     0x0002u /* the key let go, but a string may ring on (an open string) */

typedef struct dpl_event {
    uint32_t frame;   /* where in the block, 0..frames-1 */
    uint16_t type;    /* dpl_event_type */
    uint16_t flags;
    int32_t id;       /* the note's id, or the parameter's index */
    int16_t key;      /* MIDI key (NOTE_ON, STRING_TUNING) */
    int8_t string;    /* -1: not said (the plugin chooses) */
    int8_t fret;      /* -1: not said */
    float value;
    float value2;
} dpl_event;

/* ---- a block to render ---- */
typedef struct dpl_block {
    uint32_t frames;
    uint32_t num_events;
    const dpl_event* events;  /* in order of frame */
    float* out_left;          /* the plugin writes `frames` samples into each (overwrites) */
    float* out_right;
    double tempo;             /* beats a minute */
    double beat;              /* the song's position at the block's start, in beats */
    uint32_t playing;         /* the song plays */
    uint32_t offline;         /* a render to a file: take the time you need */
} dpl_block;

/* ---- what the plugin may call back ---- */
typedef struct dpl_host {
    void* ctx;
    /* the plugin's state for DAWLing to show: a JSON object, e.g. {"message":"Solving...","tuning":[40,45,50,55,59,64]} */
    void (*set_status)(void* ctx, const char* json);
    /* the plugin changed a parameter itself (a preset, a dependency): DAWLing shows the new value */
    void (*param_changed)(void* ctx, uint32_t index, float value);
    /* a value DAWLing set (a PARAM event), noted where the plugin's own changes are, without telling
       DAWLing (it knows): so a later change of the plugin's never brings back an older value */
    void (*param_noted)(void* ctx, uint32_t index, float value);
} dpl_host;

/* ---- the plugin ---- */
typedef struct dpl_entry {
    uint32_t abi_version;   /* DPL_ABI_VERSION */
    uint32_t reserved;
    /* what the plugin is, as JSON: see docs/PLUGIN_FORMAT.md. The same for every instance. */
    const char* (*info_json)(void);
    void* (*create)(double sample_rate, uint32_t max_frames, const dpl_host* host);
    void (*destroy)(void* self);
    /* the audio thread: render one block (never more than max_frames) */
    void (*process)(void* self, const dpl_block* block);
    /* the control thread (never at the same time as process): the state as bytes. Returns the length,
       or minus the length needed when cap is too small. */
    int32_t (*save_state)(void* self, char* buf, int32_t cap);
    int32_t (*load_state)(void* self, const char* data, int32_t len);   /* 0 on success */
    /* optional (may be null): a factory preset, by its index in info's "presets" (0 on success) */
    int32_t (*load_preset)(void* self, int32_t index);
    /* optional: a parameter's value as text ("3.2 mm", "Humbucker"); returns the length */
    int32_t (*param_text)(void* self, uint32_t index, float value, char* buf, int32_t cap);
    /* optional: called about 30 times a second on the control thread, for background work */
    void (*idle)(void* self);
    /* optional: how many notes sound now (the audio thread, after process) */
    uint32_t (*active_voices)(void* self);
    /* a parameter's current value (the control thread: after a state or a preset was loaded) */
    float (*get_param)(void* self, uint32_t index);
    /* optional: the plugin's own UI, its layout and skin as JSON (docs/PLUGIN_UI.md), with its images'
       names and sizes; null or "" for none. The same for every instance. */
    const char* (*ui_json)(void);
    /* optional: a UI image's pixels (RGBA, w * h * 4 bytes, its index in ui_json's "images"); 0 on success */
    int32_t (*ui_image)(int32_t index, const uint8_t** rgba, int32_t* w, int32_t* h);
    /* optional: the display's next frame into buf (the format above); returns its length. Called about 30
       times a second on the control thread while DAWLing shows the UI: AT THE SAME TIME AS process (read
       what the audio thread writes through atomics). */
    int32_t (*display)(void* self, uint32_t layout, uint32_t page, uint8_t* buf, int32_t cap);   /* the layout and the page shown (their indexes) */
} dpl_entry;

#if defined(_WIN32)
#define DPL_EXPORT __declspec(dllexport)
#else
#define DPL_EXPORT __attribute__((visibility("default")))
#endif

/* the one symbol a plugin exports */
DPL_EXPORT const dpl_entry* dawling_plugin_entry(void);

#ifdef __cplusplus
}
#endif

#endif /* DAWLING_PLUGIN_H */
