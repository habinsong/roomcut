/*
 * LinearPhaseEQ.hpp — the static EQ bands and the high-pass as one symmetric
 * FIR filter: the magnitude of the minimum-phase bands, no phase shift.
 *
 *   length    2048 taps at 44.1-64 kHz, higher rates through a decimated branch
 *   latency   1088 frames of that rate (22.7 ms at 48 kHz, 24.7 ms at 44.1 kHz)
 *   accuracy  0.7 dB at worst over random settings, 20 Hz - 20 kHz
 *
 * Low and narrow bands ring longer than the filter and stay minimum phase
 * (covers()): of the ten, 31 and 62 Hz. So do dynamic bands. IIR for the lowest
 * bands with linear-phase FIR above follows the quasi-linear-phase equalizer of
 * DAFx20in22, paper 32.
 *
 * Uniform partitioned convolution, 64-frame blocks; left and right share one
 * complex transform. A new curve is designed in kDesignSteps slices, one a
 * block, and faded in over kFadeBlocks.
 *
 * Real-time safe after prepare().
 */
#ifndef ROOMCUT_LINEAR_PHASE_EQ_HPP
#define ROOMCUT_LINEAR_PHASE_EQ_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

#include "Biquad.hpp"
#include "ChainParams.hpp"
#include "Fft.hpp"
#include "GraphicEQ.hpp"
#include "IntegerResampler.hpp"

namespace roomcut {

class LinearPhaseEQ {
public:
    static constexpr std::size_t kTaps = 2048, kBlock = 64;
    static constexpr double kNarrowestHz = 80.0;   // frequency / Q

    static constexpr bool covers(double hz, double q) { return hz >= kNarrowestHz * std::max(q, 0.7); }
    // Whether this filter renders the band, rather than ParametricEQ.
    static bool covers(const ParametricBand& band) {
        const bool tonal = band.type == 0 || band.type == 1 || band.type == 2;
        if (!band.enabled || (band.dynamic && tonal && band.rangeDb > 0.0)) return false;
        return covers(band.freqHz, band.q);
    }
    static constexpr double kHighpassQ = 0.70710678;

    // `p` without what this filter renders.
    static void removeCovered(ChainParams& p) {
        for (std::size_t b = 0; b < GraphicEQ::kNumBands; ++b)
            if (covers(GraphicEQ::kCenters[b], GraphicEQ::kBandQ)) p.eqGainsDb[b] = 0.0;
        for (auto& band : p.parametric) if (covers(band)) band.enabled = false;
        if (covers(p.highpassHz, kHighpassQ)) p.highpassHz = 0.0;
    }

    void prepare(double fs) {
        fs_ = fs > 0.0 ? fs : 48000.0;
        factor_ = std::clamp<std::size_t>(static_cast<std::size_t>(std::lround(fs_ / 48000.0)), 1,
                                          integer_resampler::kMaxFactor);
        if (fs_ / static_cast<double>(factor_) > 64000.0 && factor_ < integer_resampler::kMaxFactor) ++factor_;
        down_.prepare(fs_, factor_, 2);
        up_.prepare(fs_, factor_, 2);
        latency_ = (kTaps / 2 + kBlock) * factor_ + (factor_ > 1 ? down_.delayFrames() + up_.delayFrames() : 0);
        late_.assign(2 * (latency_ + 1), 0.0f);
        if (!work_) work_ = std::make_unique<Work>();
        for (std::size_t k = 0; k <= kTaps; ++k) {
            const double s = std::sin(kPi * static_cast<double>(k) / static_cast<double>(2 * kTaps * factor_));
            work_->phi[k] = static_cast<float>(s * s);
        }
        for (std::size_t n = 0; n <= kTaps / 2; ++n) {
            const double x = static_cast<double>(n) / static_cast<double>(kTaps / 2);
            work_->window[n] = static_cast<float>(x < 0.5 ? 1.0 : 0.5 + 0.5 * std::cos(2.0 * kPi * (x - 0.5)));
            work_->cos[n] = static_cast<float>(std::cos(kPi * static_cast<double>(n) / static_cast<double>(kTaps)));
            work_->sin[n] = static_cast<float>(std::sin(kPi * static_cast<double>(n) / static_cast<double>(kTaps)));
        }
        running_ = designed_ = false;
        wanted_ = Curve{};
        dirty_ = true;
        step_ = 0;
        restart();
    }

