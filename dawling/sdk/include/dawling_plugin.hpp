// DAWLing plugin format: the C++ helper. A plugin is a class derived from dpl::Plugin and a
// description (dpl::Info: its name, license, parameters, presets); DPL_PLUGIN(Class, describe)
// makes the C entry point (dawling_plugin.h) from them. The SDK does the rest: the parameters'
// values and their changes in time, the state (the parameters by id, plus anything the plugin adds),
// splitting a block at its events.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "dawling_plugin.h"

namespace dpl {

enum ParamType { FLOAT = 0, INT = 1, BOOL = 2, CHOICE = 3 };

// how a value is shown, when it isn't as it is: DAWLing shows (curve(v) + add, inverted if asked) * mul,
// then the unit. seconds: below one, shown in ms; hz: v is a MIDI note, shown as its frequency.
struct Shown {
    enum Curve { LINEAR = 0, SQUARE, CUBE, QUARTIC, SQRT, EXP2 };
    int curve = LINEAR;
    float add = 0, mul = 1;
    bool invert = false, seconds = false, hz = false;
    bool set() const { return curve != LINEAR || add != 0 || mul != 1 || invert || seconds || hz; }
};

struct Param {
    std::string id, name, group, unit;
    Shown shown;
    int type = FLOAT;
    float min = 0, max = 1, def = 0;
    float step = 0;     // 0: continuous
    float centre = 0;   // the value at the middle of a knob (0: linear)
    std::vector<std::string> choices;   // CHOICE: the values 0..n-1
    std::string help;
};

inline Param floatParam(const char* id, const char* name, const char* group, float lo, float hi, float def, const char* unit = "", float centre = 0, float step = 0) {
    Param p; p.id = id; p.name = name; p.group = group; p.min = lo; p.max = hi; p.def = def; p.unit = unit; p.centre = centre; p.step = step; return p;
}
inline Param boolParam(const char* id, const char* name, const char* group, bool def) {
    Param p; p.id = id; p.name = name; p.group = group; p.type = BOOL; p.min = 0; p.max = 1; p.def = def ? 1.f : 0.f; p.step = 1; return p;
}
inline Param choiceParam(const char* id, const char* name, const char* group, std::vector<std::string> c, int def) {
    Param p; p.id = id; p.name = name; p.group = group; p.type = CHOICE; p.choices = std::move(c);
    p.min = 0; p.max = (float)std::max<size_t>(1, p.choices.size()) - 1; p.def = (float)def; p.step = 1; return p;
}

// the plugin's own folder, for files of its own (what a user imported, a cache): on Android its app's
// private files (getFilesDir()), on a desktop $DAWLING_PLUGIN_DATA/<id>, else ~/.local/share/
// dawling-plugins/<id>. It may not exist yet: make it (and what's in it) when you write. (dpl_server.cpp)
const std::string& dataDir();
void setDataDir(const std::string& dir);   // (the SDK's: the Android service, the runner)

// a UI image built into the plugin (dawling_embed_files): a PNG, decoded in the plugin's process
struct UiImage { std::string name; const unsigned char* png = nullptr; size_t size = 0; };
bool decodePng(const uint8_t* data, size_t n, std::vector<uint8_t>& rgba, int& w, int& h);   // (dpl_images.cpp)

struct Info {
    std::string id;           // reverse domain: "io.github.someone.myplugin"
    std::string name, vendor, version, description;
    std::string license;      // an SPDX id: "MIT", "AGPL-3.0-or-later"...
    std::string source;       // where its source is (required by copyleft licenses: DAWLing shows it)
    std::string credits;      // who made what it's built on
    std::vector<std::string> features;   // "guitar": notes carry strings and frets, it can follow a tuning
    int guitarStrings = 6;
    std::vector<Param> params;
    std::vector<std::string> presets;    // factory presets, by name (Plugin::loadPreset)
    // the plugin's own UI (docs/PLUGIN_UI.md): its layouts, skin and widgets as JSON, and its images.
    // Empty: DAWLing shows the parameters by group, as it always can.
    std::string ui;
    std::vector<UiImage> uiImages;
};

// ---- a little JSON, enough for the info and the state ----
namespace json {
inline std::string str(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
inline std::string num(double v) {
    if (!std::isfinite(v)) v = 0;
    char b[32]; std::snprintf(b, sizeof b, "%.9g", v); return b;
}
// a minimal reader: objects, arrays, strings, numbers, true / false / null
struct Value {
    enum Kind { NUL, NUM, STR, ARR, OBJ, BOOL } kind = NUL;
    double n = 0; bool b = false; std::string s;
    std::vector<Value> a; std::vector<std::pair<std::string, Value>> o;
    const Value* get(const std::string& k) const { for (auto& kv : o) if (kv.first == k) return &kv.second; return nullptr; }
    double numOr(double d) const { return kind == NUM ? n : kind == BOOL ? (b ? 1 : 0) : d; }
};
struct Reader {
    const char* p; const char* e;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
    bool lit(const char* w) { size_t n = std::strlen(w); if ((size_t)(e - p) >= n && std::strncmp(p, w, n) == 0) { p += n; return true; } return false; }
    bool string(std::string& out) {
        if (p >= e || *p != '"') return false;
        ++p;
        while (p < e && *p != '"') {
            if (*p == '\\' && p + 1 < e) {
                ++p;
                switch (*p) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'u': {
                    unsigned v = 0;
                    for (int k = 0; k < 4 && p + 1 < e; ++k) { ++p; v = v * 16 + (unsigned)(std::isdigit((unsigned char)*p) ? *p - '0' : (std::tolower((unsigned char)*p) - 'a' + 10)); }
                    if (v < 0x80) out += (char)v;
                    else if (v < 0x800) { out += (char)(0xC0 | (v >> 6)); out += (char)(0x80 | (v & 63)); }
                    else { out += (char)(0xE0 | (v >> 12)); out += (char)(0x80 | ((v >> 6) & 63)); out += (char)(0x80 | (v & 63)); }
                    break;
                }
                default: out += *p;
                }
                ++p;
            } else out += *p++;
        }
        if (p >= e) return false;
        ++p;
        return true;
    }
    bool value(Value& v, int depth = 0) {
        ws();
        if (p >= e || depth > 64) return false;
        if (*p == '{') {
            ++p; v.kind = Value::OBJ; ws();
            if (p < e && *p == '}') { ++p; return true; }
            while (true) {
                ws(); std::string k; if (!string(k)) return false;
                ws(); if (p >= e || *p != ':') return false; ++p;
                Value x; if (!value(x, depth + 1)) return false;
                v.o.emplace_back(std::move(k), std::move(x));
                ws(); if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == '}') { ++p; return true; }
                return false;
            }
        }
        if (*p == '[') {
            ++p; v.kind = Value::ARR; ws();
            if (p < e && *p == ']') { ++p; return true; }
            while (true) {
                Value x; if (!value(x, depth + 1)) return false;
                v.a.push_back(std::move(x));
                ws(); if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == ']') { ++p; return true; }
                return false;
            }
        }
        if (*p == '"') { v.kind = Value::STR; return string(v.s); }
        if (lit("true")) { v.kind = Value::BOOL; v.b = true; return true; }
        if (lit("false")) { v.kind = Value::BOOL; v.b = false; return true; }
        if (lit("null")) { v.kind = Value::NUL; return true; }
        char* end = nullptr;
        std::string tmp(p, (size_t)std::min<ptrdiff_t>(e - p, 64));
        v.n = std::strtod(tmp.c_str(), &end);
        if (end == tmp.c_str()) return false;
        p += end - tmp.c_str();
        v.kind = Value::NUM;
        return true;
    }
};
inline bool parse(const std::string& text, Value& out) { Reader r{text.data(), text.data() + text.size()}; return r.value(out); }
} // namespace json

