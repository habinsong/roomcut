/*
 * Upmixer.hpp — stereo to 5.1/7.1 channels, split by SceneSplitter.
 *
 * centre + front + side + back sum to the delayed input at every setting.
 * Latency is SceneSplitter's while a layout is on, 0 otherwise; changing layout
 * crossfades over 20 ms once the split has filled up.
 *
 * Real-time safe after prepare(): no allocation, no locks.
 */
#ifndef ROOMCUT_UPMIXER_HPP
#define ROOMCUT_UPMIXER_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "SceneSplitter.hpp"

namespace roomcut {

// One frame of the upmixed layout. Back is used by 7.1 only; 5.1 leaves it at
// zero and gives the whole ambience to the sides.
struct UpmixFrame {
    double centre = 0.0;
    double frontL = 0.0, frontR = 0.0;
    double sideL = 0.0, sideR = 0.0;
    double backL = 0.0, backR = 0.0;
};

class Upmixer {
public:
    // Matches ChainParams::surroundType: 0 = off, 1 = the existing ambience
    // surround, 2 = 5.1, 3 = 7.1. Anything below k51 is a passthrough here.
    static constexpr int kOff = 0;
    static constexpr int k51 = 2;
    static constexpr int k71 = 3;

    void prepare(double fs) {
        fs_ = fs > 0.0 ? fs : 48000.0;
        splitter_.prepare(fs_);
        rampStep_ = 1.0 / std::max(1.0, fs_ * 0.020);
        glideA_ = 1.0 - std::exp(-1.0 / (fs_ * 0.020));
        reset();
    }

    // 0/1 pass the pair through untouched; 2 and 3 upmix.
    void setLayout(int layout) {
        layout_ = layout;
        // While it fades out the last layout keeps its shape.
        if (upmixing()) backTarget_ = layout_ >= k71 ? kBackShare : 0.0;
    }
    int layout() const { return layout_; }

    // The two controls a listener actually understands, in the shape the field
    // has used since Dolby Pro Logic II: they STEER rather than trim.
    //
    // Width is how much of the centre image becomes a discrete centre channel.
    // At 0 none of it is extracted and the centre stays the phantom the front
    // pair already makes; at 100 all of it moves to the centre speaker.
    //
    // Depth is the same idea for the surrounds: how much of the ambient part of
    // the programme is steered behind the listener rather than left in front.
    void setCentreWidth(double percent) { splitter_.setCentre(percent * 0.01); }
    void setSurroundDepth(double percent) { surroundTarget_ = std::clamp(percent * 0.01, 0.0, 1.0); }

    // Of the output behind the input, once the layout chosen now has settled.
    std::size_t latencyFrames() const { return upmixing() ? splitter_.latencyFrames() : 0; }
    bool resting() const { return !upmixing() && amount_ <= 0.0; }
    // In place of process() while resting(), for a caller that needs no channels.
    void rest() { warm_ = 0; }
    const SceneShares& shares() const { return splitter_.shares(); }
    // From setLayout() until the split is all there.
    std::size_t settleFrames() const { return warmUpFrames() + static_cast<std::size_t>(fs_ * 0.020) + 1; }

    // Settles at once on the layout chosen, with no history.
    void reset() {
        splitter_.reset();
        warm_ = 0;
        amount_ = upmixing() ? 1.0 : 0.0;
        warm_ = upmixing() ? warmUpFrames() : 0;
        surround_ = surroundTarget_;
        back_ = backTarget_;
    }

    inline void process(double left, double right, UpmixFrame& out, double& dryL, double& dryR) {
        dryL = left;
        dryR = right;
        out = UpmixFrame{};
        if (!upmixing() && amount_ <= 0.0) {
            warm_ = 0;
            out.frontL = left;
            out.frontR = right;
            return;
        }
        if (warm_ == 0) splitter_.reset();
        SceneFrame scene;
        splitter_.process(left, right, scene);
        if (warm_ < warmUpFrames()) ++warm_;
        else if (upmixing()) amount_ = std::min(1.0, amount_ + rampStep_);
        if (!upmixing()) amount_ = std::max(0.0, amount_ - rampStep_);
        surround_ += glideA_ * (surroundTarget_ - surround_);
        back_ += glideA_ * (backTarget_ - back_);

        const double plain = 1.0 - amount_, behind = surround_ * amount_, ahead = (1.0 - surround_) * amount_;
        out.centre = scene.centre * amount_;
        out.frontL = left * plain + scene.pannedL() * amount_ + scene.ambienceL * ahead;
        out.frontR = right * plain + scene.pannedR() * amount_ + scene.ambienceR * ahead;
        out.backL = scene.ambienceL * behind * back_;
        out.backR = scene.ambienceR * behind * back_;
        out.sideL = scene.ambienceL * behind - out.backL;
        out.sideR = scene.ambienceR * behind - out.backR;
        dryL = left * plain + scene.dryL * amount_;
        dryR = right * plain + scene.dryR * amount_;
    }

private:
    // 7.1 splits the ambience between sides and backs. The two pairs differ by
    // where they are rendered, not by any decorrelation here, so the fold-down
    // stays exact and nothing combs. Most of it goes behind: at 0.4 the backs
    // carried under a third of the ambience energy and 7.1 measured like 5.1
    // (interaural correlation within 0.06 and third-octave levels within 1.7 dB
    // on six programmes, 2026-09-17).
    static constexpr double kBackShare = 0.7;

    bool upmixing() const { return layout_ >= k51; }
    std::size_t warmUpFrames() const {
        return splitter_.latencyFrames() * (SceneSplitter::kWindow / SceneSplitter::kSynthesis);
    }

    SceneSplitter splitter_{};
    double fs_ = 48000.0;
    int layout_ = kOff;
    std::size_t warm_ = 0;       // frames since the splitter was started
    double amount_ = 0.0;        // 0 = the plain pair, 1 = the split mix
    double rampStep_ = 1.0, glideA_ = 0.001;
    double surround_ = 1.0, surroundTarget_ = 1.0;
    double back_ = 0.0, backTarget_ = 0.0;
};

} // namespace roomcut

#endif // ROOMCUT_UPMIXER_HPP
