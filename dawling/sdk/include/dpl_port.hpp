// DAWLing plugin SDK: the porting kit. What a plugin written for JUCE (or another framework) usually
// leans on, without the framework, so its DSP can be moved over as it is:
//
//   dpl::Mailbox<T>       hand an object built on a worker thread to the audio thread, lock-free
//                         (a model, impulse responses, a wavetable); the worker frees the old one
//   dpl::SpscQueue<T, N>  a single-producer single-consumer queue (juce::AbstractFifo's use)
//   dpl::Smoothed         a value that glides to its target (juce::SmoothedValue, linear)
//   dpl::ParamMirror      the plugin's parameters, readable from any thread, with a version that
//                         moves when one changes (a worker rebuilds what depends on them)
//   dpl::Worker           a background thread that runs a job when notified (a solver, a loader)
//   dpl::xmlPreset        a preset or state written as JUCE's AudioProcessorValueTreeState writes
//                         them: <PARAM id="..." value="..."/> (and the root element's attributes)
//   dpl::NoteMap          which voice (string, slot, MIDI key...) each of the host's note ids went to
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <map>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dpl {

// ---- one object from a worker to the audio thread (the newest wins) ----
template <class T>
class Mailbox {
public:
    ~Mailbox() { delete pending_.load(); delete trash_.load(); delete current_; }
    // the worker: hand over p (owned from now on); frees what the audio thread let go
    void post(T* p) { collect(); delete pending_.exchange(p); }
    void collect() { delete trash_.exchange(nullptr); }
    // the audio thread: the newest object (or the one it had)
    T* take() {
        if (trash_.load() == nullptr)
            if (T* p = pending_.exchange(nullptr)) { trash_.store(current_); current_ = p; }
        return current_;
    }
    T* current() const { return current_; }
    bool waiting() const { return pending_.load() != nullptr; }

private:
    std::atomic<T*> pending_{nullptr}, trash_{nullptr};
    T* current_ = nullptr;
};

// ---- a lock-free queue, one thread in, one out ----
template <class T, int N>
class SpscQueue {
public:
    bool push(const T& v) {
        const int h = head_.load(std::memory_order_relaxed), nh = (h + 1) % N;
        if (nh == tail_.load(std::memory_order_acquire)) return false;
        buf_[h] = v;
        head_.store(nh, std::memory_order_release);
        return true;
    }
    bool pop(T& v) {
        const int t = tail_.load(std::memory_order_relaxed);
        if (t == head_.load(std::memory_order_acquire)) return false;
        v = buf_[t];
        tail_.store((t + 1) % N, std::memory_order_release);
        return true;
    }

private:
    T buf_[N];
    std::atomic<int> head_{0}, tail_{0};
};

// ---- a value gliding to its target over a time ----
class Smoothed {
public:
    void reset(double sampleRate, double seconds) { steps_ = std::max(1, (int)(sampleRate * seconds)); left_ = 0; cur_ = target_; }
    void setCurrentAndTarget(float v) { cur_ = target_ = v; left_ = 0; }
    void setTarget(float v) {
        if (v == target_) return;
        target_ = v; left_ = steps_; step_ = (target_ - cur_) / (float)steps_;
    }
    float next() {
        if (left_ <= 0) return cur_ = target_;
        --left_; cur_ += step_;
        return cur_;
    }
    float current() const { return cur_; }
    float target() const { return target_; }
    bool moving() const { return left_ > 0; }

private:
    float cur_ = 0, target_ = 0, step_ = 0;
    int steps_ = 1, left_ = 0;
};

// ---- the parameters for other threads ----
class ParamMirror {
public:
    void resize(int n) { v_ = std::vector<std::atomic<float>>((size_t)n); }
    // the thread that owns the values (the audio thread, in Plugin::paramChanged)
    void set(int i, float x) {
        if (i < 0 || i >= (int)v_.size()) return;
        if (v_[(size_t)i].exchange(x, std::memory_order_relaxed) != x) version_.fetch_add(1, std::memory_order_release);
    }
    float get(int i) const { return i >= 0 && i < (int)v_.size() ? v_[(size_t)i].load(std::memory_order_relaxed) : 0.f; }
    unsigned version() const { return version_.load(std::memory_order_acquire); }

private:
    std::vector<std::atomic<float>> v_;
    std::atomic<unsigned> version_{1};
};

// ---- a background thread running a job when there's something to do ----
// job() is called after notify() (and every `poll` while it waits); it returns true while there's more
// to do at once. waitIdle() blocks until the job has caught up (an offline render needs the result).
class Worker {
public:
    ~Worker() { stop(); }
    void start(std::function<bool()> job, std::chrono::milliseconds poll = std::chrono::milliseconds(50)) {
        stop();
        job_ = std::move(job); poll_ = poll; quit_ = false;
        thread_ = std::thread([this] { loop(); });
    }
    void stop() {
        { std::lock_guard<std::mutex> lk(mx_); quit_ = true; }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    void notify() { { std::lock_guard<std::mutex> lk(mx_); ++asked_; } cv_.notify_all(); }
    bool waitIdle(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lk(mx_);
        const unsigned want = asked_;
        return idleCv_.wait_for(lk, timeout, [&] { return quit_ || (done_ >= want && !busy_); });
    }
    bool busy() const { return busy_.load(); }

private:
    std::function<bool()> job_;
    std::chrono::milliseconds poll_{50};
    std::thread thread_;
    std::mutex mx_;
    std::condition_variable cv_, idleCv_;
    unsigned asked_ = 1, done_ = 0;
    bool quit_ = false;
    std::atomic<bool> busy_{false};
    void loop() {
        std::unique_lock<std::mutex> lk(mx_);
        while (!quit_) {
            const unsigned now = asked_;
            if (done_ >= now) cv_.wait_for(lk, poll_);
            if (quit_) break;
            const unsigned taking = asked_;
            busy_ = true;
            lk.unlock();
            bool more = true;
            while (more) { more = job_(); if (more) { std::lock_guard<std::mutex> q(mx_); if (quit_) break; } }
            lk.lock();
            busy_ = false;
            done_ = taking;
            idleCv_.notify_all();
        }
        busy_ = false;
        idleCv_.notify_all();
    }
};

// ---- JUCE-style XML presets: <Root name="..." ...><PARAM id="x" value="0.5"/>...</Root> ----
struct XmlPreset {
    std::string tag;                              // the root element's name
    std::map<std::string, std::string> attrs;     // the root's attributes (name, category, version...)
    std::map<std::string, float> values;          // PARAM id -> value
    std::string attr(const std::string& k) const { auto it = attrs.find(k); return it == attrs.end() ? std::string() : it->second; }
};
namespace detail {
inline std::string xmlUnescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { o += s[i]; continue; }
        const size_t e = s.find(';', i);
        if (e == std::string::npos) { o += s[i]; continue; }
        const std::string ent = s.substr(i + 1, e - i - 1);
        if (ent == "amp") o += '&'; else if (ent == "lt") o += '<'; else if (ent == "gt") o += '>';
        else if (ent == "quot") o += '"'; else if (ent == "apos") o += '\'';
        else if (!ent.empty() && ent[0] == '#') o += (char)std::strtol(ent.c_str() + (ent.size() > 1 && ent[1] == 'x' ? 2 : 1), nullptr, ent.size() > 1 && ent[1] == 'x' ? 16 : 10);
        else o += "&" + ent + ";";
        i = e;
    }
    return o;
}
// the attributes of the element whose text starts at p (after its name), up to its '>'
inline std::map<std::string, std::string> xmlAttrs(const std::string& t, size_t& p) {
    std::map<std::string, std::string> a;
    while (p < t.size() && t[p] != '>') {
        while (p < t.size() && (t[p] == ' ' || t[p] == '\t' || t[p] == '\n' || t[p] == '\r' || t[p] == '/')) ++p;
        if (p >= t.size() || t[p] == '>') break;
        const size_t k0 = p;
        while (p < t.size() && t[p] != '=' && t[p] != ' ' && t[p] != '>') ++p;
        const std::string key = t.substr(k0, p - k0);
        while (p < t.size() && t[p] == ' ') ++p;
        if (p >= t.size() || t[p] != '=') continue;
        ++p;
        while (p < t.size() && t[p] == ' ') ++p;
        if (p >= t.size()) break;
        const char q = t[p];
        if (q != '"' && q != '\'') continue;
        const size_t v0 = ++p;
        while (p < t.size() && t[p] != q) ++p;
        a[key] = xmlUnescape(t.substr(v0, p - v0));
        if (p < t.size()) ++p;
    }
    return a;
}
} // namespace detail

