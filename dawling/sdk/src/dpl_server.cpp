// DAWLing plugin format: the plugin's side of the shared memory (see dpl_protocol.h).
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
#include "dpl_server.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../include/dpl_futex.h"
#include "../include/dpl_protocol.h"

// the plugin's own folder (dawling_plugin.hpp's dataDir): set by the Android service before any
// instance, else at the first instance from the environment
namespace dpl {
static std::string& dataDirRef() { static std::string d; return d; }
const std::string& dataDir() { return dataDirRef(); }
void setDataDir(const std::string& dir) { dataDirRef() = dir; }
} // namespace dpl

namespace dpl_server {
namespace {

void denormalsOff() {
#if defined(__aarch64__)
    uint64_t fpcr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    __asm__ __volatile__("msr fpcr, %0" ::"r"(fpcr | (1ull << 24)));
#elif defined(__arm__) && defined(__ARM_FP)
    uint32_t fpscr;
    __asm__ __volatile__("vmrs %0, fpscr" : "=r"(fpscr));
    __asm__ __volatile__("vmsr fpscr, %0" ::"r"(fpscr | (1u << 24)));
#elif defined(__SSE__) || defined(__x86_64__)
    unsigned csr;
    __asm__ __volatile__("stmxcsr %0" : "=m"(csr));
    csr |= 0x8040;
    __asm__ __volatile__("ldmxcsr %0" ::"m"(csr));
#endif
}

struct Instance {
    int id = 0;
    int fd = -1;
    dpl_shm* shm = nullptr;
    const dpl_entry* e = nullptr;
    void* self = nullptr;
    dpl_host host{};
    std::mutex lock;             // process and the control commands never at once
    std::atomic<bool> stop{false};
    std::thread rt, ctrl;
    std::atomic<bool> done{false};
};

std::mutex gMx;
std::condition_variable gCv;
std::vector<std::shared_ptr<Instance>> gAll;
int gNextId = 1;

void setStatus(void* ctx, const char* json) {
    auto* in = static_cast<Instance*>(ctx);
    if (!json) return;
    const size_t n = std::min(std::strlen(json), (size_t)DPL_STATUS_BYTES - 1);
    std::memcpy(in->shm->status, json, n);
    in->shm->status[n] = 0;
    dpl_store32(&in->shm->status_len, (uint32_t)n);
    dpl_store32(&in->shm->status_seq, dpl_load32(&in->shm->status_seq) + 1);
}

void paramChanged(void* ctx, uint32_t index, float value) {
    auto* in = static_cast<Instance*>(ctx);
    if (index >= sizeof in->shm->param_values / sizeof(float)) return;
    __atomic_store_n((uint32_t*)&in->shm->param_values[index], *(uint32_t*)&value, __ATOMIC_RELEASE);
    dpl_store32(&in->shm->params_seq, dpl_load32(&in->shm->params_seq) + 1);
}

void paramNoted(void* ctx, uint32_t index, float value) {
    auto* in = static_cast<Instance*>(ctx);
    if (index >= sizeof in->shm->param_values / sizeof(float)) return;
    uint32_t bits; std::memcpy(&bits, &value, sizeof bits);
    // (only where the plugin wrote before: elsewhere DAWLing's own value is the one it has)
    if (__atomic_load_n((uint32_t*)&in->shm->param_values[index], __ATOMIC_ACQUIRE) != DPL_PARAM_UNSET)
        __atomic_store_n((uint32_t*)&in->shm->param_values[index], bits, __ATOMIC_RELEASE);
}

void rtLoop(Instance* in) {
    denormalsOff();
    setpriority(PRIO_PROCESS, 0, -19);   // (best effort: as an audio thread)
    dpl_shm* s = in->shm;
    const uint32_t maxF = std::min<uint32_t>(s->max_frames, DPL_MAX_BLOCK);
    std::vector<float> L(maxF), R(maxF);
    double busyEma = 0;
    // a block that couldn't be rendered (the control thread had the plugin: saving its state, a
    // preset) still has its notes: they go to the start of the next block rendered, so a note-off is
    // late, never lost (a lost one would leave its note sounding)
    std::vector<dpl_event> carry, merged;
    carry.reserve(DPL_MAX_EVENTS); merged.reserve(2 * DPL_MAX_EVENTS);
    auto critical = [](const dpl_event& e) { return e.type == DPL_EVENT_NOTE_ON || e.type == DPL_EVENT_NOTE_OFF || e.type == DPL_EVENT_ALL_NOTES_OFF || e.type == DPL_EVENT_SUSTAIN ||
                                                 e.type == DPL_EVENT_STRING_TUNING || e.type == DPL_EVENT_PALM; };
    auto keep = [&](const dpl_event* ev, uint32_t n) {
        for (uint32_t k = 0; k < n; ++k) {
            dpl_event e = ev[k];
            e.frame = 0;
            if (carry.size() < 4 * DPL_MAX_EVENTS || critical(e)) carry.push_back(e);
        }
    };
    uint32_t r = dpl_load32(&s->req_read);
    while (!in->stop.load()) {
        const uint32_t w = dpl_load32(&s->req_write);
        if (r == w) {
            dpl_futex_wait(&s->req_write, w, 100);
            dpl_store32(&s->heartbeat, dpl_load32(&s->heartbeat) + 1);
            if (dpl_load32(&s->state) == DPL_STATE_CLOSING) break;
            continue;
        }
        const dpl_request& q = s->req[r % DPL_REQ_SLOTS];
        const uint32_t frames = std::min(q.frames, maxF);
        const uint32_t nev = std::min<uint32_t>(q.num_events, DPL_MAX_EVENTS);
        const auto t0 = std::chrono::steady_clock::now();
        bool rendered = false;
        if (frames > 0) {
            std::unique_lock<std::mutex> lk(in->lock, std::defer_lock);
            if (q.offline ? (lk.lock(), true) : lk.try_lock()) {
                dpl_block b{};
                b.frames = frames;
                b.num_events = nev;
                b.events = q.events;
                if (!carry.empty()) {   // (the notes of blocks that weren't rendered, first)
                    merged.assign(carry.begin(), carry.end());
                    merged.insert(merged.end(), q.events, q.events + nev);
                    b.events = merged.data();
                    b.num_events = (uint32_t)merged.size();
                    carry.clear();
                }
                b.out_left = L.data(); b.out_right = R.data();
                b.tempo = q.tempo; b.beat = q.beat; b.playing = q.playing; b.offline = q.offline;
                in->e->process(in->self, &b);
                if (in->e->active_voices) dpl_store32(&s->active_voices, in->e->active_voices(in->self));
                rendered = true;
            }
        }
        if (!rendered) {
            keep(q.events, nev);
            std::fill(L.begin(), L.begin() + frames, 0.f); std::fill(R.begin(), R.begin() + frames, 0.f);
        }
        // a value that isn't a number would stay in the host's mix: silence it here
        for (uint32_t t = 0; t < frames; ++t) {
            if (!std::isfinite(L[t])) L[t] = 0;
            if (!std::isfinite(R[t])) R[t] = 0;
        }
        for (uint32_t t = 0; t < frames; ++t) {
            const uint32_t at = (uint32_t)((q.start + t) & (DPL_RING_FRAMES - 1));
            s->ring[0][at] = L[t];
            s->ring[1][at] = R[t];
        }
        const uint64_t end = q.start + frames;
        if (end > dpl_load64(&s->produced)) dpl_store64(&s->produced, end);
        ++r;
        dpl_store32(&s->req_read, r);
        dpl_futex_wake(&s->req_read);   // (an offline host waits on it)
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (frames > 0 && s->sample_rate > 0) {
            busyEma += (secs * s->sample_rate / frames - busyEma) * 0.05;
            dpl_store32(&s->load_permille, (uint32_t)std::min(9999.0, busyEma * 1000));
        }
        dpl_store32(&s->heartbeat, dpl_load32(&s->heartbeat) + 1);
    }
}

void handle(Instance* in, uint32_t cmd) {
    dpl_shm* s = in->shm;
    int32_t result = 0;
    uint32_t len = 0;
    // the UI and its images: the same for every instance, nothing the audio thread touches (no lock:
    // the first asks decode the images)
    if (cmd == DPL_CTRL_UI) {
        const char* j = in->e->ui_json ? in->e->ui_json() : nullptr;
        if (!j || !*j) result = -1;
        else {
            len = (uint32_t)std::min(std::strlen(j), (size_t)DPL_CTRL_BYTES - 1);
            std::memcpy(s->ctrl, j, len); s->ctrl[len] = 0;
        }
        s->ctrl_result = result; s->ctrl_len = len;
        return;
    }
    if (cmd == DPL_CTRL_IMAGE) {
        const uint8_t* px = nullptr;
        int32_t w = 0, h = 0;
        if (!in->e->ui_image || in->e->ui_image(s->ctrl_arg, &px, &w, &h) != 0 || !px || w <= 0 || h <= 0 || (uint64_t)w * h * 4 > DPL_CTRL_BYTES) result = -1;
        else { len = (uint32_t)w * (uint32_t)h * 4; std::memcpy(s->ctrl, px, len); }
        s->ctrl_result = result; s->ctrl_len = len;
        return;
    }
    std::lock_guard<std::mutex> lk(in->lock);
    switch (cmd) {
    case DPL_CTRL_INFO: {
        const char* j = in->e->info_json ? in->e->info_json() : "{}";
        len = (uint32_t)std::min(std::strlen(j), (size_t)DPL_CTRL_BYTES - 1);
        std::memcpy(s->ctrl, j, len); s->ctrl[len] = 0;
        break;
    }
    case DPL_CTRL_SAVE: {
        const int32_t n = in->e->save_state ? in->e->save_state(in->self, s->ctrl, (int32_t)DPL_CTRL_BYTES) : 0;
        if (n < 0) result = -1; else len = (uint32_t)n;
        break;
    }
    case DPL_CTRL_LOAD:
        result = in->e->load_state ? in->e->load_state(in->self, s->ctrl, (int32_t)std::min<uint32_t>(s->ctrl_len, DPL_CTRL_BYTES)) : -1;
        break;
    case DPL_CTRL_PRESET:
        result = in->e->load_preset ? in->e->load_preset(in->self, s->ctrl_arg) : -1;
        // fall through: the values after it
    case DPL_CTRL_VALUES: {
        std::string o = "{\"values\":[";
        const int n = std::max(0, std::min<int32_t>(cmd == DPL_CTRL_VALUES ? s->ctrl_arg : s->ctrl_len, 1024));
        for (int i = 0; i < n; ++i) {
            char b[32];
            std::snprintf(b, sizeof b, "%s%.9g", i ? "," : "", in->e->get_param ? in->e->get_param(in->self, (uint32_t)i) : 0.0f);
            o += b;
        }
        o += "]}";
        len = (uint32_t)std::min(o.size(), (size_t)DPL_CTRL_BYTES - 1);
        std::memcpy(s->ctrl, o.data(), len); s->ctrl[len] = 0;
        break;
    }
    case DPL_CTRL_PARAM_TEXT: {
        const float v = (float)std::atof(s->ctrl);
        len = in->e->param_text ? (uint32_t)std::max(0, in->e->param_text(in->self, (uint32_t)s->ctrl_arg, v, s->ctrl, 256)) : 0;
        s->ctrl[len] = 0;
        break;
    }
    default: result = -1;
    }
    s->ctrl_result = result;
    s->ctrl_len = len;
}

void ctrlLoop(std::shared_ptr<Instance> in) {
    dpl_shm* s = in->shm;
    uint32_t handled = dpl_load32(&s->ctrl_seq);
    auto lastIdle = std::chrono::steady_clock::now(), lastDisplay = lastIdle;
    std::vector<uint8_t> frame;
    while (true) {
        if (dpl_load32(&s->state) == DPL_STATE_CLOSING || in->stop.load()) break;
        const uint32_t seq = dpl_load32(&s->ctrl_seq);
        if (seq != handled) {
            handle(in.get(), s->ctrl_cmd);
            handled = seq;
            dpl_store32(&s->ctrl_done, seq);
            dpl_futex_wake(&s->ctrl_done);
            continue;
        }
        dpl_futex_wait(&s->ctrl_seq, seq, 33);
        const auto now = std::chrono::steady_clock::now();
        if (in->e->idle && now - lastIdle > std::chrono::milliseconds(30)) { in->e->idle(in->self); lastIdle = now; }
        // the plugin's own UI shown: its display, about 30 frames a second (a seqlock: odd while written)
        if (in->e->display && dpl_load32(&s->ui_visible) && now - lastDisplay > std::chrono::milliseconds(30)) {
            lastDisplay = now;
            frame.resize(DPL_DISPLAY_BYTES);
            const int32_t n = in->e->display(in->self, dpl_load32(&s->ui_layout), dpl_load32(&s->ui_page), frame.data(), (int32_t)frame.size());
            if (n > 0) {
                const uint32_t q = dpl_load32(&s->disp_seq);
                dpl_store32(&s->disp_seq, q | 1u);
                std::memcpy(s->disp, frame.data(), (size_t)n);
                dpl_store32(&s->disp_len, (uint32_t)n);
                dpl_store32(&s->disp_seq, (q | 1u) + 1u);
            }
        }
    }
    in->stop.store(true);
    dpl_futex_wake(&s->req_write);
    if (in->rt.joinable()) in->rt.join();
    in->e->destroy(in->self);
    in->self = nullptr;
    dpl_store32(&s->state, DPL_STATE_CLOSED);
    dpl_futex_wake(&s->state);
    munmap(s, sizeof(dpl_shm));
    close(in->fd);
    {
        std::lock_guard<std::mutex> lk(gMx);
        gAll.erase(std::remove(gAll.begin(), gAll.end(), in), gAll.end());
    }
    gCv.notify_all();
    in->ctrl.detach();
}

} // namespace

int attach(int fd, const dpl_entry* entry) {
    if (fd < 0 || !entry || entry->abi_version != DPL_ABI_VERSION) return -1;
    struct stat st{};
    if (fstat(fd, &st) == 0 && st.st_size > 0 && (size_t)st.st_size < sizeof(dpl_shm)) { close(fd); return -1; }
    auto* s = (dpl_shm*)dpl_map(fd, sizeof(dpl_shm));
    if (!s) { close(fd); return -1; }
    if (s->magic != DPL_SHM_MAGIC || s->version != DPL_PROTOCOL_VERSION || s->size != sizeof(dpl_shm)) {
        munmap(s, sizeof(dpl_shm)); close(fd); return -1;
    }
    auto in = std::make_shared<Instance>();
    in->fd = fd; in->shm = s; in->e = entry;
    in->host.ctx = in.get();
    in->host.set_status = setStatus;
    in->host.param_changed = paramChanged;
    in->host.param_noted = paramNoted;
    in->self = entry->create((double)s->sample_rate, std::max<uint32_t>(16, std::min<uint32_t>(s->max_frames, DPL_MAX_BLOCK)), &in->host);
    if (!in->self) {
        dpl_store32(&s->state, DPL_STATE_FAILED);
        dpl_futex_wake(&s->state);
        munmap(s, sizeof(dpl_shm)); close(fd);
        return -1;
    }
    s->pid = (uint32_t)getpid();
    {
        std::lock_guard<std::mutex> lk(gMx);
        in->id = gNextId++;
        gAll.push_back(in);
    }
    in->rt = std::thread(rtLoop, in.get());
    in->ctrl = std::thread(ctrlLoop, in);
    dpl_store32(&s->state, DPL_STATE_RUNNING);
    dpl_futex_wake(&s->state);
    return in->id;
}

void shutdownAll() {
    std::vector<std::shared_ptr<Instance>> all;
    {
        std::lock_guard<std::mutex> lk(gMx);
        all = gAll;
    }
    for (auto& in : all) {
        in->stop.store(true);
        dpl_futex_wake(&in->shm->ctrl_seq);
        dpl_futex_wake(&in->shm->req_write);
    }
    waitAll();
}

int running() {
    std::lock_guard<std::mutex> lk(gMx);
    return (int)gAll.size();
}

void waitAll() {
    std::unique_lock<std::mutex> lk(gMx);
    gCv.wait(lk, [] { return gAll.empty(); });
}

} // namespace dpl_server
