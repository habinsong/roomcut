/*
 * SpeakerStage.hpp — SceneSplitter's parts to two loudspeakers.
 *
 *   centre    unfiltered (voice colour: arXiv 2612.06005)
 *   panned    Panned transaural filter, 0-1
 *   ambience  Diffuse transaural filter, 0-1, with its own gain
 *   room      Diffuse transaural filter, via surround()
 *
 * With everything at 0 the output is the delayed input. The filters boost the
 * difference signal by up to 12 dB at the speakers; heardL/heardR is the mix
 * without them, for level matching.
 *
 * Real-time safe after prepare(): no allocation, no locks.
 */
#ifndef ROOMCUT_SPEAKER_STAGE_HPP
#define ROOMCUT_SPEAKER_STAGE_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "SceneSplitter.hpp"
#include "TransauralFilter.hpp"

namespace roomcut {

class SpeakerStage {
public:
    struct Mix {
        double panned = 0.0;         // 0-1
        double ambience = 0.0;       // 0-1
        double ambienceGain = 1.0;   // linear
        double centre = 1.0;         // 0-1, how much of the middle stays untouched
    };
    struct Output {
        double left = 0.0, right = 0.0;           // to the speakers, still without diffuseL/R
        double diffuseL = 0.0, diffuseR = 0.0;    // for surround()
        double heardL = 0.0, heardR = 0.0;
        double dryL = 0.0, dryR = 0.0;            // the delayed input
    };

    void prepare(double fs) {
        splitter_.prepare(fs);
        panned_.prepare(fs);
        diffuse_.prepare(fs);
        glideA_ = 1.0 - std::exp(-1.0 / (std::max(fs, 1.0) * 0.015));
        reset();
    }

    void setHalfAngle(double degrees) {
        panned_.setHalfAngle(degrees);
        diffuse_.setHalfAngle(degrees);
    }
    void setMix(const Mix& mix) {
        target_.panned = std::clamp(mix.panned, 0.0, 1.0);
        target_.ambience = std::clamp(mix.ambience, 0.0, 1.0);
        target_.ambienceGain = std::clamp(mix.ambienceGain, 0.0, 3.0);
        splitter_.setCentre(mix.centre);
    }
    std::size_t latencyFrames() const { return splitter_.latencyFrames(); }
    const SceneShares& shares() const { return splitter_.shares(); }
    // How long after resetMix() until the spectrum has filled up.
    std::size_t warmUpFrames() const { return splitter_.latencyFrames() * (SceneSplitter::kWindow / SceneSplitter::kSynthesis); }

    void reset() {
        resetMix();
        diffuse_.reset();
    }
    // Everything but the diffuse filter, which may be carrying a room's tail.
    void resetMix() {
        splitter_.reset();
        panned_.reset();
        mix_ = target_;
    }

    inline void process(double left, double right, Output& out) {
        SceneFrame scene;
        splitter_.process(left, right, scene);
        mix_.panned += glideA_ * (target_.panned - mix_.panned);
        mix_.ambience += glideA_ * (target_.ambience - mix_.ambience);
        mix_.ambienceGain += glideA_ * (target_.ambienceGain - mix_.ambienceGain);

        const double pannedL = scene.pannedL(), pannedR = scene.pannedR();
        const double ambL = scene.ambienceL * mix_.ambienceGain, ambR = scene.ambienceR * mix_.ambienceGain;
        double wideL = mix_.panned * pannedL, wideR = mix_.panned * pannedR;
        out.dryL = scene.dryL;
        out.dryR = scene.dryR;
        out.heardL = scene.centre + pannedL + ambL;
        out.heardR = scene.centre + pannedR + ambR;
        out.diffuseL = mix_.ambience * ambL;
        out.diffuseR = mix_.ambience * ambR;
        const double keptL = out.heardL - out.diffuseL - wideL, keptR = out.heardR - out.diffuseR - wideR;
        panned_.process(wideL, wideR);
        out.left = keptL + wideL;
        out.right = keptR + wideR;
    }

    void resetSurround() { diffuse_.reset(); }
    // The diffuse filter, for the ambience above plus the room.
    inline void surround(double& left, double& right) { diffuse_.process(left, right); }

private:
    SceneSplitter splitter_{};
    TransauralFilter panned_{TransauralFilter::Kind::Panned};
    TransauralFilter diffuse_{TransauralFilter::Kind::Diffuse};
    Mix target_{}, mix_{};
    double glideA_ = 0.001;
};

} // namespace roomcut

#endif // ROOMCUT_SPEAKER_STAGE_HPP
