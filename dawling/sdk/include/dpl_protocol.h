/*
 * DAWLing plugin format, version 1: the shared memory between DAWLing (the host) and a plugin's
 * process. Both sides include this file; nothing else passes between them (on Android the memory's
 * file descriptor is handed over once, through the plugin service's binder).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 the DAWLing Phone authors
 *
 * Real time (lock-free, no waiting on the host's audio thread):
 *   - the host fills a request slot (a block's frames and events), then bumps req_write and wakes the
 *     plugin (a futex on req_write);
 *   - the plugin renders it into the output ring at the block's absolute frame (req.start), bumps
 *     `produced` to the frame after it, then req_read;
 *   - the host plays output frame t at its own time t + latency: what isn't there yet (a late plugin)
 *     is silence, counted in late_frames.
 * Control (the host's other threads, may wait): the host writes ctrl_cmd / ctrl_arg / the ctrl buffer,
 * bumps ctrl_seq (a futex); the plugin's control thread answers in ctrl_result / ctrl_len / the ctrl
 * buffer and sets ctrl_done = ctrl_seq (a futex the host waits on).
 */
#ifndef DPL_PROTOCOL_H
#define DPL_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>
#include "dawling_plugin.h"

#define DPL_SHM_MAGIC 0x314C5044u   /* "DPL1" */
#define DPL_PROTOCOL_VERSION 3u   /* 2: the plugin's own display (ui_visible, disp); 3: the page it shows (ui_page) */
#define DPL_PARAM_UNSET 0x7fc00001u  /* param_values: a parameter the plugin never changed (a NaN) */
#define DPL_MAX_EVENTS 512          /* a request's events (more wait for the next block) */
#define DPL_REQ_SLOTS 8             /* requests in flight (a power of two) */
#define DPL_RING_FRAMES 16384       /* the output ring (a power of two) */
#define DPL_MAX_BLOCK 4096          /* a request's frames */
#define DPL_STATUS_BYTES 8192
#define DPL_CTRL_BYTES (2u << 20)   /* info JSON, states, presets, a UI image */
#define DPL_DISPLAY_BYTES (64u << 10) /* a display frame (values and drawing commands) */

enum dpl_state {
    DPL_STATE_NEW = 0,       /* the host made it */
    DPL_STATE_RUNNING = 1,   /* the plugin attached and made its instance */
    DPL_STATE_CLOSING = 2,   /* the host asks the plugin to let go */
    DPL_STATE_CLOSED = 3,    /* the plugin let go */
    DPL_STATE_FAILED = 4     /* the plugin couldn't make an instance */
};

enum dpl_ctrl_cmd {
    DPL_CTRL_NONE = 0,
    DPL_CTRL_INFO = 1,         /* -> ctrl: info JSON */
    DPL_CTRL_SAVE = 2,         /* -> ctrl: the state, ctrl_len bytes */
    DPL_CTRL_LOAD = 3,         /* ctrl: a state, ctrl_len bytes -> ctrl_result 0 */
    DPL_CTRL_PRESET = 4,       /* ctrl_arg: preset index, ctrl_len: how many parameters -> ctrl: their values as JSON {"values":[...]} */
    DPL_CTRL_PARAM_TEXT = 5,   /* ctrl_arg: index, ctrl: the value as text ("%g") -> ctrl: text */
    DPL_CTRL_VALUES = 6,       /* ctrl_arg: how many parameters -> ctrl: their current values as JSON {"values":[...]} */
    DPL_CTRL_UI = 7,           /* -> ctrl: the plugin's own UI as JSON (docs/PLUGIN_UI.md), ctrl_result -1: it has none */
    DPL_CTRL_IMAGE = 8         /* ctrl_arg: a UI image's index -> ctrl: its pixels, RGBA, w * h * 4 bytes (its size: the UI JSON) */
};

typedef struct dpl_request {
    uint64_t start;            /* the block's first frame, counted from the instance's start */
    uint32_t frames;
    uint32_t num_events;
    double tempo;
    double beat;
    uint32_t playing;
    uint32_t offline;
    dpl_event events[DPL_MAX_EVENTS];
} dpl_request;

typedef struct dpl_shm {
    uint32_t magic;            /* DPL_SHM_MAGIC */
    uint32_t version;          /* DPL_PROTOCOL_VERSION */
    uint32_t size;             /* sizeof(dpl_shm) */
    uint32_t sample_rate;
    uint32_t max_frames;
    uint32_t state;            /* dpl_state (futex: the host waits for RUNNING) */
    uint32_t pid;              /* the plugin's process */
    uint32_t heartbeat;        /* the plugin bumps it at least 10 times a second */

    /* real time */
    uint32_t req_write;        /* requests written by the host (futex: the plugin waits on it) */
    uint32_t req_read;         /* requests done by the plugin */
    uint64_t produced;         /* output frames written, absolute */
    uint32_t active_voices;    /* what the plugin says is sounding */
    uint32_t load_permille;    /* the plugin's share of the blocks' time, 0..1000 */
    uint32_t late_frames;      /* frames the host played as silence (the plugin was late) */
    uint32_t params_seq;       /* bumped when param_changed wrote into param_values */

    /* control */
    uint32_t ctrl_seq;         /* futex: the plugin's control thread waits on it */
    uint32_t ctrl_done;        /* futex: the host waits on it */
    uint32_t ctrl_cmd;
    int32_t ctrl_arg;
    int32_t ctrl_result;
    uint32_t ctrl_len;

    uint32_t status_seq;       /* bumped when status changes */
    uint32_t status_len;
    char status[DPL_STATUS_BYTES];

    float param_values[1024];  /* the plugin's own changes (param_changed), by index; DPL_PARAM_UNSET's bits
                                  (a NaN, set by the host) where the plugin never changed one */

    /* the plugin's own display (its UI's live part): while ui_visible the plugin writes a frame about
       30 times a second (dawling_plugin.h: the display format). disp_seq is odd while it writes. */
    uint32_t ui_visible;
    uint32_t disp_seq;
    uint32_t disp_len;
    uint32_t ui_layout;        /* which of the UI's layouts DAWLing shows (its index): the plugin draws for it */
    uint32_t ui_page;          /* which of its pages (its index in the UI's "pages"; 0 if it has none) */
    uint8_t disp[DPL_DISPLAY_BYTES];

    dpl_request req[DPL_REQ_SLOTS];
    float ring[2][DPL_RING_FRAMES];
    char ctrl[DPL_CTRL_BYTES];
} dpl_shm;

/* atomics on the shared memory (both processes map it; the compilers' builtins work on any address) */
static inline uint32_t dpl_load32(const uint32_t* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline void dpl_store32(uint32_t* p, uint32_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static inline uint64_t dpl_load64(const uint64_t* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline void dpl_store64(uint64_t* p, uint64_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }

#endif /* DPL_PROTOCOL_H */