// a value as Shown says (the same as DAWLing shows it)
inline std::string shownText(const Shown& s, const std::string& unit, float v) {
    char b[48];
    if (s.hz) {
        const double hz = 440.0 * std::pow(2.0, (v - 69.0) / 12.0);
        if (hz >= 1000) std::snprintf(b, sizeof b, "%.2f kHz", hz / 1000); else std::snprintf(b, sizeof b, "%.0f Hz", hz);
        return b;
    }
    double x = v;
    switch (s.curve) {
    case Shown::SQUARE: x = x * x; break;
    case Shown::CUBE: x = x * x * x; break;
    case Shown::QUARTIC: x = x * x; x = x * x; break;
    case Shown::SQRT: x = std::sqrt(std::max(0.0, x)); break;
    case Shown::EXP2: x = std::pow(2.0, x); break;
    default: break;
    }
    x += s.add;
    if (s.invert && x != 0) x = 1.0 / x;
    x *= s.mul;
    std::string u = unit;
    if (s.seconds && std::fabs(x) < 1.0) { x *= 1000; u = "ms"; }
    const double a = std::fabs(x);
    std::snprintf(b, sizeof b, a >= 100 ? "%.0f" : a >= 10 ? "%.1f" : "%.2f", x);
    return u.empty() ? std::string(b) : u == "%" ? std::string(b) + "%" : std::string(b) + " " + u;
}

