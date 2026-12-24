/*
 * SceneSplitter.hpp — stereo into centre, panned and ambience, 40 ERB bands.
 *
 * Principal component of the running 2x2 inter-channel covariance per band
 * (Goodwin & Jot, ICASSP 2007; Merimaa, Goodwin & Jot, AES 123, 2007).
 * panned = input - centre - ambience, so the parts sum to the delayed input.
 *
 * Delay: kSynthesis - 1 samples at 40-64 kHz (5.3 ms at 48 kHz), asymmetric
 * window pair. Faster streams are decimated; content above the split band stays
 * in the panned part.
 *
 * Real-time safe after prepare(): no allocation, no locks.
 */
#ifndef ROOMCUT_SCENE_SPLITTER_HPP
#define ROOMCUT_SCENE_SPLITTER_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "Fft.hpp"
#include "IntegerResampler.hpp"

namespace roomcut {

struct SceneFrame {
    double dryL = 0.0, dryR = 0.0;            // the input, delayed to match the rest
    double centre = 0.0;                      // the same in both channels
    double ambienceL = 0.0, ambienceR = 0.0;
    double pannedL() const { return dryL - centre - ambienceL; }
    double pannedR() const { return dryR - centre - ambienceR; }
};

// Running energies of the mix above 200 Hz: all of it, what counts as ambience
// and what counts as the middle.
struct SceneShares {
    float total = 0.0f, ambience = 0.0f, centre = 0.0f;
};

class SceneSplitter {
public:
    static constexpr std::size_t kWindow = 1024;
    static constexpr std::size_t kSynthesis = 256;
    static constexpr std::size_t kHop = kSynthesis / 2;
    static constexpr std::size_t kBands = 40;
    static constexpr double kCentreWidthDegrees = 12.0;
    static constexpr double kCovarianceSeconds = 0.030;
    static constexpr double kGainSeconds = 0.010;
    static constexpr float kChanceShare = 0.1f;
    static constexpr double kShareSeconds = 1.5;

    void prepare(double fs) {
        fs_ = fs > 0.0 ? fs : 48000.0;
        factor_ = std::clamp<std::size_t>(static_cast<std::size_t>(std::lround(fs_ / 48000.0)), 1,
                                          integer_resampler::kMaxFactor);
        if (fs_ / static_cast<double>(factor_) > 64000.0 && factor_ < integer_resampler::kMaxFactor) ++factor_;
        const double rate = fs_ / static_cast<double>(factor_);
        down_.prepare(fs_, factor_, 2);
        up_.prepare(fs_, factor_, 3);
        latency_ = (kSynthesis - 1) * factor_ + (factor_ > 1 ? down_.delayFrames() + up_.delayFrames() : 0);
        delayL_.assign(latency_ + 1, 0.0f);
        delayR_.assign(latency_ + 1, 0.0f);
        buildWindows();
        buildBands(rate);
        covarianceA_ = static_cast<float>(1.0 - std::exp(-static_cast<double>(kHop) / rate / kCovarianceSeconds));
        gainA_ = static_cast<float>(1.0 - std::exp(-static_cast<double>(kHop) / rate / kGainSeconds));
        shareA_ = static_cast<float>(1.0 - std::exp(-static_cast<double>(kHop) / rate / kShareSeconds));
        reset();
    }

    std::size_t latencyFrames() const { return latency_; }
    // Over the last kShareSeconds, for whoever adapts to the programme.
    const SceneShares& shares() const { return shares_; }
    // How much of the middle to take out, 0-1. The rest stays panned.
    void setCentre(double amount) { centreAmount_ = static_cast<float>(std::clamp(amount, 0.0, 1.0)); }