    void start() {
        restart();
        running_ = true;
    }
    void stop() { running_ = false; }
    bool running() const { return running_; }
    // Everything the output needs has been heard, and there is a filter.
    bool filled() const { return running_ && designed_ && heard_ >= latency_; }
    std::size_t latencyFrames() const { return latency_; }

    void setParams(const ChainParams& p) {
        Curve curve;
        auto add = [&](BiquadType type, double hz, double db, double q) {
            Biquad section;
            section.set(type, fs_, hz, db, q);
            section.power(curve.num[curve.count], curve.den[curve.count]);
            ++curve.count;
        };
        for (std::size_t b = 0; b < GraphicEQ::kNumBands; ++b)
            if (p.eqGainsDb[b] != 0.0 && covers(GraphicEQ::kCenters[b], GraphicEQ::kBandQ)) add(BiquadType::Bell, GraphicEQ::kCenters[b], p.eqGainsDb[b], GraphicEQ::kBandQ);
        for (const auto& band : p.parametric)
            if (covers(band)) add(parametricBiquadType(band.type), band.freqHz, band.gainDb, band.q);
        if (covers(p.highpassHz, kHighpassQ)) add(BiquadType::HighPass, p.highpassHz, 0.0, kHighpassQ);
        if (curve == wanted_) return;
        wanted_ = curve;
        dirty_ = true;
    }

    // A curve that has not reached the output yet.
    bool busy() const { return dirty_ || step_ != 0; }
    // Once for each new curve, as it starts to be heard.
    bool arrived() {
        const bool value = arrived_;
        arrived_ = false;
        return value;
    }
    // The whole design at once; not on the render thread.
    void finishDesign() {
        while (busy()) design();
        fade_ = 0;
        arrived_ = false;
    }

    // In place. `late` is the input at the time of the output.
    inline void process(float* frame, float* late) {
        late_[2 * lateAt_] = frame[0];
        late_[2 * lateAt_ + 1] = frame[1];
        lateAt_ = lateAt_ < latency_ ? lateAt_ + 1 : 0;
        late[0] = late_[2 * lateAt_];
        late[1] = late_[2 * lateAt_ + 1];
        if (heard_ < latency_) ++heard_;

        if (factor_ == 1) {
            step(frame[0], frame[1], frame[0], frame[1]);
            return;
        }
        const float* in[2] = {&frame[0], &frame[1]};
        float low[2];
        if (down_.push(in, low)) {
            step(low[0], low[1], low[0], low[1]);
            const float* read[2] = {&low[0], &low[1]};
            float* write[2] = {high_[0], high_[1]};
            up_.process(read, write, 1);
            phase_ = 0;
        }
        frame[0] = high_[0][phase_] + top_ * late[0];
        frame[1] = high_[1][phase_] + top_ * late[1];
        ++phase_;
    }

private:
    static constexpr double kPi = 3.14159265358979323846;
    static constexpr std::size_t kFft = 2 * kBlock, kParts = kTaps / kBlock;
    static constexpr std::size_t kDesignSteps = 6, kFadeBlocks = 8;
    static constexpr std::size_t kMaxSections = GraphicEQ::kNumBands + ParametricEQ::kNumBands + 1;

    // |H|^2 of each section as a ratio of quadratics in sin^2(w/2).
    struct Curve {
        float num[kMaxSections][3] = {}, den[kMaxSections][3] = {};
        std::size_t count = 0;
        bool operator==(const Curve& o) const {
            return count == o.count && std::equal(&num[0][0], &num[0][0] + 3 * count, &o.num[0][0])
                && std::equal(&den[0][0], &den[0][0] + 3 * count, &o.den[0][0]);
        }
    };
    struct Spectrum { float re[kParts][kFft], im[kParts][kFft]; };
    struct Work {
        Spectrum past{}, filter[2]{};
        float phi[kTaps + 1]{}, gain[kTaps + 1]{};
        float window[kTaps / 2 + 1]{}, cos[kTaps / 2 + 1]{}, sin[kTaps / 2 + 1]{};
        float re[kTaps]{}, im[kTaps]{}, taps[kTaps]{};
        Fft<kTaps> large;
        Fft<kFft> small;
    };