inline std::string paramJson(const Param& p) {
    static const char* types[] = {"float", "int", "bool", "choice"};
    std::string o = "{\"id\":" + json::str(p.id) + ",\"name\":" + json::str(p.name) + ",\"group\":" + json::str(p.group) +
                    ",\"type\":\"" + types[std::max(0, std::min(3, p.type))] + "\",\"min\":" + json::num(p.min) + ",\"max\":" + json::num(p.max) +
                    ",\"default\":" + json::num(p.def);
    if (p.step > 0) o += ",\"step\":" + json::num(p.step);
    if (p.centre != 0) o += ",\"centre\":" + json::num(p.centre);
    if (!p.unit.empty()) o += ",\"unit\":" + json::str(p.unit);
    if (p.shown.set()) {
        static const char* curves[] = {"linear", "square", "cube", "quartic", "sqrt", "exp2"};
        o += ",\"shown\":{\"curve\":\"" + std::string(curves[std::max(0, std::min(5, p.shown.curve))]) + "\",\"add\":" + json::num(p.shown.add) +
             ",\"mul\":" + json::num(p.shown.mul) + (p.shown.invert ? ",\"invert\":true" : "") + (p.shown.seconds ? ",\"seconds\":true" : "") +
             (p.shown.hz ? ",\"hz\":true" : "") + "}";
    }
    if (!p.help.empty()) o += ",\"help\":" + json::str(p.help);
    if (!p.choices.empty()) {
        o += ",\"choices\":[";
        for (size_t i = 0; i < p.choices.size(); ++i) o += (i ? "," : "") + json::str(p.choices[i]);
        o += "]";
    }
    return o + "}";
}

inline std::string infoJson(const Info& in) {
    std::string o = "{\"format\":\"dawling-plugin\",\"abi\":" + std::to_string(DPL_ABI_VERSION) + ",\"kind\":\"instrument\"";
    o += ",\"id\":" + json::str(in.id) + ",\"name\":" + json::str(in.name) + ",\"vendor\":" + json::str(in.vendor) +
         ",\"version\":" + json::str(in.version) + ",\"license\":" + json::str(in.license) + ",\"source\":" + json::str(in.source) +
         ",\"description\":" + json::str(in.description) + ",\"credits\":" + json::str(in.credits);
    o += ",\"features\":[";
    for (size_t i = 0; i < in.features.size(); ++i) o += (i ? "," : "") + json::str(in.features[i]);
    o += "],\"guitar\":{\"strings\":" + std::to_string(in.guitarStrings) + "}";
    o += ",\"params\":[";
    for (size_t i = 0; i < in.params.size(); ++i) o += (i ? "," : "") + paramJson(in.params[i]);
    o += "],\"presets\":[";
    for (size_t i = 0; i < in.presets.size(); ++i) o += (i ? "," : "") + json::str(in.presets[i]);
    return o + "]}";
}

// ---- the display: what the UI's custom widgets draw, and its live values ----
// colors: 0xAARRGGBB (rgba() makes one)
inline uint32_t rgba(int r, int g, int b, int a = 255) { return (uint32_t)(a & 255) << 24 | (uint32_t)(r & 255) << 16 | (uint32_t)(g & 255) << 8 | (uint32_t)(b & 255); }
inline uint32_t withAlpha(uint32_t c, float a) { return (c & 0xFFFFFFu) | (uint32_t)(std::max(0.f, std::min(1.f, a)) * 255.f + 0.5f) << 24; }