    void reset() {
        std::fill(delayL_.begin(), delayL_.end(), 0.0f);
        std::fill(delayR_.begin(), delayR_.end(), 0.0f);
        delayAt_ = 0;
        down_.reset();
        up_.reset();
        std::fill(std::begin(inL_), std::end(inL_), 0.0f);
        std::fill(std::begin(inR_), std::end(inR_), 0.0f);
        for (auto& line : out_) std::fill(std::begin(line), std::end(line), 0.0f);
        for (auto& line : tail_) std::fill(std::begin(line), std::end(line), 0.0f);
        inAt_ = outAt_ = sinceHop_ = 0;
        for (auto& band : band_) band = Band{};
        shares_ = SceneShares{};
        for (auto& high : high_) std::fill(std::begin(high), std::end(high), 0.0f);
        phase_ = 0;
    }

    inline void process(double left, double right, SceneFrame& scene) {
        const float l = static_cast<float>(left), r = static_cast<float>(right);
        delayL_[delayAt_] = l;
        delayR_[delayAt_] = r;
        delayAt_ = delayAt_ + 1 < delayL_.size() ? delayAt_ + 1 : 0;
        scene.dryL = delayL_[delayAt_];
        scene.dryR = delayR_[delayAt_];

        if (factor_ == 1) {
            float centre, ambL, ambR;
            step(l, r, centre, ambL, ambR);
            scene.centre = centre;
            scene.ambienceL = ambL;
            scene.ambienceR = ambR;
            return;
        }
        // The decimator hands out its sample on the first of every `factor_`
        // frames, and the interpolator turns it into that frame and the next.
        const float* in[2] = {&l, &r};
        float low[2];
        if (down_.push(in, low)) {
            float parts[3];
            step(low[0], low[1], parts[0], parts[1], parts[2]);
            const float* read[3] = {&parts[0], &parts[1], &parts[2]};
            float* write[3] = {high_[0], high_[1], high_[2]};
            up_.process(read, write, 1);
            phase_ = 0;
        }
        scene.centre = high_[0][phase_];
        scene.ambienceL = high_[1][phase_];
        scene.ambienceR = high_[2][phase_];
        ++phase_;
    }

private:
    static constexpr double kPi = 3.14159265358979323846;
    static constexpr std::size_t kBins = kWindow / 2 + 1;

    struct Band {
        float ll = 0.0f, rr = 0.0f, lr = 0.0f;    // running covariance
        float centreL = 0.0f, centreR = 0.0f;     // centre = centreL*L + centreR*R
        float ownL = 0.0f, crossed = 0.0f, ownR = 0.0f;   // ambience L = ownL*L + crossed*R, and mirrored
    };

