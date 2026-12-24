/*
 * TrackGain.hpp — brings each track to one loudness.
 *
 * ProgrammeLoudness  integrated loudness of ITU-R BS.1770-4: 400 ms blocks every
 *                    100 ms, gates at -70 LUFS and 10 LU below the mean.
 * TrackGain          target - loudness. A track measured before has its gain from
 *                    the first second and keeps it. A new one starts from the
 *                    loudness expected of it and moves to what is measured,
 *                    sooner when it is louder than expected than when quieter:
 *                    a quiet intro says little, a loud one much.
 *                    Tracks of an album share one gain, that of its loudest
 *                    track; while the album is new it only ever goes down.
 *
 * Boost stops 1 dB below full scale. Off, or with no track: the input untouched
 * or the last gain held.
 *
 * Real-time safe: fixed arrays.
 */
#ifndef ROOMCUT_TRACK_GAIN_HPP
#define ROOMCUT_TRACK_GAIN_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "KWeightedLevel.hpp"

namespace roomcut {

class ProgrammeLoudness {
public:
    static constexpr double kSilence = -70.0;   // LUFS

    void prepare(double fs) {
        meter_.prepare(fs, 2, KWeightedLevel::kReadyBlocks);
        reset();
    }
    void reset() {
        meter_.reset();
        for (auto& bin : bins_) bin = Bin{};
        peak_ = 0.0f;
        blocks_ = 0;
        energy_ = 0.0;
        loudness_ = kSilence;
    }

    // True every 100 ms, with a new reading.
    bool process(const float* frame) {
        peak_ = std::max({peak_, std::fabs(frame[0]), std::fabs(frame[1])});
        if (!meter_.processFrame(frame) || !meter_.ready()) return false;
        const double power = meter_.power();
        if (power > kGate) {
            const double lufs = level(power);
            Bin& bin = bins_[std::min(kBins - 1, static_cast<std::size_t>((lufs - kSilence) * kBinsPerDb))];
            bin.energy += power;
            ++bin.count;
            energy_ += power;
            ++blocks_;
            integrate();
        }
        return true;
    }

    double loudness() const { return loudness_; }
    double peakDb() const { return 20.0 * std::log10(std::max(1.0e-6f, peak_)); }
    double seconds() const { return 0.1 * static_cast<double>(blocks_); }   // above the first gate

private:
    static constexpr double kGate = 1.172465304582298e-7;   // -70 LUFS
    static constexpr double kBinsPerDb = 10.0;
    static constexpr std::size_t kBins = 800;
    struct Bin { double energy = 0.0; uint32_t count = 0; };
    static double level(double power) { return -0.691 + 10.0 * std::log10(power); }

    void integrate() {
        const double gate = 0.1 * energy_ / static_cast<double>(blocks_);
        double sum = 0.0;
        uint64_t count = 0;
        for (std::size_t i = kBins; i-- > 0;) {
            if (bins_[i].count == 0) continue;
            if (bins_[i].energy < gate * bins_[i].count) break;
            sum += bins_[i].energy;
            count += bins_[i].count;
        }
        if (count > 0) loudness_ = level(sum / static_cast<double>(count));
    }

    KWeightedLevel meter_;
    Bin bins_[kBins]{};
    float peak_ = 0.0f;
    uint64_t blocks_ = 0;
    double energy_ = 0.0, loudness_ = kSilence;
};

struct TrackGainSettings {
    enum Basis : uint32_t {
        kGuess = 0,     // a usual loudness
        kTrack = 1,     // measured before: the gain stays
        kAlbum = 2,     // tracks of the album were, this one was not: only a louder one moves it
        kLike = 3,      // a guess from the artist's other tracks, or from part of this one
    };
    bool on = false;
    double target = -16.0;       // LUFS
    uint64_t track = 0;          // 0 = none
    uint64_t album = 0;          // 0 = on its own; else `expected` is of its loudest track
    double expected = -12.0;     // LUFS
    double expectedPeakDb = -120.0;
    uint32_t basis = kGuess;

    bool operator==(const TrackGainSettings& o) const {
        return on == o.on && target == o.target && track == o.track && album == o.album && expected == o.expected
            && expectedPeakDb == o.expectedPeakDb && basis == o.basis;
    }
};

struct TrackLevel {
    uint64_t track = 0, album = 0;
    double loudness = ProgrammeLoudness::kSilence;   // LUFS
    double peakDb = -120.0;
    double seconds = 0.0;
};

class TrackGain {
public:
    static constexpr double kMinTarget = -24.0, kMaxTarget = -10.0;
    static constexpr double kMaxBoostDb = 12.0, kMaxCutDb = 24.0, kPeakRoomDb = 1.0;
    // Seconds of music that weigh as much as the expectation.
    static constexpr double kLouderSeconds = 5.0, kQuieterSeconds = 20.0, kQuieterLikeSeconds = 60.0;
    static constexpr double kDownDbPerSecond = 3.0, kUpDbPerSecond = 0.5;
    // The loudest track of an album plays this much above the target of a single
    // track (AES TD1008: -14 and -16 LUFS), and until the album is known no
    // track is taken to be further below the usual loudness than kAlbumFloorDb.
    static constexpr double kAlbumDb = 2.0, kAlbumFloorDb = 6.0;
    static constexpr double kAlbumSeconds = 20.0;   // of a track, for the next to follow it