class Canvas {
public:
    // (the widget's own units: its rect in the layout, 0..w, 0..h)
    void rect(float x, float y, float w, float h, uint32_t c) { op(DPL_DRAW_RECT, {x, y, w, h}, {c}); }
    void roundRect(float x, float y, float w, float h, float r, uint32_t c) { op(DPL_DRAW_RRECT, {x, y, w, h, r}, {c}); }
    void roundRectStroke(float x, float y, float w, float h, float r, float width, uint32_t c) { op(DPL_DRAW_RRECT_STROKE, {x, y, w, h, r, width}, {c}); }
    void line(float x0, float y0, float x1, float y1, float width, uint32_t c) { op(DPL_DRAW_LINE, {x0, y0, x1, y1, width}, {c}); }
    void circle(float cx, float cy, float r, uint32_t c) { op(DPL_DRAW_CIRCLE, {cx, cy, r}, {c}); }
    void arc(float cx, float cy, float r, float a0, float a1, float width, uint32_t c) { op(DPL_DRAW_ARC, {cx, cy, r, a0, a1, width}, {c}); }
    void triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c) { op(DPL_DRAW_TRIANGLE, {x0, y0, x1, y1, x2, y2}, {c}); }
    void gradient(float x, float y, float w, float h, uint32_t top, uint32_t bottom) { op(DPL_DRAW_GRADIENT, {x, y, w, h}, {top, bottom}); }
    void clip(float x, float y, float w, float h) { op(DPL_DRAW_CLIP, {x, y, w, h}, {}); }
    void unclip() { op(DPL_DRAW_UNCLIP, {}, {}); }
    // n points (x, y pairs)
    void polyline(const float* xy, int n, float width, uint32_t c) {
        if (n < 2) return;
        words_.push_back((uint32_t)DPL_DRAW_POLYLINE | (uint32_t)(3 + 2 * n) << 16);
        words_.push_back((uint32_t)n); pushF(width); words_.push_back(c);
        for (int i = 0; i < 2 * n; ++i) pushF(xy[i]);
    }
    // align: 0 left, 1 centre, 2 right; font: 0 the UI's, 1 mono
    void text(float x, float baseline, const std::string& s, float size, uint32_t c, int align = 0, int font = 0) {
        const uint32_t nb = (uint32_t)s.size(), nw = (nb + 3) / 4;
        words_.push_back((uint32_t)DPL_DRAW_TEXT | (uint32_t)(7 + nw) << 16);
        pushF(x); pushF(baseline); pushF(size); words_.push_back(c); words_.push_back((uint32_t)align); words_.push_back((uint32_t)font); words_.push_back(nb);
        const size_t at = words_.size();
        words_.resize(at + nw, 0);
        if (nb) std::memcpy(&words_[at], s.data(), nb);
    }
    // a frame of an image (a vertical strip of `frames`; 1: the whole image), by its index or name
    void image(int index, float x, float y, float w, float h, int frame = 0, int frames = 1, float alpha = 1) {
        words_.push_back((uint32_t)DPL_DRAW_IMAGE | 8u << 16);
        words_.push_back((uint32_t)index); words_.push_back((uint32_t)frame); words_.push_back((uint32_t)std::max(1, frames));
        pushF(x); pushF(y); pushF(w); pushF(h); pushF(alpha);
    }
    void image(const std::string& name, float x, float y, float w, float h, int frame = 0, int frames = 1, float alpha = 1) {
        const int i = imageIndex(name);
        if (i >= 0) image(i, x, y, w, h, frame, frames, alpha);
    }
    int imageIndex(const std::string& name) const {
        if (images_) for (size_t i = 0; i < images_->size(); ++i) if ((*images_)[i] == name) return (int)i;
        return -1;
    }
    float width() const { return w_; }
    float height() const { return h_; }
    // (the SDK's)
    std::vector<uint32_t> words_;
    const std::vector<std::string>* images_ = nullptr;
    float w_ = 0, h_ = 0;

private:
    void pushF(float f) { uint32_t u; std::memcpy(&u, &f, 4); words_.push_back(u); }
    void op(int code, std::initializer_list<float> fs, std::initializer_list<uint32_t> cs) {
        words_.push_back((uint32_t)code | (uint32_t)(fs.size() + cs.size()) << 16);
        for (float f : fs) pushF(f);
        for (uint32_t c : cs) words_.push_back(c);
    }
};

