/*
 * Limiter.hpp — look-ahead brickwall limiter (docs/04-dsp.md), the final, always
 * -on safety stage of the chain. It cannot be disabled (only its ceiling moves)
 * — this backs the "sound is safe" guarantee in DEVELOPMENT_PLAN.md priority #1.
 *
 *   detect   samples against the ceiling; peaks between samples (TruePeak)
 *            against the ceiling or the source's own, whichever is higher, so
 *            an unprocessed master passes untouched
 *   hold     the deepest gain over the look-ahead plus kHoldSeconds
 *   release  exponential
 *   smooth   three running means as long as the look-ahead: the gain is all the
 *            way down when the peak leaves the delay, without a corner
 *
 * One gain for all channels. At unity the output is the delayed input, bit for
 * bit. Real-time safe after prepare(): no allocation, no locks, no logging.
 */
#ifndef ROOMCUT_LIMITER_HPP
#define ROOMCUT_LIMITER_HPP

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "TruePeak.hpp"

namespace roomcut {

class Limiter {
public:
    static constexpr std::size_t kMaxChannels = 8;

    // fs: sample rate. lookaheadMs: delay window. ceilingDb: brickwall ceiling
    // (default -1 dB). releaseMs: how fast gain recovers after a peak passes.
    void prepare(double fs, double lookaheadMs = 2.0, double ceilingDb = -1.0,
                 double releaseMs = 100.0, std::size_t channels = 2) {
        fs_ = fs;
        channels_ = std::min(channels, kMaxChannels);
        lookahead_ = std::max<std::size_t>(kLeastLookahead, (std::size_t)std::lround(lookaheadMs * 0.001 * fs));
        setCeilingDb(ceilingDb);
        setReleaseMs(releaseMs);
        output_.prepare(fs);
        source_.prepare(fs);
        sourceA_ = 1.0 - std::exp(-1.0 / (fs * kSourceSeconds));

        // The running means together span span_ frames, what is left of the
        // look-ahead after the detector's own delay.
        span_ = lookahead_ - output_.delayFrames() + 1;
        const std::size_t third = (span_ + 2) / 3;
        length_[0] = third;
        length_[1] = third;
        length_[2] = span_ + 2 - 2 * third;
        for (std::size_t i = 0; i < 3; ++i) mean_[i].assign(length_[i], 1.0);
        window_ = span_ + (std::size_t)std::lround(kHoldSeconds * fs);

        for (auto& line : delay_) line.assign(lookahead_ + 1, 0.0f);
        // Monotonic-deque storage for the O(1) windowed max (see processFrame):
        // at most `window_` live entries plus one mid-push.
        maxVal_.assign(window_ + 1, 0.0f);
        maxIdx_.assign(window_ + 1, 0);
        reset();
    }

    void setCeilingDb(double ceilingDb) {
        ceilingDb_ = ceilingDb;
        ceilingLin_ = std::pow(10.0, ceilingDb / 20.0);
        ceiling_ = (float)ceilingLin_;
        perCeiling_ = (float)(1.0 / ceilingLin_);
    }

    double ceilingDb() const { return ceilingDb_; }

    // Update the envelope without reallocating or clearing the look-ahead.
    void setReleaseMs(double releaseMs) {
        releaseCoeff_ = std::exp(-1.0 / std::max(1.0, releaseMs * 0.001 * fs_));
    }

    // Current gain reduction in dB (>= 0). For the UI clipping indicator.
    double gainReductionDb() const {
        return gain_ < 1.0 ? -20.0 * std::log10(gain_) : 0.0;
    }

    // Frames of deliberate delay: the look-ahead window the gain rides.
    std::size_t lookaheadFrames() const { return lookahead_; }

    void reset() {
        for (auto& d : delay_) std::fill(d.begin(), d.end(), 0.0f);
        std::fill(maxVal_.begin(), maxVal_.end(), 0.0f);
        std::fill(maxIdx_.begin(), maxIdx_.end(), 0);
        maxHead_ = maxTail_ = maxCount_ = 0;
        writePos_ = 0;
        pos_ = 0;
        output_.reset();
        source_.reset();
        same_ = 0;
        sourcePeak_ = 1.0;
        envelope_ = gain_ = minGain_ = 1.0;
        rest();
    }

