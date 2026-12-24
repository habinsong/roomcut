/*
 * Biquad.hpp — second-order IIR filter, the building block for all Roomcut EQ
 * and filtering (docs/04-dsp.md).
 *
 * - The curves are the analog ones of the RBJ "Audio EQ Cookbook". Bells,
 *   shelves and passes are matched to them: poles by impulse invariance, zeros
 *   so that the magnitude is right at 0 Hz, at the band's frequency and at
 *   Nyquist (the approach of M. Vicanek, "Matched Second Order Digital
 *   Filters", 2016). The cookbook's own bilinear transform squeezes everything
 *   below Nyquist: at 44.1 kHz a +12 dB bell at 16 kHz was up to 7.4 dB off its
 *   analog curve, and is now within 1.2 dB. Notch and band-pass stay bilinear.
 * - Direct Form II transposed (better float numerical behavior than DF1/DF2).
 * - Per-channel state; coefficients recomputed only on setX(), never per-sample.
 * - Real-time safe: process() does no allocation, no locks, no logging.
 *
 * Header-first (RoomcutCore is header-only per CMakeLists) so it unit-tests off
 * the audio thread.
 */
#ifndef ROOMCUT_BIQUAD_HPP
#define ROOMCUT_BIQUAD_HPP

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace roomcut {

enum class BiquadType {
    Bell,       // peaking
    LowShelf,
    HighShelf,
    HighPass,
    LowPass,
    Notch,
    BandPass    // 0 dB peak gain; detector-only, not offered as a user band type
};

// Up to this many channels of independent filter state. MVP is stereo (2).
inline constexpr std::size_t kBiquadMaxChannels = 8;

class Biquad {
public:
    Biquad() { setIdentity(); }

    // Configure as a filter of `type` at `freq` Hz with `gainDb` (used by
    // bell/shelf; ignored by pass/notch) and quality `q`, for sample rate `fs`.
    // Recomputes coefficients; leaves per-channel state intact (call reset() to
    // clear history if you need a clean start).
    void set(BiquadType type, double fs, double freq, double gainDb, double q) {
        // Guard against degenerate inputs that would blow up the math.
        if (fs <= 0.0 || freq <= 0.0 || q <= 0.0) { setIdentity(); return; }
        // Keep the normalized frequency inside (0, pi), and far enough from pi
        // for the match there to mean something.
        const double w0 = std::min(2.0 * M_PI * (freq / fs), M_PI * 0.95);
        const double amplitude = std::pow(10.0, gainDb / 40.0);
        switch (type) {
            case BiquadType::Bell:      matchBell(w0, amplitude, q); return;
            case BiquadType::LowShelf:  matchLowShelf(w0, amplitude, q); return;
            case BiquadType::HighShelf: matchHighShelf(w0, amplitude, q); return;
            case BiquadType::HighPass:  matchHighPass(w0, q); return;
            case BiquadType::LowPass:   matchLowPass(w0, q); return;
            case BiquadType::Notch:
            case BiquadType::BandPass:  break;
        }
        const double cosw0 = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * q);
        const double a0 = 1 + alpha, a1 = -2 * cosw0, a2 = 1 - alpha;
        // The band-pass has a constant 0 dB peak gain, so a detector reads the
        // band's own level rather than a level scaled by Q.
        const bool notch = type == BiquadType::Notch;
        const double b0 = notch ? 1.0 : alpha, b1 = notch ? -2 * cosw0 : 0.0, b2 = notch ? 1.0 : -alpha;
        // Normalize by a0 and store.
        setCoefficients(b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0);
    }

    // Normalized coefficients (a0 = 1), for specified weighting filters.
    void setCoefficients(double b0, double b1, double b2, double a1, double a2) {
        b0_ = b0; b1_ = b1; b2_ = b2; a1_ = a1; a2_ = a2;
    }

    // Unity (pass-through) filter.
    void setIdentity() {
        b0_ = 1.0; b1_ = 0.0; b2_ = 0.0; a1_ = 0.0; a2_ = 0.0;
    }

    // Clear per-channel history (e.g. on format change / preset crossfade start).
    void reset() {
        s1_.fill(0.0);
        s2_.fill(0.0);
    }

    // Process one sample for `channel`. Direct Form II transposed:
    //   y    = b0*x + s1
    //   s1   = b1*x - a1*y + s2
    //   s2   = b2*x - a2*y
    inline float processSample(float x, std::size_t channel) { return static_cast<float>(run(x, channel)); }
    inline double run(double x, std::size_t channel) {
        const double y = b0_ * x + s1_[channel];
        s1_[channel] = b1_ * x - a1_ * y + s2_[channel];
        s2_[channel] = b2_ * x - a2_ * y;
        return y;
    }
    // Channels 0 and 1 at once.
    inline void runPair(double (&x)[2]) {
        Pair in, s1, s2;
        std::memcpy(&in, x, sizeof in);
        std::memcpy(&s1, s1_.data(), sizeof s1);
        std::memcpy(&s2, s2_.data(), sizeof s2);
        const Pair y = b0_ * in + s1;
        s1 = b1_ * in - a1_ * y + s2;
        s2 = b2_ * in - a2_ * y;
        std::memcpy(s1_.data(), &s1, sizeof s1);
        std::memcpy(s2_.data(), &s2, sizeof s2);
        std::memcpy(x, &y, sizeof y);
    }

    // Complex magnitude response |H(e^{jw})| at normalized frequency `freqHz`
    // for sample rate `fs`. For tests/analysis — not on the audio path.
    double magnitudeAt(double freqHz, double fs) const {
        const double w = 2.0 * M_PI * (freqHz / fs);
        const double cw = std::cos(w), sw = std::sin(w);
        const double cw2 = std::cos(2 * w), sw2 = std::sin(2 * w);
        // Numerator b0 + b1 e^-jw + b2 e^-2jw
        const double numRe = b0_ + b1_ * cw + b2_ * cw2;
        const double numIm = -(b1_ * sw + b2_ * sw2);
        // Denominator 1 + a1 e^-jw + a2 e^-2jw
        const double denRe = 1.0 + a1_ * cw + a2_ * cw2;
        const double denIm = -(a1_ * sw + a2_ * sw2);
        const double num = std::sqrt(numRe * numRe + numIm * numIm);
        const double den = std::sqrt(denRe * denRe + denIm * denIm);
        return den > 0.0 ? num / den : 0.0;
    }

    // |H|^2 = (n0 + x (n1 + x n2)) / (d0 + x (d1 + x d2)), x = sin^2(w/2), d0 = 1.
    void power(float (&n)[3], float (&d)[3]) const {
        auto terms = [](double c0, double c1, double c2, double (&out)[3]) {
            const double zero = c0 + c1 + c2, nyquist = c0 - c1 + c2;
            out[0] = zero * zero;
            out[1] = nyquist * nyquist - zero * zero - 16.0 * c0 * c2;
            out[2] = 16.0 * c0 * c2;
        };
        double num[3], den[3];
        terms(b0_, b1_, b2_, num);
        terms(1.0, a1_, a2_, den);
        for (int i = 0; i < 3; ++i) {
            n[i] = static_cast<float>(num[i] / den[0]);
            d[i] = static_cast<float>(den[i] / den[0]);
        }
    }

    double magnitudeDbAt(double freqHz, double fs) const {
        const double m = magnitudeAt(freqHz, fs);
        return 20.0 * std::log10(m > 1e-12 ? m : 1e-12);
    }

private:
    typedef double Pair __attribute__((vector_size(16)));

    // The denominator with the poles of 1/(s^2 + 2*zeta*s + 1) at `w`, and its
    // squared magnitude at 0 Hz, at Nyquist and at the match frequency `w0`.
    // Each comes from the distances to the poles: at a low band and a high rate
    // the coefficients agree to eight digits, and what matters is in the rest.
    struct Poles {
        double a1, a2, atZero, atNyquist, atMatch;
        Poles(double w, double zeta, double w0) {
            auto squared = [](double x) { return x * x; };
            double r1, r2, turn = 0.0;   // radii, and the angle of a complex pair
            if (zeta <= 1.0) {
                r1 = r2 = std::exp(-zeta * w);
                turn = std::sqrt(1.0 - zeta * zeta) * w;
            } else {
                const double s = std::sqrt(zeta * zeta - 1.0);
                r1 = std::exp(-(zeta - s) * w);
                r2 = std::exp(-(zeta + s) * w);
            }
            auto distance = [&](double r, double angle) { return squared(1.0 - r) + 4.0 * r * squared(std::sin(0.5 * angle)); };
            a1 = -(r1 + r2) * std::cos(turn);
            a2 = r1 * r2;
            atZero = distance(r1, turn) * distance(r2, turn);
            atNyquist = squared(1.0 - a1 + a2);
            atMatch = distance(r1, w0 - turn) * distance(r2, w0 + turn);
        }
    };

    // Zeros for squared gains `zero`, `mid` and `nyquist` at 0 Hz, w0 and
    // Nyquist. `inverted` returns the reciprocal filter, which is how a cut
    // becomes the exact mirror of a boost.
    void match(const Poles& poles, double w0, double zero, double mid, double nyquist, bool inverted) {
        const double p = std::sin(0.5 * w0) * std::sin(0.5 * w0);
        const double n0 = zero * poles.atZero, n1 = nyquist * poles.atNyquist;
        const double n2 = (mid * poles.atMatch - n0 * (1.0 - p) - n1 * p) / (4.0 * p * (1.0 - p));
        const double r0 = std::sqrt(n0), r1 = std::sqrt(n1), w = 0.5 * (r0 + r1);
        const double b0 = 0.5 * (w + std::sqrt(std::max(w * w + n2, 0.0)));
        const double b1 = 0.5 * (r0 - r1), b2 = -n2 / (4.0 * b0);
        if (inverted) setCoefficients(1.0 / b0, poles.a1 / b0, poles.a2 / b0, b1 / b0, b2 / b0);
        else setCoefficients(b0, b1, b2, poles.a1, poles.a2);
    }

    void matchBell(double w0, double amplitude, double q) {
        const bool cut = amplitude < 1.0;
        const double a = cut ? 1.0 / amplitude : amplitude;
        const double u = M_PI / w0, square = (1.0 - u * u) * (1.0 - u * u);
        const double nyquist = (square + u * u * a * a / (q * q)) / (square + u * u / (a * a * q * q));
        match(Poles(w0, 0.5 / (a * q), w0), w0, 1.0, a * a * a * a, nyquist, cut);
    }

    // Both shelves are designed the way round that has the poles below the
    // zeros, where impulse invariance is at its best.
    void matchLowShelf(double w0, double amplitude, double q) {
        const bool cut = amplitude < 1.0;
        const double a = cut ? 1.0 / amplitude : amplitude;
        const double u = M_PI / w0, slope = a * u * u / (q * q);
        const double nyquist = a * a * ((a - u * u) * (a - u * u) + slope) / ((1.0 - a * u * u) * (1.0 - a * u * u) + slope);
        match(Poles(w0 / std::sqrt(a), 0.5 / q, w0), w0, a * a * a * a, a * a, nyquist, cut);
    }
    void matchHighShelf(double w0, double amplitude, double q) {
        const bool boost = amplitude > 1.0;
        const double a = boost ? 1.0 / amplitude : amplitude;
        const double u = M_PI / w0, slope = a * u * u / (q * q);
        const double nyquist = a * a * ((1.0 - a * u * u) * (1.0 - a * u * u) + slope) / ((a - u * u) * (a - u * u) + slope);
        match(Poles(w0 * std::sqrt(a), 0.5 / q, w0), w0, 1.0, a * a, nyquist, boost);
    }

    void matchLowPass(double w0, double q) {
        const double u = M_PI / w0;
        const double nyquist = 1.0 / ((1.0 - u * u) * (1.0 - u * u) + u * u / (q * q));
        match(Poles(w0, 0.5 / q, w0), w0, 1.0, q * q, nyquist, false);
    }

    // Both zeros stay at 0 Hz; one gain is left to set, at the cutoff.
    void matchHighPass(double w0, double q) {
        const Poles poles(w0, 0.5 / q, w0);
        const double p = std::sin(0.5 * w0) * std::sin(0.5 * w0);
        const double b0 = q * std::sqrt(poles.atMatch) / (4.0 * p);
        setCoefficients(b0, -2.0 * b0, b0, poles.a1, poles.a2);
    }

    // Normalized coefficients (a0 == 1).
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0;
    std::array<double, kBiquadMaxChannels> s1_{}, s2_{};
};

} // namespace roomcut

#endif // ROOMCUT_BIQUAD_HPP
