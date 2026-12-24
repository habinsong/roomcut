/*
 * TruePeak.hpp — peak between the samples of a stereo stream (the method of
 * ITU-R BS.1770-4, Annex 2): 4x interpolation below 88.2 kHz, 2x below
 * 176.4 kHz, the samples themselves above. Kaiser-windowed sinc, 12 taps a
 * phase, within 0.25 dB up to 0.4 of the sample rate.
 *
 * Real-time safe: fixed arrays.
 */
#ifndef ROOMCUT_TRUE_PEAK_HPP
#define ROOMCUT_TRUE_PEAK_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "IntegerResampler.hpp"

namespace roomcut {

class TruePeak {
public:
    static constexpr std::size_t kTaps = 12;

    void prepare(double fs) {
        phases_ = fs < 88000.0 ? 4 : (fs < 176000.0 ? 2 : 1);
        most_ = 1.0f;
        for (std::size_t p = 1; p < phases_; ++p) {
            const double shift = static_cast<double>(p) / static_cast<double>(phases_);
            double h[kTaps], sum = 0.0, size = 0.0;
            for (std::size_t k = 0; k < kTaps; ++k) {
                const double x = static_cast<double>(k) - static_cast<double>(kTaps / 2) + shift;
                const double u = x / (0.5 * kTaps);
                h[k] = std::sin(kPi * x) / (kPi * x) * integer_resampler::besselI0(kBeta * std::sqrt(std::max(0.0, 1.0 - u * u)));
                sum += h[k];
            }
            for (std::size_t k = 0; k < kTaps; ++k) {
                taps_[p - 1][k] = static_cast<float>(h[k] / sum);
                size += std::fabs(h[k] / sum);
            }
            most_ = std::max(most_, static_cast<float>(size));
        }
        reset();
    }

    void reset() {
        for (auto& channel : past_) std::fill(std::begin(channel), std::end(channel), 0.0f);
        head_ = 0;
        loud_ = 0;
    }

    // The reading at() returns belongs to the sample pushed this many frames ago.
    std::size_t delayFrames() const { return phases_ > 1 ? kTaps / 2 : 0; }

    inline void push(float left, float right) {
        head_ = head_ == 0 ? kTaps - 1 : head_ - 1;
        past_[0][head_] = past_[0][head_ + kTaps] = left;
        past_[1][head_] = past_[1][head_ + kTaps] = right;
    }

    // The larger channel's peak between that sample and the next, both included.
    // Below `floor` only the samples are read: nothing between them can reach it.
    inline float at(float floor) {
        const float* l = past_[0] + head_; const float* r = past_[1] + head_;
        const float newest = std::max(std::fabs(l[0]), std::fabs(r[0]));
        if (phases_ == 1) return newest;
        constexpr std::size_t here = kTaps / 2;
        float peak = std::max({std::fabs(l[here]), std::fabs(r[here]), std::fabs(l[here - 1]), std::fabs(r[here - 1])});
        loud_ = newest * most_ > floor ? kTaps : (loud_ > 0 ? loud_ - 1 : 0);
        if (loud_ == 0) return peak;
        for (std::size_t p = 0; p + 1 < phases_; ++p) {
            float a = 0.0f, b = 0.0f;
            for (std::size_t k = 0; k < kTaps; ++k) a += taps_[p][k] * l[k];
            for (std::size_t k = 0; k < kTaps; ++k) b += taps_[p][k] * r[k];
            peak = std::max({peak, std::fabs(a), std::fabs(b)});
        }
        return peak;
    }

private:
    static constexpr double kPi = 3.14159265358979323846, kBeta = 4.0;

    std::size_t phases_ = 1, head_ = 0, loud_ = 0;
    float most_ = 1.0f;                       // the most the interpolation can raise a sample
    float taps_[3][kTaps] = {};
    float past_[2][2 * kTaps] = {};
};

} // namespace roomcut

#endif // ROOMCUT_TRUE_PEAK_HPP
