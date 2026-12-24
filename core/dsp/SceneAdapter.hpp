/*
 * SceneAdapter.hpp — room and ambience level for the Auto surround choice.
 *
 * Holds ambience + room at a set share of the programme, above 200 Hz. Inputs:
 * SceneSplitter's shares, the room's measured return, and speech/music from the
 * span between the 10th and 95th percentile of 20 ms levels over 3 s (reading
 * 36-55 dB, music 4-29 dB; 2 readings, 17 recordings, 2026-12-24).
 *
 * Real-time safe after prepare(): fixed storage, no locks.
 */
#ifndef ROOMCUT_SCENE_ADAPTER_HPP
#define ROOMCUT_SCENE_ADAPTER_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "SceneSplitter.hpp"

namespace roomcut {

class SceneAdapter {
public:
    struct Targets {
        double space;                  // ambience + room, dB re programme energy
        double leastRoom, mostRoom;    // room alone
        double speech;                 // ambience + room under speech
    };
    static constexpr Targets kHeadphones{-7.0, -14.0, -8.0, -20.0};
    static constexpr Targets kSpeakers{-4.5, -11.0, -5.0, -18.0};
    static constexpr double kAmbienceDb = 3.0;

    void prepare(double fs) {
        fs_ = fs > 0.0 ? fs : 48000.0;
        frameLength_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(fs_ * kFrameSeconds)));
        bassA_ = 1.0 - std::exp(-2.0 * 3.14159265358979323846 * 200.0 / fs_);
        glideA_ = 1.0 - std::exp(-1.0 / (fs_ * 0.3));
        reset();
    }

    // Off: roomGain() returns to 1.
    void setActive(bool on, const Targets& targets) {
        targets_ = targets;
        if (on && !active_) forget();
        active_ = on;
        if (!on) roomTarget_ = 1.0;
    }
    bool active() const { return active_; }
    // Moves the whole target, dB (Surround Depth).
    void setOffset(double db) { offsetDb_ = std::clamp(db, -12.0, 12.0); }

    void reset() {
        forget();
        room_ = roomTarget_;
    }

    double roomGain() const { return room_; }
    double ambienceDb() const { return ambienceDb_; }
    double speech() const { return speech_; }

    // roomL/roomR: the room's output before roomGain().
    inline void process(double left, double right, double roomL, double roomR, const SceneShares& shares) {
        room_ += glideA_ * (roomTarget_ - room_);
        if (!active_) {
            if (std::fabs(room_ - 1.0) < 1.0e-6) room_ = 1.0;
            return;
        }
        const double in[4] = {left, right, roomL, roomR};
        double high[4];
        for (std::size_t i = 0; i < 4; ++i) {
            bass_[i] += bassA_ * (in[i] - bass_[i]);
            high[i] = in[i] - bass_[i];
        }
        frameDry_ += high[0] * high[0] + high[1] * high[1];
        frameRoom_ += high[2] * high[2] + high[3] * high[3];
        if (++inFrame_ < frameLength_) return;
        endFrame(shares);
        inFrame_ = 0;
        frameDry_ = frameRoom_ = 0.0;
    }

private:
    static constexpr double kFrameSeconds = 0.020;
    static constexpr std::size_t kFrames = 150;          // three seconds
    static constexpr std::size_t kLeastFrames = 40;
    static constexpr std::size_t kDecideEvery = 10;
    static constexpr std::size_t kLongestPause = 25;     // 0.5 s; longer holds everything
    static constexpr double kSilence = 1.0e-7;           // mean square, -70 dBFS
    static constexpr double kFollowSeconds = 2.0;

    void forget() {
        std::fill(std::begin(bass_), std::end(bass_), 0.0);
        std::fill(std::begin(level_), std::end(level_), 0.0f);
        frameDry_ = frameRoom_ = dry_ = returned_ = 0.0;
        inFrame_ = filled_ = at_ = sinceDecision_ = quiet_ = 0;
        speech_ = 0.0;
        roomTarget_ = 1.0;
        ambienceDb_ = kAmbienceDb;
    }

    void endFrame(const SceneShares& shares) {
        const double length = static_cast<double>(frameLength_);
        const double dry = frameDry_ / length;
        quiet_ = dry < kSilence ? quiet_ + 1 : 0;
        if (quiet_ > kLongestPause) return;
        const double a = 1.0 - std::exp(-kFrameSeconds / kFollowSeconds);
        dry_ += a * (dry - dry_);
        returned_ += a * (frameRoom_ / length - returned_);
        level_[at_] = static_cast<float>(10.0 * std::log10(dry + 1.0e-10));
        at_ = at_ + 1 < kFrames ? at_ + 1 : 0;
        filled_ = std::min(filled_ + 1, kFrames);
        if (++sinceDecision_ < kDecideEvery || filled_ < kLeastFrames) return;
        sinceDecision_ = 0;
        decide(shares);
    }

    void decide(const SceneShares& shares) {
        float sorted[kFrames];
        std::copy_n(level_, filled_, sorted);
        const std::size_t low = filled_ / 10, high = filled_ * 95 / 100;
        std::nth_element(sorted, sorted + low, sorted + filled_);
        const float quietest = sorted[low];
        std::nth_element(sorted, sorted + high, sorted + filled_);
        const double span = sorted[high] - quietest;
        const double total = std::max(1.0e-12, static_cast<double>(shares.total));
        const double ambience = std::clamp(shares.ambience / total, 0.0, 1.0);
        const double centre = std::clamp(shares.centre / total, 0.0, 1.0);
        const double talking = ramp(span, 29.0, 35.0) * ramp(centre, 0.75, 0.9);
        speech_ += 0.2 * (talking - speech_);

        ambienceDb_ = kAmbienceDb * (1.0 - ramp(ambience, 0.10, 0.35));
        const double raised = std::min(1.0, ambience * power(ambienceDb_));
        const double wanted = std::clamp(power(targets_.space) - raised, power(targets_.leastRoom), power(targets_.mostRoom));
        const double roomDb = 10.0 * std::log10(wanted) * (1.0 - speech_) + targets_.speech * speech_ + offsetDb_;
        if (returned_ > 1.0e-12 && dry_ > kSilence)
            roomTarget_ = std::clamp(std::sqrt(power(roomDb) * dry_ / returned_), 0.05, 2.5);
    }

    static double power(double db) { return std::pow(10.0, db / 10.0); }
    static double ramp(double x, double from, double to) { return std::clamp((x - from) / (to - from), 0.0, 1.0); }

    double fs_ = 48000.0, bassA_ = 0.03, glideA_ = 0.001;
    std::size_t frameLength_ = 960;
    bool active_ = false;
    double offsetDb_ = 0.0;
    Targets targets_ = kSpeakers;
    double bass_[4] = {};
    double frameDry_ = 0.0, frameRoom_ = 0.0, dry_ = 0.0, returned_ = 0.0;
    std::size_t inFrame_ = 0, filled_ = 0, at_ = 0, sinceDecision_ = 0, quiet_ = 0;
    float level_[kFrames] = {};
    double speech_ = 0.0, ambienceDb_ = kAmbienceDb;
    double room_ = 1.0, roomTarget_ = 1.0;
};

} // namespace roomcut

#endif // ROOMCUT_SCENE_ADAPTER_HPP
