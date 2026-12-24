#ifndef ROOMCUT_COMPARISON_PROCESSOR_HPP
#define ROOMCUT_COMPARISON_PROCESSOR_HPP

#include "ComparisonLevelMatch.hpp"
#include "DSPChain.hpp"
#include <stdexcept>

namespace roomcut {

struct ComparisonSettings {
    ChainParams current, reference;
    bool enabled = false;
    uint64_t revision = 0;
};

struct ComparisonMetrics {
    LevelMatchState state = LevelMatchState::Disabled;
    float currentReductionDb = 0, referenceReductionDb = 0;
    uint64_t revision = 0;
};

// Two complete, time-aligned chains let A/B loudness be measured on the same
// programme samples, including each chain's limiter. Compensation after those
// limiters only attenuates; the output blend therefore remains peak-safe.
class ComparisonProcessor {
public:
    // The audible chain's: only its settings decide whether the speaker stage,
    // and with it the stage's delay, is in use.
    double latencySeconds() const { return chains_[current_].latencySeconds(); }

    // One headphone bed renderer per chain, before prepare(); either may be null.
    // Both chains must carry the same block so an A/B swap cannot shift time.
    void attachBedRenderers(BedRenderer* current, BedRenderer* reference) {
        chains_[0].attachBedRenderer(current);
        chains_[1].attachBedRenderer(reference);
    }

    void prepare(double fs, std::size_t channels, const ComparisonSettings& settings = {}) {
        if (channels < 1 || channels > 2) throw std::invalid_argument("comparison requires mono or stereo");
        channels_ = channels;
        current_ = 0;
        settings_ = settings;
        for (std::size_t i = 0; i < 2; ++i) {
            chains_[i].prepare(fs, channels);
            chains_[i].setParams(i == 0 ? settings.current : settings.reference);
            chains_[i].setBypass(bypassed_);
            chains_[i].setSpatialSuspended(spatialSuspended_);
            chains_[i].reset();
        }
        selection_.prepare(fs, 0, 15);
        match_.prepare(fs, channels);
        match_.setEnabled(settings.enabled);
        match_.setBypassed(bypassed_);
    }

    void setParams(const ChainParams& params) {
        setComparison({params, settings_.reference, false, settings_.revision});
    }

    void setComparison(const ComparisonSettings& settings) {
        const bool canSwap = settings_.enabled && settings.enabled
            && settings.current == chains_[1 - current_].params()
            && settings.reference == chains_[current_].params();
        bool changed = false;
        if (canSwap && !(settings.current == chains_[current_].params())) {
            current_ = 1 - current_;
            selection_.setTarget(static_cast<float>(current_));
        } else {
            changed = !(settings.current == chains_[current_].params())
                || !(settings.reference == chains_[1 - current_].params());
            chains_[current_].setParams(settings.current);
            chains_[1 - current_].setParams(settings.reference);
        }
        if (settings.enabled && !settings_.enabled) chains_[1 - current_].reset();
        match_.setEnabled(settings.enabled);
        if (changed) match_.resetMeasurements();
        settings_ = settings;
    }

    // Live head orientation reaches both chains: the A/B swap must not change
    // where the listener's head is.
    void setHeadPose(double yawDegrees, bool active) {
        if (headActive_ == active && headYawDeg_ == yawDegrees) return;
        headYawDeg_ = yawDegrees;
        headActive_ = active;
        for (auto& chain : chains_) chain.setHeadPose(yawDegrees, active);
    }

    // Both chains: see DSPChain::setSpeakerAngle.
    void setSpeakerAngle(double degrees) {
        if (speakerAngle_ == degrees) return;
        speakerAngle_ = degrees;
        for (auto& chain : chains_) chain.setSpeakerAngle(degrees);
    }

    // Both chains: see DSPChain::setLoudnessDepth.
    void setLoudnessDepth(double db) {
        if (loudnessDepth_ == db) return;
        loudnessDepth_ = db;
        for (auto& chain : chains_) chain.setLoudnessDepth(db);
    }

    // Both chains: see DSPChain::setLinearPhase.
    void setLinearPhase(bool on) {
        if (linearPhase_ == on) return;
        linearPhase_ = on;
        for (auto& chain : chains_) chain.setLinearPhase(on);
    }

    // Both chains, so an A/B swap mid-burst keeps the same burst.
    void startChannelProbe(int channel, double seconds, double levelDb) {
        for (auto& chain : chains_) chain.startChannelProbe(channel, seconds, levelDb);
    }

    // Both chains: see DSPChain::setSpatialSuspended.
    void setSpatialSuspended(bool suspended) {
        if (spatialSuspended_ == suspended) return;
        spatialSuspended_ = suspended;
        for (auto& chain : chains_) chain.setSpatialSuspended(suspended);
    }

    void setBypass(bool bypassed) {
        if (bypassed_ == bypassed) return;
        bypassed_ = bypassed;
        for (auto& chain : chains_) chain.setBypass(bypassed);
        match_.setBypassed(bypassed);
    }

    void processInterleaved(float* output, std::size_t frames, const float* finalGains = nullptr) {
        if (!settings_.enabled && selection_.current() == current_ && match_.unity(current_)) {
            chains_[current_].processInterleaved(output, frames, finalGains);
            return;
        }
        for (std::size_t f = 0; f < frames; ++f) {
            float* frame = output + f * channels_;
            float paths[2][2]{};
            const bool both = settings_.enabled || selection_.current() != current_;
            for (std::size_t i = 0; i < 2; ++i) {
                if (!both && i != current_) continue;
                std::copy_n(frame, channels_, paths[i]);
                chains_[i].processInterleaved(paths[i], 1, finalGains ? finalGains + f : nullptr);
            }
            const auto gains = match_.processFrame(paths[0], paths[1],
                !chains_[0].safeBypassed() && !chains_[1].safeBypassed());
            const double mix = std::clamp(selection_.next(), 0.0f, 1.0f);
            for (std::size_t c = 0; c < channels_; ++c)
                frame[c] = static_cast<float>(paths[0][c] * gains[0] * (1 - mix) + paths[1][c] * gains[1] * mix);
        }
    }

    const ChainParams& params() const { return settings_.current; }
    bool safeBypassed() const { return chains_[current_].safeBypassed(); }
    // The audible chain's share of external bed rendering (see DSPChain).
    double externalBedGain() const { return chains_[current_].externalBedGain(); }
    double limiterGainReductionDb() const {
        if (selection_.current() != current_)
            return std::max(chains_[0].limiterGainReductionDb(), chains_[1].limiterGainReductionDb());
        return chains_[current_].limiterGainReductionDb();
    }
    ComparisonMetrics metrics() const {
        auto state = match_.state();
        if (state == LevelMatchState::Matched && selection_.current() != current_) state = LevelMatchState::Measuring;
        return {state, match_.reductionDb(current_), match_.reductionDb(1 - current_), settings_.revision};
    }

private:
    std::array<DSPChain, 2> chains_;
    ComparisonLevelMatch match_;
    GainRamp selection_;
    ComparisonSettings settings_;
    std::size_t channels_ = 2, current_ = 0;
    bool bypassed_ = false;
    bool spatialSuspended_ = false;
    double speakerAngle_ = DSPChain::kDefaultSpeakerAngle;
    double loudnessDepth_ = 0.0;
    bool linearPhase_ = false;
    double headYawDeg_ = 0.0;
    bool headActive_ = false;
};
} // namespace roomcut
#endif