inline bool xmlPreset(const std::string& text, XmlPreset& out) {
    out = XmlPreset();
    size_t p = 0;
    // the root: the first element that isn't <?...?> or <!--...-->
    while (true) {
        p = text.find('<', p);
        if (p == std::string::npos) return false;
        if (text.compare(p, 2, "<?") == 0 || text.compare(p, 2, "<!") == 0) { p = text.find('>', p); if (p == std::string::npos) return false; continue; }
        break;
    }
    size_t n0 = ++p;
    while (p < text.size() && text[p] != ' ' && text[p] != '>' && text[p] != '/') ++p;
    out.tag = text.substr(n0, p - n0);
    out.attrs = detail::xmlAttrs(text, p);
    while ((p = text.find("<PARAM", p)) != std::string::npos) {
        p += 6;
        auto a = detail::xmlAttrs(text, p);
        auto id = a.find("id"), v = a.find("value");
        if (id != a.end() && v != a.end()) out.values[id->second] = std::strtof(v->second.c_str(), nullptr);
    }
    return !out.tag.empty();
}

// ---- the host's note ids, and where each went ----
// set(id, v) when a note starts on voice v; take(id) when it ends gives v (or -1). A voice taken by
// another note belongs to that note's id: the old note's end then does nothing. No allocation (the
// audio thread); at most N notes are remembered, the oldest forgotten first.
template <int N = 128>
class NoteMap {
public:
    void set(int id, int voice) {
        forget(voice);
        int at = -1;
        for (int k = 0; k < N; ++k) if (id_[k] == kFree) { at = k; break; }
        if (at < 0) { at = oldest(); }
        id_[at] = id; voice_[at] = voice; age_[at] = ++clock_;
    }
    int take(int id) {
        for (int k = 0; k < N; ++k) if (id_[k] == id) { id_[k] = kFree; return voice_[k]; }
        return -1;
    }
    int find(int id) const { for (int k = 0; k < N; ++k) if (id_[k] == id) return voice_[k]; return -1; }
    void forget(int voice) { for (int k = 0; k < N; ++k) if (id_[k] != kFree && voice_[k] == voice) id_[k] = kFree; }
    bool holds(int voice) const { for (int k = 0; k < N; ++k) if (id_[k] != kFree && voice_[k] == voice) return true; return false; }
    void clear() { for (int k = 0; k < N; ++k) id_[k] = kFree; }
    template <class F> void each(F f) const { for (int k = 0; k < N; ++k) if (id_[k] != kFree) f(id_[k], voice_[k]); }

private:
    static constexpr int kFree = -0x7fffffff;
    int id_[N] = {}, voice_[N] = {};
    unsigned age_[N] = {}, clock_ = 0;
    struct Init { Init(int* ids) { for (int k = 0; k < N; ++k) ids[k] = kFree; } } init_{id_};
    int oldest() const { int o = 0; for (int k = 1; k < N; ++k) if (age_[k] < age_[o]) o = k; return o; }
};

} // namespace dpl