    // Process one interleaved frame in place (channels_ samples at `frame`).
    // `source`: the same frame before processing, when there is one.
    inline void processFrame(float* frame, const float* source = nullptr) {
        // 1. This frame's demand: how far over the ceiling it is, linear.
        const std::size_t readPos = writePos_ + 1 < delay_[0].size() ? writePos_ + 1 : 0;   // oldest
        float framePeak = 0.0f;
        for (std::size_t c = 0; c < channels_; ++c) {
            delay_[c][writePos_] = frame[c];
            framePeak = std::max(framePeak, std::fabs(frame[c]));
        }
        const float demand = std::max(framePeak * perCeiling_, between(frame, source));

        // 2. Windowed max of the demand, in O(1) amortized via a monotonic
        //    (decreasing) deque. Only what is over the ceiling goes in.
        const std::size_t cap = maxVal_.size();
        if (demand > 1.0f) {
            while (maxCount_ > 0) {
                const std::size_t back = maxTail_ > 0 ? maxTail_ - 1 : cap - 1;
                if (maxVal_[back] <= demand) { maxTail_ = back; --maxCount_; }
                else break;
            }
            maxVal_[maxTail_] = demand;
            maxIdx_[maxTail_] = pos_;
            maxTail_ = maxTail_ + 1 < cap ? maxTail_ + 1 : 0;
            ++maxCount_;
        }
        while (maxCount_ > 0 && maxIdx_[maxHead_] + window_ <= pos_) {
            maxHead_ = maxHead_ + 1 < cap ? maxHead_ + 1 : 0;
            --maxCount_;
        }

        // 3. Down at once, back up slowly, then smoothed over the look-ahead.
        const double target = maxCount_ > 0 ? 1.0 / (double)maxVal_[maxHead_] : 1.0;
        if (target <= envelope_) envelope_ = target;
        else envelope_ = target + (envelope_ - target) * releaseCoeff_;
        if (envelope_ > kUnity) envelope_ = 1.0;
        if (envelope_ < 1.0) resting_ = 0;
        else if (resting_ <= span_ && ++resting_ > span_) rest();

        // 4. Emit the delayed samples.
        if (resting_ > span_) {
            for (std::size_t c = 0; c < channels_; ++c)
                frame[c] = std::clamp(delay_[c][readPos], -ceiling_, ceiling_);
        } else {
            double value = envelope_;
            for (std::size_t i = 0; i < 3; ++i) {
                double& oldest = mean_[i][at_[i]];
                sum_[i] += value - oldest;
                oldest = value;
                at_[i] = at_[i] + 1 < length_[i] ? at_[i] + 1 : 0;
                value = sum_[i] * perLength_[i];
            }
            gain_ = std::min(value, 1.0);
            minGain_ = std::min(minGain_, gain_);
            // The clamp only ever meets rounding.
            for (std::size_t c = 0; c < channels_; ++c)
                frame[c] = std::clamp((float)((double)delay_[c][readPos] * gain_), -ceiling_, ceiling_);
        }

        writePos_ = readPos;
        ++pos_;
    }

    // Convenience: process an interleaved buffer in place.
    void processInterleaved(float* buf, std::size_t frames) {
        for (std::size_t f = 0; f < frames; ++f) {
            processFrame(&buf[f * channels_]);
        }
    }

    double maxGainReductionDb() const {
        return minGain_ < 1.0 ? -20.0 * std::log10(minGain_) : 0.0;
    }

private:
    // A tone of 40 Hz and up peaks at least this often, so it is held at one
    // gain instead of being reshaped twice a cycle.
    static constexpr double kHoldSeconds = 0.0125;
    // How long a peak of the source vouches for one of the output.
    static constexpr double kSourceSeconds = 3.0;
    static constexpr double kUnity = 1.0 - 1.0e-7;
    static constexpr std::size_t kLeastLookahead = TruePeak::kTaps;

    // The demand of a peak between samples, delayFrames() late.
    inline float between(const float* frame, const float* source) {
        const std::size_t other = channels_ > 1 ? 1 : 0;
        output_.push(frame[0], frame[other]);
        if (source) {
            source_.push(source[0], source[other]);
            const bool same = frame[0] == source[0] && frame[other] == source[other];
            same_ = same ? std::min<std::size_t>(same_ + 1, TruePeak::kTaps) : 0;
            if (same_ == TruePeak::kTaps) return 0.0f;      // the source's own peaks
            sourcePeak_ += sourceA_ * (1.0 - sourcePeak_);
            sourcePeak_ = std::max(sourcePeak_, (double)source_.at(1.0f));
        }
        const float allowed = std::max(ceiling_, source ? (float)sourcePeak_ : 0.0f);
        return output_.at(allowed) / allowed;
    }

    // The gain has been 1 throughout the running means: start them exactly there.
    void rest() {
        for (std::size_t i = 0; i < 3; ++i) {
            std::fill(mean_[i].begin(), mean_[i].end(), 1.0);
            sum_[i] = (double)length_[i];
            perLength_[i] = 1.0 / (double)length_[i];
            at_[i] = 0;
        }
        gain_ = 1.0;
        resting_ = span_ + 1;
    }

    double fs_ = 48000.0;
    std::size_t channels_ = 2;
    std::size_t lookahead_ = 96;

    double ceilingDb_ = -1.0;
    double ceilingLin_ = std::pow(10.0, -1.0 / 20.0);
    float ceiling_ = (float)std::pow(10.0, -1.0 / 20.0), perCeiling_ = (float)std::pow(10.0, 1.0 / 20.0);

    double releaseCoeff_ = 0.0;
    double envelope_ = 1.0, gain_ = 1.0;
    double minGain_ = 1.0;

    TruePeak output_{}, source_{};
    std::size_t same_ = 0;
    double sourcePeak_ = 1.0, sourceA_ = 0.0;

    std::array<std::vector<float>, kMaxChannels> delay_{};
    std::size_t writePos_ = 0;

    std::vector<double> mean_[3]{std::vector<double>(1), std::vector<double>(1), std::vector<double>(1)};
    std::size_t length_[3] = {1, 1, 1}, at_[3] = {};
    double sum_[3] = {1.0, 1.0, 1.0}, perLength_[3] = {1.0, 1.0, 1.0};
    std::size_t span_ = 1, resting_ = 2;

    // Monotonic (decreasing) deque over the hold window. maxVal_/maxIdx_ are a
    // ring of [maxHead_, maxTail_); each entry's absolute frame index gates
    // expiry.
    std::vector<float>    maxVal_{};
    std::vector<uint64_t> maxIdx_{};
    std::size_t window_ = 1;
    std::size_t maxHead_ = 0, maxTail_ = 0, maxCount_ = 0;
    std::uint64_t pos_ = 0;        // absolute frame counter for window expiry
};

} // namespace roomcut

#endif // ROOMCUT_LIMITER_HPP