class Display {
public:
    // a live value of the UI's "values" (meters, an image's frame...), by name or index
    void value(const std::string& name, float v) { for (size_t i = 0; i < names_.size(); ++i) if (names_[i] == name) { value((int)i, v); return; } }
    void value(int i, float v) { if (i >= 0 && i < (int)values_.size()) values_[(size_t)i] = v; }
    // the canvas of a custom widget (its "id" in the layout); drawn from scratch each frame
    Canvas& canvas(int widgetId) {
        for (auto& c : canvases_) if (c.first == widgetId) return c.second;
        canvases_.emplace_back(widgetId, Canvas());
        Canvas& c = canvases_.back().second;
        c.images_ = images_;
        for (auto& s : sizes_) if (s.first == widgetId) { c.w_ = s.second.first; c.h_ = s.second.second; }
        return c;
    }
    double time() const { return time_; }   // seconds (for animation)
    int layout() const { return layout_; }  // the layout shown (its index in the UI's "layouts")
    int page() const { return page_; }      // the page shown (its index in the UI's "pages")
    // (the SDK's)
    std::vector<std::string> names_;
    std::vector<float> values_;
    std::vector<std::pair<int, Canvas>> canvases_;
    std::vector<std::pair<int, std::pair<float, float>>> sizes_;   // each custom widget's size, if it's shown (the layout's first)
    const std::vector<std::string>* images_ = nullptr;
    double time_ = 0;
    int layout_ = 0, page_ = 0;
    int32_t write(uint8_t* buf, int32_t cap) const {
        std::vector<uint32_t> w;
        w.push_back(DPL_DISPLAY_MAGIC);
        w.push_back((uint32_t)values_.size());
        for (float f : values_) { uint32_t u; std::memcpy(&u, &f, 4); w.push_back(u); }
        w.push_back((uint32_t)canvases_.size());
        for (auto& c : canvases_) {
            w.push_back((uint32_t)c.first);
            w.push_back((uint32_t)c.second.words_.size());
            w.insert(w.end(), c.second.words_.begin(), c.second.words_.end());
        }
        const size_t bytes = w.size() * 4;
        if ((int64_t)bytes > cap) return 0;   // (too much drawing for a frame: none this time)
        std::memcpy(buf, w.data(), bytes);
        return (int32_t)bytes;
    }
};

// ---- the plugin ----
class Plugin {
public:
    virtual ~Plugin() = default;

    // ---- what a plugin implements ----
    virtual void prepare(double /*sampleRate*/, int /*maxFrames*/) {}
    // a note (on, off, bend, gain, pan), all notes off, a palm, a string's tuning, the sustain pedal.
    // (Parameters come through paramChanged.)
    virtual void event(const dpl_event& /*e*/) {}
    // n frames, overwriting L and R; called between the block's events
    virtual void render(float* L, float* R, int n) = 0;
    // a parameter's new value (already in param(index)); from the host or setParam
    virtual void paramChanged(int /*index*/, float /*value*/) {}
    virtual void transport(double /*tempo*/, double /*beat*/, bool /*playing*/, bool /*offline*/) {}
    virtual int activeVoices() const { return 0; }
    // state beyond the parameters (patterns, a sample's path...): saved and loaded with them
    virtual std::string saveExtra() { return std::string(); }
    virtual void loadExtra(const std::string& /*s*/) {}
    // a factory preset (Info::presets): set the parameters with setParam; false if it can't
    virtual bool loadPreset(int /*index*/) { return false; }
    // a value as text; the default: a choice's name, on / off, or the number and its unit
    virtual std::string paramText(int index, float v) const {
        if (index < 0 || index >= (int)values_.size()) return std::string();
        const Param& p = info_->params[(size_t)index];
        if (p.type == CHOICE) { const int k = (int)std::lround(v); return k >= 0 && k < (int)p.choices.size() ? p.choices[(size_t)k] : std::string(); }
        if (p.type == BOOL) return v > 0.5f ? "On" : "Off";
        if (p.shown.set()) return shownText(p.shown, p.unit, v);
        char b[48];
        const float span = p.max - p.min;
        std::snprintf(b, sizeof b, p.type == INT || p.step >= 1 ? "%.0f" : span > 50 ? "%.0f" : span > 5 ? "%.1f" : "%.2f", v);
        return p.unit.empty() ? std::string(b) : std::string(b) + " " + p.unit;
    }
    // background work on the control thread (~30 times a second)
    virtual void idle() {}
    // the plugin's own UI (Info::ui): its display's next frame (its custom widgets' drawing, its live
    // values). The control thread, about 30 times a second while it's shown, AT THE SAME TIME as the
    // audio thread: read what that writes through atomics.
    virtual void display(Display& /*d*/) {}
    // a custom widget touched (phase DPL_TOUCH_*; x, y in its own units; finger: which one). The audio
    // thread, in order with the notes.
    virtual void touch(int /*widget*/, int /*phase*/, float /*x*/, float /*y*/, int /*finger*/) {}