    // On a change of rate the estimate so far becomes the expectation.
    void prepare(double fs) {
        if (settings_.track != 0) {
            from_ = estimate();
            fromPeakDb_ = peakDb();
        }
        meter_.prepare(fs);
        skipFrames_ = static_cast<std::size_t>(std::lround(fs));
        glideA_ = 1.0 - std::exp(-1.0 / (0.1 * fs));
        quickA_ = 1.0 - std::exp(-1.0 / (0.005 * fs));
        skip_ = skipFrames_;
        updateGoal(true);
        gain_ = goal_;
    }

    void set(const TrackGainSettings& settings) {
        if (settings == settings_) return;
        const bool fresh = settings.track != settings_.track, on = settings.on && !settings_.on;
        const bool retarget = settings.target != settings_.target;
        const bool rebased = fresh || on || settings.album != settings_.album || settings.expected != settings_.expected
                          || settings.expectedPeakDb != settings_.expectedPeakDb || settings.basis != settings_.basis;
        if (fresh && settings_.on && settings_.album != 0
            && (!guess() || meter_.seconds() >= kAlbumSeconds))
            run_ = {settings_.album, estimate(), peakDb()};
        settings_ = settings;
        if (rebased) start();
        if (fresh || on) {
            meter_.reset();
            skip_ = fresh ? skipFrames_ : 0;   // the end of the track before
        }
        updateGoal(rebased || retarget);
    }
    void setBypass(bool bypass) {
        if (bypass_ == bypass) return;
        bypass_ = bypass;
        updateGoal(true);
    }

    void process(float* buf, std::size_t frames) {
        if (!settings_.on && gain_ == 1.0) return;
        const bool measuring = settings_.on && settings_.track != 0;
        for (std::size_t f = 0; f < frames; ++f, buf += 2) {
            if (measuring) {
                if (skip_ > 0) --skip_;
                else if (meter_.process(buf)) updateGoal(false);
            }
            if (gain_ != goal_) {
                gain_ += (bypass_ ? quickA_ : glideA_) * (goal_ - gain_);
                if (std::fabs(goal_ - gain_) < 1.0e-6) gain_ = goal_;
            }
            buf[0] = static_cast<float>(buf[0] * gain_);
            buf[1] = static_cast<float>(buf[1] * gain_);
        }
    }

    double gainDb() const { return 20.0 * std::log10(gain_); }
    TrackLevel level() const {
        if (settings_.track == 0 || meter_.seconds() == 0.0) return {settings_.track, settings_.album};
        return {settings_.track, settings_.album, meter_.loudness(), meter_.peakDb(), meter_.seconds()};
    }

private:
    // `now`: at once rather than at the drift rate.
    void updateGoal(bool now) {
        if (settings_.on && settings_.track != 0) {
            const double wanted = wantedDb();
            goalDb_ = now ? wanted : std::clamp(wanted, goalDb_ - 0.1 * kDownDbPerSecond, goalDb_ + 0.1 * kUpDbPerSecond);
        } else if (!settings_.on) {
            goalDb_ = 0.0;
        }
        goal_ = bypass_ || goalDb_ == 0.0 ? 1.0 : std::pow(10.0, goalDb_ / 20.0);
    }

    bool guess() const {
        return settings_.basis == TrackGainSettings::kGuess || settings_.basis == TrackGainSettings::kLike;
    }

    // Where the estimate starts, and what it cannot fall below.
    void start() {
        const bool following = settings_.album != 0 && run_.album == settings_.album;
        from_ = !following ? settings_.expected : guess() ? run_.loudest : std::max(run_.loudest, settings_.expected);
        floor_ = settings_.album == 0 ? -1.0e3 : guess() && !following ? from_ - kAlbumFloorDb : from_;
        fromPeakDb_ = following ? std::max(run_.peakDb, settings_.expectedPeakDb) : settings_.expectedPeakDb;
    }

    // LUFS, of the track or of the loudest one of its album.
    double estimate() const {
        if (settings_.basis == TrackGainSettings::kTrack || meter_.seconds() == 0.0) return from_;
        const double weight = meter_.loudness() > from_ ? kLouderSeconds
                            : settings_.basis == TrackGainSettings::kLike ? kQuieterLikeSeconds : kQuieterSeconds;
        return std::max(floor_, (weight * from_ + meter_.seconds() * meter_.loudness()) / (weight + meter_.seconds()));
    }
    double peakDb() const { return std::max(fromPeakDb_, meter_.peakDb()); }

    double wantedDb() const {
        const double target = settings_.target + (settings_.album != 0 ? kAlbumDb : 0.0);
        return std::clamp(target - estimate(), -kMaxCutDb, std::clamp(-kPeakRoomDb - peakDb(), 0.0, kMaxBoostDb));
    }

    struct Run { uint64_t album = 0; double loudest = 0.0, peakDb = -120.0; };
    ProgrammeLoudness meter_;
    TrackGainSettings settings_;
    Run run_;   // the album last heard, as far as it was
    double from_ = -12.0, floor_ = -1.0e3, fromPeakDb_ = -120.0;
    bool bypass_ = false;
    std::size_t skip_ = 0, skipFrames_ = 48000;
    double gain_ = 1.0, goal_ = 1.0, goalDb_ = 0.0, glideA_ = 0.0002, quickA_ = 0.004;
};

} // namespace roomcut

#endif // ROOMCUT_TRACK_GAIN_HPP
