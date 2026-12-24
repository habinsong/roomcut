/*
 * LoudnessContour.hpp — tonal balance for playback quieter than the level the
 * music sounds right at.
 *
 *   y = x + g0 LP(31.6 Hz) + g1 LP(150 Hz) + g2 HP(11 kHz, 2nd order)
 *
 * The poles stay put and only the gains move with the volume. The gains are
 * Roomcut's own fit to the ISO 226:2003 contour differences 80 -> 80 - depth phon,
 * 20 Hz - 12.5 kHz: 0.3 dB rms, 0.9 dB worst, 0.5 dB worst below 1 kHz. Curve
 * and first-order bass shelves after Fierro, Ramo, Valimaki, "Adaptive Loudness
 * Compensation in Music Listening", SMC 2019.
 *
 * The bass gain stays under 0.6 dB per dB of depth: a woofer never moves
 * further than at the reference level. At depth 0 the input passes untouched.
 *
 * Real-time safe: fixed state.
 */
#ifndef ROOMCUT_LOUDNESS_CONTOUR_HPP
#define ROOMCUT_LOUDNESS_CONTOUR_HPP

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>

namespace roomcut {

class LoudnessContour {
public:
    static constexpr double kMaxDepthDb = 30.0;

    void prepare(double fs) {
        for (std::size_t i = 0; i < 3; ++i) {
            // The bilinear transform is exact at kExactHz.
            const double g = kPoleHz[i] / kExactHz[i] * std::tan(kPi * kExactHz[i] / fs);
            pole_[i] = g / (1.0 + g);
        }
        glide_ = 1.0 - std::exp(-1.0 / (fs * kGlideSeconds));
        reset();
    }

    void reset() {
        for (auto& channel : state_) for (double& s : channel) s = 0.0;
        arrive();
        on_ = depth_ > 0.0;
    }

    // dB below the reference level; glides there.
    void setDepth(double db) {
        db = std::isfinite(db) ? std::clamp(db, 0.0, kMaxDepthDb) : 0.0;
        if (db == depth_) return;
        depth_ = db;
        gainsAt(db, target_);
        moving_ = on_ = true;
    }
    double depth() const { return depth_; }
    bool active() const { return on_; }

    inline void processFrame(float* frame, std::size_t channels) {
        if (!on_) return;
        if (moving_) glide();
        for (std::size_t c = 0; c < std::min<std::size_t>(channels, 2); ++c) {
            double (&s)[4] = state_[c];
            const double x = frame[c];
            const double low = pass(s[0], x, pole_[0]), bass = pass(s[1], x, pole_[1]);
            const double high = x - pass(s[2], x, pole_[2]);
            const double top = high - pass(s[3], high, pole_[2]);
            frame[c] = static_cast<float>(x + gain_[0] * low + gain_[1] * bass + gain_[2] * top);
        }
    }

    // What the filter is meant to do at `hz`, dB.
    static double responseDb(double hz, double depthDb) {
        double g[3];
        gainsAt(std::clamp(depthDb, 0.0, kMaxDepthDb), g);
        const std::complex<double> s(0.0, hz);
        const std::complex<double> high = s / kPoleHz[2] / (1.0 + s / kPoleHz[2]);
        return 20.0 * std::log10(std::abs(1.0 + g[0] / (1.0 + s / kPoleHz[0]) + g[1] / (1.0 + s / kPoleHz[1]) + g[2] * high * high));
    }

private:
    static constexpr double kPi = 3.14159265358979323846;
    static constexpr double kPoleHz[3] = {31.61, 150.03, 11000.0};
    static constexpr double kExactHz[3] = {31.61, 150.03, 9500.0};
    static constexpr double kGlideSeconds = 0.04;

    static void gainsAt(double d, double (&g)[3]) {
        g[0] = d * (1.001e-2 + d * (1.334e-3 + d * 1.246e-4));
        g[1] = d * (5.198e-2 + d * (6.163e-4 - d * 4.161e-5));
        g[2] = d * (9.124e-2 - d * 6.886e-4);
    }

    static inline double pass(double& state, double x, double pole) {
        const double v = (x - state) * pole, y = v + state;
        state = y + v;
        return y;
    }

    // Two one-poles in a row: the gains start and stop without a corner.
    void glide() {
        double left = 0.0;
        for (std::size_t i = 0; i < 3; ++i) {
            lead_[i] += glide_ * (target_[i] - lead_[i]);
            gain_[i] += glide_ * (lead_[i] - gain_[i]);
            left = std::max({left, std::fabs(target_[i] - gain_[i]), std::fabs(target_[i] - lead_[i])});
        }
        if (left > 1.0e-6) return;
        if (depth_ > 0.0) arrive();
        else reset();
    }

    void arrive() {
        for (std::size_t i = 0; i < 3; ++i) lead_[i] = gain_[i] = target_[i];
        moving_ = false;
    }

    double pole_[3] = {}, gain_[3] = {}, lead_[3] = {}, target_[3] = {};
    double state_[2][4] = {};
    double depth_ = 0.0, glide_ = 1.0;
    bool on_ = false, moving_ = false;
};

} // namespace roomcut

#endif // ROOMCUT_LOUDNESS_CONTOUR_HPP
