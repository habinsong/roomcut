#ifndef ROOMCUT_DSP_PATH_HPP
#define ROOMCUT_DSP_PATH_HPP

#include <cmath>
#include <cstddef>

#include "ChainParams.hpp"
#include "Compressor.hpp"
#include "Spatial.hpp"

namespace roomcut {

inline double dbToLin(double db) { return std::pow(10.0, db / 20.0); }

// One processing state, without bypass or the final limiter. Fixed-size filter
// and delay storage lets DSPChain copy a live path without allocating on render.
class DSPPath {
public:
    void prepare(double fs, std::size_t channels) {
        fs_ = fs;
        channels_ = channels;
        eq_.prepare(fs);
        peq_.prepare(fs);
        spatial_.prepare(fs);
        comp_.prepare(fs, channels);
    }

    void setParams(const ChainParams& params) {
        preampLin_ = dbToLin(params.preampDb);
        outGainLin_ = dbToLin(params.outputGainDb);
        for (std::size_t b = 0; b < GraphicEQ::kNumBands; ++b)
            eq_.setBandGain(b, params.eqGainsDb[b]);
        for (std::size_t b = 0; b < ParametricEQ::kNumBands; ++b)
            peq_.setBand(b, params.parametric[b]);
        spatial_.setParams(params.spatialWidth, params.centerFocus, params.crossfeed,
                           params.roomReduce, params.spatialMode);
        hpfActive_ = params.highpassHz >= 20.0;
        if (hpfActive_)
            hpf_.set(BiquadType::HighPass, fs_, params.highpassHz, 0.0, 0.70710678);
        else
            hpf_.reset();
        comp_.setParams(params.compAmount);
    }

    void reset() {
        eq_.reset();
        peq_.reset();
        spatial_.reset();
        hpf_.reset();
        comp_.reset();
    }

    void processFrame(float* frame) {
        if (channels_ == 2) {
            double x[2] = {frame[0] * preampLin_, frame[1] * preampLin_};
            if (hpfActive_) hpf_.runPair(x);
            eq_.processPair(x);
            peq_.processPair(x);
            frame[0] = static_cast<float>(x[0]);
            frame[1] = static_cast<float>(x[1]);
            spatial_.processFrame(frame, 2);
            comp_.processFrame(frame);
            frame[0] = static_cast<float>(frame[0] * outGainLin_);
            frame[1] = static_cast<float>(frame[1] * outGainLin_);
            return;
        }
        for (std::size_t c = 0; c < channels_; ++c) {
            float sample = static_cast<float>(frame[c] * preampLin_);
            if (hpfActive_) sample = hpf_.processSample(sample, c);
            frame[c] = eq_.processSample(sample, c);
        }
        // Frame-level so a dynamic band can read both channels before it decides.
        peq_.processFrame(frame, channels_);
        spatial_.processFrame(frame, channels_);
        comp_.processFrame(frame);
        for (std::size_t c = 0; c < channels_; ++c)
            frame[c] = static_cast<float>(frame[c] * outGainLin_);
    }

private:
    double fs_ = 48000;
    std::size_t channels_ = 2;
    double preampLin_ = 1;
    double outGainLin_ = 1;
    GraphicEQ eq_;
    ParametricEQ peq_;
    Biquad hpf_;
    bool hpfActive_ = false;
    Spatial spatial_;
    Compressor comp_;
};

} // namespace roomcut
#endif