    // ---- what a plugin calls ----
    float param(int index) const { return index >= 0 && index < (int)values_.size() ? values_[(size_t)index] : 0.f; }
    float param(const char* id) const { return param(paramIndex(id)); }
    int paramIndex(const char* id) const {
        auto it = byId_.find(id);
        return it == byId_.end() ? -1 : it->second;
    }
    // a change the plugin makes itself (a preset): the host is told and shows it
    void setParam(int index, float v) {
        if (index < 0 || index >= (int)values_.size()) return;
        values_[(size_t)index] = clampParam(index, v);
        paramChanged(index, values_[(size_t)index]);
        if (host_.param_changed) host_.param_changed(host_.ctx, (uint32_t)index, values_[(size_t)index]);
    }
    void setStatus(const std::string& json) { if (host_.set_status) host_.set_status(host_.ctx, json.c_str()); }
    double sampleRate() const { return sampleRate_; }
    int maxFrames() const { return maxFrames_; }
    const Info& info() const { return *info_; }
    int paramCount() const { return (int)values_.size(); }

    // ---- the SDK's (not for the plugin) ----
    void dplInit(const Info* info, double sr, int maxFrames, const dpl_host* host) {
        info_ = info; sampleRate_ = sr; maxFrames_ = maxFrames;
        if (host) host_ = *host;
        values_.resize(info->params.size());
        for (size_t i = 0; i < info->params.size(); ++i) { values_[i] = info->params[i].def; byId_[info->params[i].id] = (int)i; }
    }
    void dplProcess(const dpl_block* b) {
        transport(b->tempo, b->beat, b->playing != 0, b->offline != 0);
        uint32_t pos = 0;
        for (uint32_t k = 0; k < b->num_events; ++k) {
            const dpl_event& e = b->events[k];
            const uint32_t at = std::min(e.frame, b->frames);
            if (at > pos) { render(b->out_left + pos, b->out_right + pos, (int)(at - pos)); pos = at; }
            if (e.type == DPL_EVENT_TOUCH) { touch(e.id, e.flags, e.value, e.value2, e.key); continue; }
            if (e.type == DPL_EVENT_PARAM) {
                if (e.id >= 0 && e.id < (int)values_.size()) {
                    values_[(size_t)e.id] = clampParam(e.id, e.value);
                    if (host_.param_noted) host_.param_noted(host_.ctx, (uint32_t)e.id, values_[(size_t)e.id]);
                    paramChanged(e.id, values_[(size_t)e.id]);
                }
            } else event(e);
        }
        if (pos < b->frames) render(b->out_left + pos, b->out_right + pos, (int)(b->frames - pos));
    }
    std::string dplSave() {
        std::string o = "{\"params\":{";
        for (size_t i = 0; i < values_.size(); ++i) o += (i ? "," : "") + json::str(info_->params[i].id) + ":" + json::num(values_[i]);
        return o + "},\"extra\":" + json::str(saveExtra()) + "}";
    }
    bool dplLoad(const std::string& s) {
        json::Value v;
        if (!json::parse(s, v) || v.kind != json::Value::OBJ) return false;
        // every parameter the state doesn't name goes to its default (a state from an older version)
        const json::Value* ps = v.get("params");
        for (size_t i = 0; i < values_.size(); ++i) {
            const json::Value* x = ps ? ps->get(info_->params[i].id) : nullptr;
            values_[i] = clampParam((int)i, x ? (float)x->numOr(info_->params[i].def) : info_->params[i].def);
        }
        for (size_t i = 0; i < values_.size(); ++i) paramChanged((int)i, values_[i]);
        if (const json::Value* x = v.get("extra")) if (x->kind == json::Value::STR) loadExtra(x->s);
        return true;
    }
    std::string dplValues() const {
        std::string o = "{\"values\":[";
        for (size_t i = 0; i < values_.size(); ++i) o += (i ? "," : "") + json::num(values_[i]);
        return o + "]}";
    }
    float clampParam(int i, float v) const {
        const Param& p = info_->params[(size_t)i];
        if (!std::isfinite(v)) v = p.def;
        v = std::max(p.min, std::min(p.max, v));
        if (p.type != FLOAT) v = std::round(v);
        return v;
    }

private:
    const Info* info_ = nullptr;
    double sampleRate_ = 48000;
    int maxFrames_ = 256;
    dpl_host host_{nullptr, nullptr, nullptr, nullptr};
    std::vector<float> values_;
    std::map<std::string, int> byId_;
};

