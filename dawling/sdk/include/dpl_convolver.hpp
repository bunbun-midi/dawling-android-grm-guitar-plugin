// DAWLing plugin SDK: a real-time convolution with no latency, for impulse responses of any length
// (a guitar's body, a room, a cabinet). The part a JUCE plugin gets from juce::dsp::Convolution.
//
//   dpl::ConvolverIR ir(h, n);          // off the audio thread: cuts h into blocks, transforms them
//   dpl::Convolver conv;                // the audio thread
//   conv.setIR(&ir);                    // wait-free: the IR must outlive its use (keep it in your model)
//   conv.process(in, out, frames);      // any number of frames, in and out may be the same buffer
//
// How: the first `block` taps are a direct FIR (no latency); the rest is a uniformly partitioned
// overlap-save convolution in the frequency domain, one block behind, which is exactly where the
// rest of the response starts. Its work is done once a block (one FFT forward, one back, and a
// multiply-add over the partitions); everything is allocated in setIR's IR and in prepare.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the DAWLing Phone authors
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace dpl {

// a complex FFT of a power-of-two size, its tables made once
class FFT {
public:
    explicit FFT(int n = 0) { init(n); }
    void init(int n) {
        n_ = n;
        if (n <= 0) return;
        rev_.assign((size_t)n, 0);
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev_[(size_t)i] = r;
        }
        cos_.resize((size_t)n / 2); sin_.resize((size_t)n / 2);
        for (int k = 0; k < n / 2; ++k) {
            const double a = -2.0 * 3.14159265358979323846 * k / n;
            cos_[(size_t)k] = (float)std::cos(a); sin_[(size_t)k] = (float)std::sin(a);
        }
    }
    int size() const { return n_; }
    // in place; inverse: the conjugate transform, scaled by 1/n
    void run(float* re, float* im, bool inverse) const {
        const int n = n_;
        for (int i = 0; i < n; ++i) {
            const int j = rev_[(size_t)i];
            if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        }
        const float sgn = inverse ? -1.f : 1.f;
        for (int len = 2; len <= n; len <<= 1) {
            const int half = len >> 1, step = n / len;
            for (int i = 0; i < n; i += len)
                for (int j = 0; j < half; ++j) {
                    const float wr = cos_[(size_t)(j * step)], wi = sgn * sin_[(size_t)(j * step)];
                    const int a = i + j, b = a + half;
                    const float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - xr; im[b] = im[a] - xi;
                    re[a] += xr; im[a] += xi;
                }
        }
        if (inverse) { const float s = 1.f / (float)n; for (int i = 0; i < n; ++i) { re[i] *= s; im[i] *= s; } }
    }

private:
    int n_ = 0;
    std::vector<int> rev_;
    std::vector<float> cos_, sin_;
};

// an impulse response cut for Convolver (made off the audio thread)
struct ConvolverIR {
    int block = 256;              // the head's length, and the partitions'
    int parts = 0;                // partitions of the tail
    std::vector<float> headRev;   // the first `block` taps, reversed (for the FIR's dot product)
    std::vector<float> re, im;    // parts x (block + 1) bins: each partition's spectrum
    ConvolverIR() = default;
    ConvolverIR(const float* h, size_t n, int blockSize = 256) { make(h, n, blockSize); }
    void make(const float* h, size_t n, int blockSize = 256) {
        int b = 16;
        while (b < blockSize) b <<= 1;
        block = b;
        headRev.assign((size_t)b, 0.f);
        for (int k = 0; k < b && (size_t)k < n; ++k) headRev[(size_t)(b - 1 - k)] = h[k];
        const size_t tail = n > (size_t)b ? n - (size_t)b : 0;
        parts = (int)((tail + (size_t)b - 1) / (size_t)b);
        const int bins = b + 1;
        re.assign((size_t)parts * (size_t)bins, 0.f);
        im.assign((size_t)parts * (size_t)bins, 0.f);
        FFT fft(2 * b);
        std::vector<float> xr((size_t)(2 * b)), xi((size_t)(2 * b));
        for (int p = 0; p < parts; ++p) {
            std::fill(xr.begin(), xr.end(), 0.f); std::fill(xi.begin(), xi.end(), 0.f);
            for (int k = 0; k < b; ++k) {
                const size_t at = (size_t)b + (size_t)p * (size_t)b + (size_t)k;
                if (at < n) xr[(size_t)k] = h[at];
            }
            fft.run(xr.data(), xi.data(), false);
            std::memcpy(&re[(size_t)p * bins], xr.data(), sizeof(float) * (size_t)bins);
            std::memcpy(&im[(size_t)p * bins], xi.data(), sizeof(float) * (size_t)bins);
        }
    }
    bool empty() const { return headRev.empty(); }
};