    void restart() {
        std::fill(late_.begin(), late_.end(), 0.0f);
        lateAt_ = heard_ = at_ = head_ = phase_ = fade_ = 0;
        std::fill(&work_->past.re[0][0], &work_->past.re[0][0] + kParts * kFft, 0.0f);
        std::fill(&work_->past.im[0][0], &work_->past.im[0][0] + kParts * kFft, 0.0f);
        for (std::size_t c = 0; c < 2; ++c) {
            std::fill(std::begin(in_[c]), std::end(in_[c]), 0.0f);
            std::fill(std::begin(out_[c]), std::end(out_[c]), 0.0f);
            std::fill(std::begin(high_[c]), std::end(high_[c]), 0.0f);
        }
        down_.reset();
        up_.reset();
        top_ = goalTop_[current_];
        arrived_ = false;
    }

    inline void step(float l, float r, float& outL, float& outR) {
        in_[0][kBlock + at_] = l;
        in_[1][kBlock + at_] = r;
        outL = out_[0][at_];
        outR = out_[1][at_];
        if (factor_ > 1) top_ = topFrom_ + topStep_ * static_cast<float>(at_ + 1);
        if (++at_ < kBlock) return;
        at_ = 0;
        block();
    }

    void block() {
        Work& w = *work_;
        head_ = head_ == 0 ? kParts - 1 : head_ - 1;
        float *re = w.past.re[head_], *im = w.past.im[head_];
        std::copy_n(in_[0], kFft, re);
        std::copy_n(in_[1], kFft, im);
        for (auto& channel : in_) std::copy_n(channel + kBlock, kBlock, channel);
        w.small.forward(re, im);

        if (busy()) design();
        topFrom_ = goalTop_[current_];
        topStep_ = 0.0f;
        if (!designed_) return;
        convolve(w.filter[current_], out_);
        if (fade_ == 0) return;
        float old[2][kBlock];
        convolve(w.filter[1 - current_], old);
        const float from = static_cast<float>(kFadeBlocks - fade_) / kFadeBlocks, slope = 1.0f / (kFadeBlocks * kBlock);
        for (std::size_t c = 0; c < 2; ++c)
            for (std::size_t n = 0; n < kBlock; ++n)
                out_[c][n] = old[c][n] + (from + slope * static_cast<float>(n + 1)) * (out_[c][n] - old[c][n]);
        const float change = goalTop_[current_] - goalTop_[1 - current_];
        topFrom_ = goalTop_[1 - current_] + from * change;
        topStep_ = slope * change;
        --fade_;
    }

    void convolve(const Spectrum& filter, float (&out)[2][kBlock]) {
        Work& w = *work_;
        float re[kFft] = {}, im[kFft] = {};
        for (std::size_t p = 0; p < kParts; ++p) {
            const std::size_t slot = head_ + p < kParts ? head_ + p : head_ + p - kParts;
            const float* __restrict xr = w.past.re[slot]; const float* __restrict xi = w.past.im[slot];
            const float* __restrict hr = filter.re[p]; const float* __restrict hi = filter.im[p];
            for (std::size_t k = 0; k < kFft; ++k) {
                re[k] += xr[k] * hr[k] - xi[k] * hi[k];
                im[k] += xr[k] * hi[k] + xi[k] * hr[k];
            }
        }
        w.small.forward(im, re);   // the inverse; the scale is in the filter
        std::copy_n(re + kBlock, kBlock, out[0]);
        std::copy_n(im + kBlock, kBlock, out[1]);
    }