namespace detail {
// the UI as DAWLing gets it: the plugin's layout JSON with its images' names and sizes added; the
// images decoded once
struct UiPack {
    std::string json;
    std::vector<std::string> names;
    std::vector<std::vector<uint8_t>> rgba;
    std::vector<std::pair<int, int>> sizes;
    std::vector<std::string> values;                                  // the layout's "values"
    struct Widget { int layout, id; float w, h; std::vector<int> pages; };
    std::vector<Widget> widgets;                                      // custom widgets: their layout, id, size, pages (none: all)
    std::vector<std::string> pageNames;
    void make(const Info& in) {
        if (in.ui.empty()) return;
        json::Value v;
        if (!json::parse(in.ui, v) || v.kind != json::Value::OBJ) return;
        if (const json::Value* vs = v.get("values")) for (auto& x : vs->a) values.push_back(x.s);
        if (const json::Value* ps = v.get("pages")) for (auto& x : ps->a) pageNames.push_back(x.s);
        auto pagesOf = [&](const json::Value* p) {
            std::vector<int> out;
            auto one = [&](const json::Value& x) {
                if (x.kind == json::Value::NUM) out.push_back((int)x.n);
                else for (size_t k = 0; k < pageNames.size(); ++k) if (pageNames[k] == x.s) out.push_back((int)k);
            };
            if (p && p->kind == json::Value::ARR) for (auto& x : p->a) one(x);
            else if (p && p->kind != json::Value::NUL) one(*p);
            return out;
        };
        // custom widgets' sizes, layout by layout
        if (const json::Value* ls = v.get("layouts"))
            for (size_t li = 0; li < ls->a.size(); ++li)
                if (const json::Value* ws = ls->a[li].get("widgets"))
                    for (auto& w : ws->a) {
                        const json::Value* t = w.get("type");
                        const json::Value* id = w.get("id");
                        const json::Value* r = w.get("rect");
                        if (!t || t->s != "custom" || !id || !r || r->a.size() < 4) continue;
                        widgets.push_back({(int)li, (int)id->numOr(0), (float)r->a[2].numOr(0), (float)r->a[3].numOr(0), pagesOf(w.get("page"))});
                    }
        std::string imgs = "[";
        for (const UiImage& im : in.uiImages) {
            std::vector<uint8_t> px;
            int w = 0, h = 0;
            if (!im.png || !decodePng(im.png, im.size, px, w, h)) { std::fprintf(stderr, "dpl: the UI image %s isn't a PNG\n", im.name.c_str()); w = h = 1; px.assign(4, 0); }
            imgs += std::string(names.empty() ? "" : ",") + "{\"name\":" + json::str(im.name) + ",\"w\":" + std::to_string(w) + ",\"h\":" + std::to_string(h) + "}";
            names.push_back(im.name);
            rgba.push_back(std::move(px));
            sizes.push_back({w, h});
        }
        imgs += "]";
        // {"images":[...], ...the layout's own keys}
        const size_t brace = in.ui.find('{');
        json = "{\"images\":" + imgs + "," + in.ui.substr(brace + 1);
    }
};

template <class P>
const dpl_entry* entry(Info (*describe)()) {
    static Info info = describe();
    static std::string infoText = infoJson(info);
    static UiPack ui;
    static bool uiMade = false;
    static auto uiOnce = []() -> UiPack& { if (!uiMade) { ui.make(info); uiMade = true; } return ui; };
    static dpl_entry e = {
        DPL_ABI_VERSION, 0,
        []() -> const char* { return infoText.c_str(); },
        [](double sr, uint32_t maxFrames, const dpl_host* host) -> void* {
            if (dataDir().empty()) {
                // (a desktop: under DAWLING_PLUGIN_DATA, or the user's data folder, by the plugin's id)
                const char* base = std::getenv("DAWLING_PLUGIN_DATA");
                const char* home = std::getenv("HOME");
                std::string d = base && *base ? std::string(base) : home ? std::string(home) + "/.local/share/dawling-plugins" : std::string("dawling-plugins");
                setDataDir(d + "/" + info.id);
            }
            auto* p = new P();
            p->dplInit(&info, sr, (int)maxFrames, host);
            p->prepare(sr, (int)maxFrames);
            for (int i = 0; i < p->paramCount(); ++i) p->paramChanged(i, p->param(i));
            return p;
        },
        [](void* self) { delete static_cast<P*>(self); },
        [](void* self, const dpl_block* b) { static_cast<P*>(self)->dplProcess(b); },
        [](void* self, char* buf, int32_t cap) -> int32_t {
            const std::string s = static_cast<P*>(self)->dplSave();
            if ((int32_t)s.size() > cap) return -(int32_t)s.size();
            std::memcpy(buf, s.data(), s.size());
            return (int32_t)s.size();
        },
        [](void* self, const char* data, int32_t len) -> int32_t { return static_cast<P*>(self)->dplLoad(std::string(data, (size_t)std::max(0, len))) ? 0 : -1; },
        [](void* self, int32_t index) -> int32_t { return static_cast<P*>(self)->loadPreset(index) ? 0 : -1; },
        [](void* self, uint32_t index, float value, char* buf, int32_t cap) -> int32_t {
            const std::string s = static_cast<P*>(self)->paramText((int)index, value);
            const int32_t n = std::min<int32_t>((int32_t)s.size(), cap - 1);
            if (n < 0) return 0;
            std::memcpy(buf, s.data(), (size_t)n); buf[n] = 0;
            return n;
        },
        [](void* self) { static_cast<P*>(self)->idle(); },
        [](void* self) -> uint32_t { return (uint32_t)std::max(0, static_cast<P*>(self)->activeVoices()); },
        [](void* self, uint32_t index) -> float { return static_cast<P*>(self)->param((int)index); },
        []() -> const char* { return uiOnce().json.c_str(); },
        [](int32_t index, const uint8_t** px, int32_t* w, int32_t* h) -> int32_t {
            UiPack& u = uiOnce();
            if (index < 0 || index >= (int32_t)u.rgba.size()) return -1;
            *px = u.rgba[(size_t)index].data(); *w = u.sizes[(size_t)index].first; *h = u.sizes[(size_t)index].second;
            return 0;
        },
        [](void* self, uint32_t layout, uint32_t page, uint8_t* buf, int32_t cap) -> int32_t {
            UiPack& u = uiOnce();
            if (u.json.empty()) return 0;
            static thread_local Display d;
            static thread_local auto t0 = std::chrono::steady_clock::now();
            d.names_ = u.values;
            d.values_.assign(u.values.size(), 0.f);
            d.canvases_.clear();
            d.sizes_.clear();
            // (the custom widgets on the page shown: the others have no size, so nothing's drawn for them)
            for (auto& w : u.widgets)
                if ((uint32_t)w.layout == layout && (w.pages.empty() || std::find(w.pages.begin(), w.pages.end(), (int)page) != w.pages.end()))
                    d.sizes_.push_back({w.id, {w.w, w.h}});
            d.layout_ = (int)layout;
            d.page_ = (int)page;
            d.images_ = &u.names;
            d.time_ = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            static_cast<P*>(self)->display(d);
            return d.write(buf, cap);
        },
    };
    return &e;
}
} // namespace detail
} // namespace dpl

// the entry point: DPL_PLUGIN(MyPlugin, describeMyPlugin) in one .cpp of the plugin
#define DPL_PLUGIN(PluginClass, describeFunction) \
    extern "C" DPL_EXPORT const dpl_entry* dawling_plugin_entry(void) { return dpl::detail::entry<PluginClass>(describeFunction); }
