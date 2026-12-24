/*
 * TransauralFilter.hpp — sum/difference crosstalk filters for a speaker pair.
 *
 * Minimum phase, peaking sections only. Fitted over three head sizes and head
 * positions up to 4 cm off axis (scripts/speaker-stage/fit-filters.py), half
 * angles 8-40 degrees, interpolated between table rows.
 *
 *   Panned   hard-panned source: interaural phase and level of 90 degrees,
 *            near-ear spectrum within about 2 dB
 *   Diffuse  uncorrelated pair stays uncorrelated at the ears
 *
 * Centred sound does not go through here (SpeakerStage).
 * Real-time safe: no allocation, no locks.
 */
#ifndef ROOMCUT_TRANSAURAL_FILTER_HPP
#define ROOMCUT_TRANSAURAL_FILTER_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "TransauralTable.hpp"

namespace roomcut {

class TransauralFilter {
public:
    enum class Kind { Panned, Diffuse };
    explicit TransauralFilter(Kind kind) : kind_(kind) {}

    static constexpr std::size_t kRowCount = sizeof(transaural::kRows) / sizeof(transaural::kRows[0]);
    static constexpr double kMinHalfAngle = transaural::kRows[0].halfAngle;
    static constexpr double kMaxHalfAngle = transaural::kRows[kRowCount - 1].halfAngle;
    static constexpr double kDefaultHalfAngle = 22.0;

    void prepare(double fs) {
        fs_ = fs > 0.0 ? fs : 48000.0;
        glideA_ = 1.0 - std::exp(-static_cast<double>(kGlideFrames) / (fs_ * 0.040));
        halfAngle_ = target_;
        design();
        reset();
    }

    // Half the angle between the two speakers, seen from the listener.
    void setHalfAngle(double degrees) {
        target_ = std::clamp(std::isfinite(degrees) ? degrees : kDefaultHalfAngle, kMinHalfAngle, kMaxHalfAngle);
    }
    double halfAngle() const { return target_; }

    void reset() {
        for (auto& stage : stage_) stage.s1 = stage.s2 = Pair{0.0, 0.0};
        if (halfAngle_ != target_) {
            halfAngle_ = target_;
            design();
        }
        glideAt_ = 0;
    }

    inline void process(double& left, double& right) {
        if (halfAngle_ != target_ && ++glideAt_ >= kGlideFrames) {
            glideAt_ = 0;
            halfAngle_ += glideA_ * (target_ - halfAngle_);
            if (std::fabs(target_ - halfAngle_) < 0.01) halfAngle_ = target_;
            design();
        }
        Pair x = {0.5 * (left - right), 0.5 * (left + right)};   // side, mid
        for (auto& stage : stage_) {
            const Pair y = stage.b0 * x + stage.s1;
            stage.s1 = stage.b1 * x - stage.a1 * y + stage.s2;
            stage.s2 = stage.b2 * x - stage.a2 * y;
            x = y;
        }
        left = x[1] + x[0];
        right = x[1] - x[0];
    }

private:
    // Coefficients move while the angle glides, a small step every kGlideFrames.
    static constexpr std::size_t kGlideFrames = 64;

    // One section of the difference signal (0) beside one of the sum (1).
    typedef double Pair __attribute__((vector_size(16)));
    struct Stage {
        Pair b0 = {1.0, 1.0}, b1 = {0.0, 0.0}, b2 = {0.0, 0.0}, a1 = {0.0, 0.0}, a2 = {0.0, 0.0}, s1 = {0.0, 0.0}, s2 = {0.0, 0.0};
        void peak(std::size_t c, double fs, const transaural::Section& p) {
            const double hz = std::min(std::exp2(p.log2Hz), 0.45 * fs);
            const double amp = std::pow(10.0, p.db / 40.0), w = 2.0 * 3.14159265358979323846 * hz / fs;
            const double alpha = std::sin(w) / (2.0 * std::exp2(p.log2Q)), cosine = std::cos(w);
            const double a0 = 1.0 / (1.0 + alpha / amp);
            b0[c] = (1.0 + alpha * amp) * a0;
            b1[c] = a1[c] = -2.0 * cosine * a0;
            b2[c] = (1.0 - alpha * amp) * a0;
            a2[c] = (1.0 - alpha / amp) * a0;
        }
    };

    void design() {
        std::size_t row = 0;
        while (row + 2 < kRowCount && halfAngle_ > transaural::kRows[row + 1].halfAngle) ++row;
        const auto& from = transaural::kRows[row];
        const auto& to = transaural::kRows[row + 1];
        const auto& a = kind_ == Kind::Panned ? from.panned : from.diffuse;
        const auto& b = kind_ == Kind::Panned ? to.panned : to.diffuse;
        const double t = std::clamp((halfAngle_ - from.halfAngle) / (to.halfAngle - from.halfAngle), 0.0, 1.0);
        auto between = [t](const transaural::Section& x, const transaural::Section& y) {
            return transaural::Section{x.log2Hz + t * (y.log2Hz - x.log2Hz), x.db + t * (y.db - x.db),
                                       x.log2Q + t * (y.log2Q - x.log2Q)};
        };
        for (std::size_t i = 0; i < transaural::kSideSections; ++i) stage_[i].peak(0, fs_, between(a.side[i], b.side[i]));
        for (std::size_t i = 0; i < transaural::kMidSections; ++i) stage_[i].peak(1, fs_, between(a.mid[i], b.mid[i]));
    }

    Kind kind_;
    double fs_ = 48000.0;
    double target_ = kDefaultHalfAngle, halfAngle_ = kDefaultHalfAngle, glideA_ = 0.03;
    std::size_t glideAt_ = 0;
    static_assert(transaural::kSideSections >= transaural::kMidSections);
    Stage stage_[transaural::kSideSections]{};      // the sum passes the last ones untouched
};

} // namespace roomcut

#endif // ROOMCUT_TRANSAURAL_FILTER_HPP