    void design() {
        Work& w = *work_;
        if (step_ == 0) {
            if (fade_ > 0) return;
            curve_ = wanted_;
            dirty_ = false;
        }
        const std::size_t next = designed_ ? 1 - current_ : current_;
        switch (step_++) {
            case 0: magnitude(0, kTaps / 2); return;
            case 1: magnitude(kTaps / 2, kTaps + 1); return;
            case 2:
                // The even spectrum as a real sequence, two values to a complex one.
                for (std::size_t m = 0; m < kTaps; ++m) {
                    w.re[m] = w.gain[2 * m <= kTaps ? 2 * m : 2 * kTaps - 2 * m];
                    w.im[m] = w.gain[2 * m + 1 <= kTaps ? 2 * m + 1 : 2 * kTaps - 2 * m - 1];
                }
                w.large.forward(w.re, w.im);
                return;
            case 3: {
                const float scale = 0.5f / static_cast<float>(2 * kTaps);
                for (std::size_t n = 0; n <= kTaps / 2; ++n) {
                    const std::size_t m = n == 0 ? 0 : kTaps - n;
                    const float h = scale * w.window[n] * (w.re[n] + w.re[m] + w.cos[n] * (w.im[n] + w.im[m]) - w.sin[n] * (w.re[n] - w.re[m]));
                    w.taps[kTaps / 2 - n] = h;
                    if (n < kTaps / 2) w.taps[kTaps / 2 + n] = h;
                }
                // Above the branch's band the filter holds its last value.
                goalTop_[next] = factor_ > 1 ? w.gain[static_cast<std::size_t>(0.9 * kTaps)] : 0.0f;
                w.taps[kTaps / 2] -= goalTop_[next];
                return;
            }
            case 4: transform(w.filter[next], 0, kParts / 2); return;
            default: transform(w.filter[next], kParts / 2, kParts);
        }
        static_assert(kDesignSteps == 6);
        step_ = 0;
        if (designed_) fade_ = kFadeBlocks;
        current_ = next;
        designed_ = arrived_ = true;
    }

    void magnitude(std::size_t from, std::size_t to) {
        Work& w = *work_;
        std::fill(w.gain + from, w.gain + to, 1.0f);
        for (std::size_t s = 0; s < curve_.count; ++s) {
            const float *n = curve_.num[s], *d = curve_.den[s];
            for (std::size_t k = from; k < to; ++k) {
                const float x = w.phi[k];
                w.gain[k] *= (n[0] + x * (n[1] + x * n[2])) / (d[0] + x * (d[1] + x * d[2]));
            }
        }
        for (std::size_t k = from; k < to; ++k) w.gain[k] = std::sqrt(std::max(w.gain[k], 0.0f));
    }

    void transform(Spectrum& filter, std::size_t from, std::size_t to) {
        for (std::size_t p = from; p < to; ++p) {
            std::fill_n(filter.re[p], kFft, 0.0f);
            std::fill_n(filter.im[p], kFft, 0.0f);
            for (std::size_t n = 0; n < kBlock; ++n) filter.re[p][n] = work_->taps[p * kBlock + n] / static_cast<float>(kFft);
            work_->small.forward(filter.re[p], filter.im[p]);
        }
    }

    double fs_ = 48000.0;
    std::size_t factor_ = 1, latency_ = 0, lateAt_ = 0, heard_ = 0;
    std::vector<float> late_;
    std::unique_ptr<Work> work_;
    IntegerDecimator down_;
    IntegerInterpolator up_;
    float in_[2][kFft] = {}, out_[2][kBlock] = {}, high_[2][integer_resampler::kMaxFactor] = {};
    std::size_t at_ = 0, head_ = 0, phase_ = 0;
    Curve wanted_, curve_;
    std::size_t step_ = 0, fade_ = 0, current_ = 0;
    float goalTop_[2] = {}, top_ = 0.0f, topFrom_ = 0.0f, topStep_ = 0.0f;
    bool dirty_ = true, designed_ = false, running_ = false, arrived_ = false;
};

} // namespace roomcut

#endif // ROOMCUT_LINEAR_PHASE_EQ_HPP