    void buildWindows() {
        // Analysis: a long rising half and a short falling one. Synthesis: what
        // makes their product a Hann window over the last kSynthesis samples.
        for (std::size_t k = 0; k < kWindow / 2; ++k) {
            const double angle = 2.0 * kPi * static_cast<double>(k) / static_cast<double>(kWindow);
            turnRe_[k] = static_cast<float>(std::cos(angle));
            turnIm_[k] = static_cast<float>(std::sin(angle));
        }
        const std::size_t rise = kWindow - kHop;
        for (std::size_t n = 0; n < kWindow; ++n) {
            const double a = n < rise
                ? std::sqrt(0.5 * (1.0 - std::cos(kPi * static_cast<double>(n) / static_cast<double>(rise))))
                : std::sqrt(0.5 * (1.0 + std::cos(kPi * static_cast<double>(n - rise) / static_cast<double>(kHop))));
            analysis_[n] = static_cast<float>(a);
            if (n < kWindow - kSynthesis) continue;
            const std::size_t m = n - (kWindow - kSynthesis);
            const double hann = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(m) / static_cast<double>(kSynthesis)));
            synthesis_[m] = static_cast<float>(a > 1e-9 ? hann / a / static_cast<double>(kWindow) : 0.0);
        }
    }

    // The bins between band b and band b + 1 are runStart_[b] .. runStart_[b + 1].
    void buildBands(double rate) {
        auto erb = [](double hz) { return 21.4 * std::log10(1.0 + 0.00437 * hz); };
        const double low = erb(rate / kWindow), high = erb(rate / 2.0);
        const double step = (high - low) / static_cast<double>(kBands - 1);
        firstShared_ = static_cast<std::size_t>(std::ceil(std::max(0.0, (erb(200.0) - low) / step)));
        std::size_t next = 0;
        for (std::size_t k = 0; k < kBins; ++k) {
            const double at = std::max(0.0, (erb(rate * static_cast<double>(k) / kWindow) - low) / step);
            const std::size_t lower = std::min<std::size_t>(static_cast<std::size_t>(at), kBands - 2);
            while (next <= lower) runStart_[next++] = k;
            upperShare_[k] = static_cast<float>(std::min(1.0, at - static_cast<double>(lower)));
        }
        while (next < kBands) runStart_[next++] = kBins;
    }

    // One sample in, one out, kSynthesis - 1 samples later.
    inline void step(float l, float r, float& centre, float& ambL, float& ambR) {
        inL_[inAt_] = inL_[inAt_ + kWindow] = l;
        inR_[inAt_] = inR_[inAt_ + kWindow] = r;
        inAt_ = (inAt_ + 1) & (kWindow - 1);
        if (++sinceHop_ == kHop) {
            sinceHop_ = 0;
            transform();
            outAt_ = 0;
        }
        centre = out_[0][outAt_];
        ambL = out_[1][outAt_];
        ambR = out_[2][outAt_];
        ++outAt_;
    }

    void transform() {
        // Both channels in one complex transform.
        const float* l = inL_ + inAt_; const float* r = inR_ + inAt_;
        for (std::size_t n = 0; n < kWindow; ++n) {
            re_[n] = l[n] * analysis_[n];
            im_[n] = r[n] * analysis_[n];
        }
        fft_.forward(re_, im_);
        re_[kWindow] = re_[0];
        im_[kWindow] = im_[0];
        for (std::size_t k = 0; k < kBins; ++k) {
            const float reK = re_[k], imK = im_[k], reM = re_[kWindow - k], imM = im_[kWindow - k];
            const float lRe = 0.5f * (reK + reM), lIm = 0.5f * (imK - imM);
            const float rRe = 0.5f * (imK + imM), rIm = 0.5f * (reM - reK);
            lRe_[k] = lRe; lIm_[k] = lIm;
            rRe_[k] = rRe; rIm_[k] = rIm;
            powerL_[k] = lRe * lRe + lIm * lIm;
            powerR_[k] = rRe * rRe + rIm * rIm;
            cross_[k] = lRe * rRe + lIm * rIm;
        }
        float ll[kBands], rr[kBands], lr[kBands];
        gather(powerL_, ll);
        gather(powerR_, rr);
        gather(cross_, lr);
        SceneShares now;
        for (std::size_t b = 0; b < kBands; ++b) {
            const SceneShares band = steer(band_[b], ll[b], rr[b], lr[b]);
            if (b < firstShared_) continue;
            now.total += band.total;
            now.ambience += band.ambience;
            now.centre += band.centre;
        }
        shares_.total += shareA_ * (now.total - shares_.total);
        shares_.ambience += shareA_ * (now.ambience - shares_.ambience);
        shares_.centre += shareA_ * (now.centre - shares_.centre);

        for (std::size_t b = 0; b + 1 < kBands; ++b) {
            const Band a = band_[b], z = band_[b + 1];
            const Band rise{0.0f, 0.0f, 0.0f, z.centreL - a.centreL, z.centreR - a.centreR,
                            z.ownL - a.ownL, z.crossed - a.crossed, z.ownR - a.ownR};
            for (std::size_t k = runStart_[b]; k < runStart_[b + 1]; ++k) {
                const float up = upperShare_[k];
                const float cL = a.centreL + up * rise.centreL, cR = a.centreR + up * rise.centreR;
                const float own = a.ownL + up * rise.ownL, ownR = a.ownR + up * rise.ownR;
                const float crossed = a.crossed + up * rise.crossed;
                const float lRe = lRe_[k], lIm = lIm_[k], rRe = rRe_[k], rIm = rIm_[k];
                cRe_[k] = cL * lRe + cR * rRe;
                cIm_[k] = cL * lIm + cR * rIm;
                aRe_[k] = own * lRe + crossed * rRe;
                aIm_[k] = own * lIm + crossed * rIm;
                bRe_[k] = crossed * lRe + ownR * rRe;
                bIm_[k] = crossed * lIm + ownR * rIm;
            }
        }
        // Centre and left ambience share one inverse, right ambience has a half
        // size one of its own.
        for (std::size_t k = 0; k < kBins; ++k) {
            const float cRe = cRe_[k], cIm = cIm_[k], aRe = aRe_[k], aIm = aIm_[k];
            re_[kWindow - k] = cRe + aIm;
            im_[kWindow - k] = aRe - cIm;
        }
        for (std::size_t k = 0; k < kBins; ++k) {
            re_[k] = cRe_[k] - aIm_[k];
            im_[k] = cIm_[k] + aRe_[k];
        }
        fft_.forward(im_, re_);      // swapped arrays: the inverse
        constexpr std::size_t half = kWindow / 2;
        for (std::size_t k = 0; k < half; ++k) {
            const float evenRe = bRe_[k] + bRe_[half - k], evenIm = bIm_[k] - bIm_[half - k];
            const float oddRe = bRe_[k] - bRe_[half - k], oddIm = bIm_[k] + bIm_[half - k];
            re2_[k] = evenRe - (oddRe * turnIm_[k] + oddIm * turnRe_[k]);
            im2_[k] = evenIm + (oddRe * turnRe_[k] - oddIm * turnIm_[k]);
        }
        halfFft_.forward(im2_, re2_);

        // Overlap-add of the last kSynthesis samples; the first half is final.
        constexpr std::size_t from = kWindow - kSynthesis;
        overlap(0, re_ + from);
        overlap(1, im_ + from);
        float right[kSynthesis];
        for (std::size_t n = 0; n < kSynthesis / 2; ++n) {
            right[2 * n] = re2_[from / 2 + n];
            right[2 * n + 1] = im2_[from / 2 + n];
        }
        overlap(2, right);
    }

    inline void overlap(std::size_t c, const float* source) {
        for (std::size_t n = 0; n < kHop; ++n) out_[c][n] = tail_[c][n] + source[n] * synthesis_[n];
        for (std::size_t n = 0; n < kHop; ++n) tail_[c][n] = source[n + kHop] * synthesis_[n + kHop];
    }

    // Sums the bins into the bands, each bin shared between its two.
    inline void gather(const float* bins, float* bands) const {
        std::fill(bands, bands + kBands, 0.0f);
        for (std::size_t b = 0; b + 1 < kBands; ++b) {
            float all[4] = {}, upper[4] = {};
            std::size_t k = runStart_[b];
            const std::size_t end = runStart_[b + 1];
            for (; k + 4 <= end; k += 4)
                for (std::size_t i = 0; i < 4; ++i) {
                    all[i] += bins[k + i];
                    upper[i] += bins[k + i] * upperShare_[k + i];
                }
            for (; k < end; ++k) {
                all[0] += bins[k];
                upper[0] += bins[k] * upperShare_[k];
            }
            const float sum = (all[0] + all[1]) + (all[2] + all[3]), up = (upper[0] + upper[1]) + (upper[2] + upper[3]);
            bands[b] += sum - up;
            bands[b + 1] += up;
        }
    }

    // One band's new gains from its covariance. The principal axis of [ll lr;
    // lr rr] points at the source: 0 degrees is hard left, 45 the middle, 90
    // hard right, and an out-of-phase pair comes out negative.
    inline SceneShares steer(Band& band, float ll, float rr, float lr) {
        band.ll += covarianceA_ * (ll - band.ll);
        band.rr += covarianceA_ * (rr - band.rr);
        band.lr += covarianceA_ * (lr - band.lr);
        const float total = band.ll + band.rr + 1e-14f;
        const float difference = band.ll - band.rr;
        const float spread = std::sqrt(difference * difference + 4.0f * band.lr * band.lr);
        // Share of the band that is direct sound: (strong - weak) / strong. Two
        // unrelated channels never average out to exactly zero over 30 ms, so
        // what they typically leave is taken off first.
        const float share = 2.0f * spread / (total + spread);
        const float direct = std::max(0.0f, share - kChanceShare) * (1.0f / (1.0f - kChanceShare));
        const float angle = 0.5f * std::atan2(2.0f * band.lr, difference);
        const float turn = spread > 0.0f ? difference / spread : 1.0f;     // cos(2 angle)
        const float c = std::sqrt(std::max(0.0f, 0.5f * (1.0f + turn)));
        const float s = std::copysign(std::sqrt(std::max(0.0f, 0.5f * (1.0f - turn))), band.lr);
        const float off = (angle - static_cast<float>(kPi / 4.0)) * static_cast<float>(180.0 / kPi / kCentreWidthDegrees);
        const float centre = centreAmount_ * direct * std::exp(-0.5f * off * off) * 0.5f * (c + s);
        auto glide = [this](float& gain, float target) { gain += gainA_ * (target - gain); };
        glide(band.centreL, centre * c);
        glide(band.centreR, centre * s);
        glide(band.ownL, 1.0f - direct * c * c);
        glide(band.crossed, -direct * c * s);
        glide(band.ownR, 1.0f - direct * s * s);
        const float strong = 0.5f * (total + spread), left = 1.0f - direct;
        return {total, 0.5f * (total - spread) + left * left * strong, 2.0f * centre * centre * strong};
    }

    double fs_ = 48000.0;
    std::size_t factor_ = 1, latency_ = kSynthesis - 1;
    std::vector<float> delayL_, delayR_;
    std::size_t delayAt_ = 0;
    IntegerDecimator down_;
    IntegerInterpolator up_;
    float high_[3][integer_resampler::kMaxFactor] = {};
    std::size_t phase_ = 0;

    Fft<kWindow> fft_;
    Fft<kWindow / 2> halfFft_;
    float turnRe_[kWindow / 2] = {}, turnIm_[kWindow / 2] = {};   // e^{+2 pi j k / kWindow}
    float analysis_[kWindow] = {}, synthesis_[kSynthesis] = {};
    std::size_t runStart_[kBands] = {};
    float upperShare_[kBins] = {};
    float covarianceA_ = 0.1f, gainA_ = 0.2f, centreAmount_ = 1.0f;
    Band band_[kBands]{};
    SceneShares shares_{};
    float shareA_ = 0.002f;
    std::size_t firstShared_ = 0;
    float inL_[2 * kWindow] = {}, inR_[2 * kWindow] = {};         // the last kWindow samples, twice over
    float re_[kWindow + 1] = {}, im_[kWindow + 1] = {}, re2_[kWindow / 2] = {}, im2_[kWindow / 2] = {};
    float lRe_[kBins] = {}, lIm_[kBins] = {}, rRe_[kBins] = {}, rIm_[kBins] = {};
    float powerL_[kBins] = {}, powerR_[kBins] = {}, cross_[kBins] = {};
    float cRe_[kBins] = {}, cIm_[kBins] = {}, aRe_[kBins] = {}, aIm_[kBins] = {}, bRe_[kBins] = {}, bIm_[kBins] = {};
    float out_[3][kHop] = {}, tail_[3][kHop] = {};
    std::size_t inAt_ = 0, outAt_ = 0, sinceHop_ = 0;
};

} // namespace roomcut

#endif // ROOMCUT_SCENE_SPLITTER_HPP