class Convolver {
public:
    // the largest IR (in partitions) and block this convolver will be given; allocates
    void prepare(int block, int maxParts) {
        int b = 16;
        while (b < block) b <<= 1;
        b_ = b;
        maxParts_ = std::max(1, maxParts);
        fft_.init(2 * b);
        hist_.assign((size_t)(2 * b), 0.f);
        in_.assign((size_t)(2 * b), 0.f);
        tail_.assign((size_t)b, 0.f);
        fdlRe_.assign((size_t)maxParts_ * (size_t)(b + 1), 0.f);
        fdlIm_.assign((size_t)maxParts_ * (size_t)(b + 1), 0.f);
        accRe_.assign((size_t)(2 * b), 0.f);
        accIm_.assign((size_t)(2 * b), 0.f);
        reset();
    }
    void reset() {
        std::fill(hist_.begin(), hist_.end(), 0.f);
        std::fill(in_.begin(), in_.end(), 0.f);
        std::fill(tail_.begin(), tail_.end(), 0.f);
        std::fill(fdlRe_.begin(), fdlRe_.end(), 0.f);
        std::fill(fdlIm_.begin(), fdlIm_.end(), 0.f);
        pos_ = 0; w_ = 0; slot_ = 0;
    }
    // the audio thread. An IR of another block size than prepare's, or longer than it allows, is
    // refused (false): prepare for the largest you'll use.
    bool setIR(const ConvolverIR* ir) {
        if (ir && (ir->block != b_ || ir->parts > maxParts_)) return false;
        ir_ = ir;
        return true;
    }
    const ConvolverIR* ir() const { return ir_; }

    void process(const float* in, float* out, int n) {
        if (!ir_ || ir_->empty()) { if (out != in) std::memset(out, 0, sizeof(float) * (size_t)n); return; }
        const int b = b_;
        const float* head = ir_->headRev.data();
        for (int t = 0; t < n; ++t) {
            const float x = in[t];
            // the head: the last b inputs, oldest first, at hist_[w_+1 .. w_+b]
            hist_[(size_t)w_] = x; hist_[(size_t)(w_ + b)] = x;
            const float* h = &hist_[(size_t)(w_ + 1)];
            float acc = 0.f;
            for (int k = 0; k < b; ++k) acc += head[k] * h[k];
            w_ = (w_ + 1) % b;
            in_[(size_t)(b + pos_)] = x;
            out[t] = acc + tail_[(size_t)pos_];
            if (++pos_ == b) { block(); pos_ = 0; }
        }
    }

private:
    int b_ = 0, maxParts_ = 0, pos_ = 0, w_ = 0, slot_ = 0;
    FFT fft_;
    const ConvolverIR* ir_ = nullptr;
    std::vector<float> hist_, in_, tail_, fdlRe_, fdlIm_, accRe_, accIm_;

    // a block of input is complete: its spectrum (with the block before) joins the delay line, and
    // the tail's output for the next block is the sum over the partitions
    void block() {
        const int b = b_, bins = b + 1, parts = ir_->parts;
        if (parts == 0) { std::memmove(in_.data(), in_.data() + b, sizeof(float) * (size_t)b); return; }
        float* xr = accRe_.data(); float* xi = accIm_.data();
        std::memcpy(xr, in_.data(), sizeof(float) * (size_t)(2 * b));
        std::memset(xi, 0, sizeof(float) * (size_t)(2 * b));
        fft_.run(xr, xi, false);
        slot_ = (slot_ + maxParts_ - 1) % maxParts_;
        std::memcpy(&fdlRe_[(size_t)slot_ * bins], xr, sizeof(float) * (size_t)bins);
        std::memcpy(&fdlIm_[(size_t)slot_ * bins], xi, sizeof(float) * (size_t)bins);
        std::memmove(in_.data(), in_.data() + b, sizeof(float) * (size_t)b);
        // Y = sum_p X[j - p] H[p]
        std::vector<float>& yr = accRe_; std::vector<float>& yi = accIm_;
        std::fill(yr.begin(), yr.begin() + bins, 0.f); std::fill(yi.begin(), yi.begin() + bins, 0.f);
        for (int p = 0; p < parts; ++p) {
            const int s = (slot_ + p) % maxParts_;
            const float* ar = &fdlRe_[(size_t)s * bins]; const float* ai = &fdlIm_[(size_t)s * bins];
            const float* hr = &ir_->re[(size_t)p * bins]; const float* hi = &ir_->im[(size_t)p * bins];
            float* r = yr.data(); float* i = yi.data();
            for (int k = 0; k < bins; ++k) {
                r[k] += ar[k] * hr[k] - ai[k] * hi[k];
                i[k] += ar[k] * hi[k] + ai[k] * hr[k];
            }
        }
        // the other half of the spectrum (a real signal's): conjugate
        for (int k = 1; k < b; ++k) { yr[(size_t)(2 * b - k)] = yr[(size_t)k]; yi[(size_t)(2 * b - k)] = -yi[(size_t)k]; }
        fft_.run(yr.data(), yi.data(), true);
        std::memcpy(tail_.data(), yr.data() + b, sizeof(float) * (size_t)b);
    }
};

} // namespace dpl
