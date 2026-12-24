/*
 * RoomSim.hpp — optional virtual room for headphone listening.
 *
 * Headphone playback is anechoic: the signal reaches the ears with no room
 * around it, which is why a mix can stay stuck "inside the head". Adding a
 * small, plausible room restores the reflection cues that externalisation
 * relies on. Two stages, both long-established public techniques:
 *
 *   1. Early reflections — an image-source model of a rectangular room
 *      (Allen & Berkley, JASA 65(4), 1979). Reflection times, levels and
 *      directions come from the room geometry and a Sabine absorption
 *      coefficient, not from a synthetic pattern. The listener sits a little
 *      off the room's centre line: dead on it the two ears would get the same
 *      reflections of anything panned to the middle, which widens nothing and
 *      combs both ears alike. Reflections from the front are turned down by
 *      9 dB, since they colour the direct sound they arrive with; that trim is
 *      from the best rated profile of a renderer comparison (arXiv 2612.06005,
 *      2026).
 *   2. Late tail — a feedback delay network (Stautner & Puckette, CMJ 1982;
 *      Jot & Chaigne, AES 90, 1991): eight delay lines, a Householder
 *      feedback matrix, per-line gains that set the decay time and a one-pole
 *      damping filter that shortens the top end the way a real room does.
 *
 * Everything here is computed from those published models; no third-party code
 * or data is used.
 *
 * Safety rules this stage keeps (they are covered by core/tests/test_roomsim.cpp):
 *   - Off is bit-identical: an inactive RoomSim never touches the samples.
 *   - The wet level only moves along a 20 ms ramp, and a room change waits for
 *     the ramp to reach zero before it swaps tables, so switching cannot click.
 *   - The send is high-passed, so the room never muddies the bass.
 *   - Feedback states are denormal-flushed and the decay is strictly < 1.
 *   - prepare() owns every allocation; processFrame() allocates nothing.
 *   - The room runs at 40-64 kHz whatever the stream; its delays give back what
 *     the resamplers take. Every delay is longer than kAhead frames, so the room
 *     is computed kAhead frames at a time without adding any latency.
 *
 * It runs after the chain's dry path and before the limiter, so the extra
 * reverb energy still passes the brickwall safety stage.
 *
 * Speakers get a different room, not the same one turned down. A listener on
 * speakers already sits in a real room, and its early reflections are real: a
 * second set of synthetic ones lands in the same few milliseconds and combs
 * against them. So the speaker profile drops the reflection stage entirely and
 * plays only the late, diffuse field — quieter, later and darker, so it reads
 * as the space around the speakers rather than a second room in front of them.
 */
#ifndef ROOMCUT_ROOM_SIM_HPP
#define ROOMCUT_ROOM_SIM_HPP

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "IntegerResampler.hpp"

namespace roomcut {

class RoomSim {
public:
    // Room ids. 0 = off; 1..3 index kRooms below.
    static constexpr int kOff = 0;
    static constexpr int kStudio = 1;
    static constexpr int kLiving = 2;
    static constexpr int kHall = 3;

    static constexpr std::size_t kNumRooms = 3;
    // Reflection count is a sound-quality choice, not just a cost one: a sparse
    // set combs a steady tone (a handful of fixed delays adding in and out of
    // phase), while a denser one averages out the way a real room does.
    static constexpr std::size_t kMaxTaps = 24;   // early reflections kept per side
    static constexpr std::size_t kLines = 8;      // FDN delay lines

    void prepare(double fs) {
        streamFs_ = fs > 0.0 ? fs : 48000.0;
        factor_ = std::clamp<std::size_t>(static_cast<std::size_t>(std::lround(streamFs_ / 48000.0)), 1,
                                          integer_resampler::kMaxFactor);
        if (streamFs_ / static_cast<double>(factor_) > 64000.0 && factor_ < integer_resampler::kMaxFactor) ++factor_;
        fs_ = streamFs_ / static_cast<double>(factor_);
        down_.prepare(streamFs_, factor_, 2);
        up_.prepare(streamFs_, factor_, 2);
        resamplerDelay_ = factor_ > 1 ? (down_.delayFrames() + up_.delayFrames() + factor_ / 2) / factor_ : 0;
        // 20 ms wet ramp: long enough to be inaudible, short enough that a room
        // change feels immediate.
        rampStep_ = 1.0 / std::max(1.0, streamFs_ * 0.020);
        // First-order high-pass on the send (~180 Hz). Bass carries most of the
        // energy and nothing useful for externalisation; keeping it out of the
        // room is what stops the "muddy" complaint.
        sendHpA_ = static_cast<float>(1.0 / (1.0 + 2.0 * kPi * kSendHighpassHz / fs_));

        predelay_.assign(static_cast<std::size_t>(std::lround(fs_ * kMaxPredelaySec)) + 2, 0.0f);
        erLen_ = static_cast<std::size_t>(std::lround(fs_ * kMaxErSec)) + 2;
        erL_.assign(erLen_, 0.0f);
        erR_.assign(erLen_, 0.0f);

        std::size_t longestLine = 0;
        for (std::size_t r = 0; r < kNumRooms; ++r)
            for (std::size_t i = 0; i < kLines; ++i)
                longestLine = std::max(longestLine,
                    static_cast<std::size_t>(std::lround(fs_ * kRooms[r].lineMs[i] * 0.001)));
        lineLen_ = longestLine + 2;
        for (std::size_t i = 0; i < kLines; ++i) lines_[i].assign(lineLen_, 0.0f);

        buildRooms();
        activeRoom_ = -1;
        requestedRoom_ = -1;
        reset();
    }

    // type: 0 = off, 1 = Studio, 2 = Living Room, 3 = Hall.
    // amount: 0..100; 50 is the room's reference level, 100 is twice that
    // amplitude. Anything outside the table turns the stage off.
    // headphone: false selects the speaker profile (late field only, see above).
    void setParams(int type, double amount, bool headphone = true) {
        const int room = (type >= kStudio && type <= kHall) ? type : kOff;
        amount_ = std::min(200.0, std::max(0.0, amount));
        // Amount 0 is the same thing as off: stop feeding the room so it costs
        // nothing rather than running a silent tail.
        requestedRoom_ = (room == kOff || amount_ <= 0.0) ? -1 : room - 1;
        requestedHeadphone_ = headphone;
        const auto& spec = rooms_[static_cast<std::size_t>(std::max(requestedRoom_, 0))];
        wetTarget_ = requestedRoom_ < 0
            ? 0.0
            : (headphone ? spec.wetLin : spec.speakerWetLin) * amountScale(spec.amountCeiling);
    }

    // Amount 50 is the room's reference level and stays exactly that. Below it
    // the slider is linear down to silence; above it the curve flattens toward
    // the room's ceiling, so the top of the slider adds space instead of comb.
    double amountScale(double ceiling) const {
        if (amount_ <= 50.0) return amount_ / 50.0;
        const double over = std::min(1.0, (amount_ - 50.0) / 50.0);
        return 1.0 + (ceiling - 1.0) * std::pow(over, 0.7);
    }

    void reset() {
        silence();
        // Ramp state is deliberately preserved: reset() is also called on a
        // sample-rate change, where the caller re-applies the parameters.
        wetCur_ = 0.0;
        sendIn_ = 1.0;
        midStream_ = false;
    }

    // Starts the room over in the middle of a programme, while nobody hears it:
    // the signal that drives it is about to jump.
    void restart() {
        if (activeRoom_ < 0) return;
        silence();
        sendIn_ = 0.0;
    }

    // The room added to the signal that drives it.
    inline void processFrame(float* frame, std::size_t channels) {
        if (channels < 2) return;
        double wetL = 0.0, wetR = 0.0;
        // Fully idle: leave the samples untouched so "off" is bit-identical.
        if (!render(frame[0], frame[1], wetL, wetR)) return;
        frame[0] = static_cast<float>(static_cast<double>(frame[0]) + wetL);
        frame[1] = static_cast<float>(static_cast<double>(frame[1]) + wetR);
    }

    // True while there is no room, in place of a block of render() calls.
    bool rest() {
        if (activeRoom_ >= 0 || wetCur_ > 0.0 || requestedRoom_ >= 0) return false;
        midStream_ = true;
        return true;
    }

    // The room alone, for a caller that places it itself. False while there is
    // none; wetL/wetR are then left as they were.
    inline bool render(double left, double right, double& wetL, double& wetR) {
        if (activeRoom_ < 0 && wetCur_ <= 0.0) {
            if (requestedRoom_ < 0) { midStream_ = true; return false; }
            sendIn_ = midStream_ ? 0.0 : 1.0;
            activeHeadphone_ = requestedHeadphone_;
            activeRoom_ = requestedRoom_;
            loadRoom(static_cast<std::size_t>(activeRoom_));
        }

        // A room change fades the current room out first; the swap happens at
        // silence, so no tail is ever cut mid-level. Switching between the
        // headphone and speaker profiles is the same kind of change.
        const bool sameProfile = requestedRoom_ == activeRoom_ && requestedHeadphone_ == activeHeadphone_;
        const double target = sameProfile ? wetTarget_ : 0.0;
        // A fixed linear step (full scale in 20 ms) always reaches the target
        // exactly — an exponential approach would never hit zero, so a room
        // swap could never complete.
        if (wetCur_ < target)      wetCur_ = std::min(target, wetCur_ + rampStep_);
        else if (wetCur_ > target) wetCur_ = std::max(target, wetCur_ - rampStep_);
        if (wetCur_ <= 0.0 && !sameProfile) {
            wetCur_ = 0.0;
            if (requestedRoom_ < 0) {
                activeRoom_ = -1;
                silence();
                return false;
            }
            activeHeadphone_ = requestedHeadphone_;
            activeRoom_ = requestedRoom_;
            loadRoom(static_cast<std::size_t>(activeRoom_));
            silence();
            sendIn_ = 0.0;
        }
        midStream_ = true;
        // The lines start out silent. Fed at full level from the middle of a
        // programme they would hold a step, and every reflection would repeat
        // it as a click well after the wet ramp is over.
        if (sendIn_ < 1.0) {
            sendIn_ = std::min(1.0, sendIn_ + rampStep_);
            left *= sendIn_;
            right *= sendIn_;
        }

        if (factor_ == 1) {
            step(static_cast<float>(left), static_cast<float>(right), out_[0][0], out_[1][0]);
        } else {
            const float in[2] = {static_cast<float>(left), static_cast<float>(right)};
            const float* read[2] = {&in[0], &in[1]};
            float low[2];
            if (down_.push(read, low)) {
                step(low[0], low[1], low[0], low[1]);
                const float* from[2] = {&low[0], &low[1]};
                float* to[2] = {out_[0], out_[1]};
                up_.process(from, to, 1);
                phase_ = 0;
            }
        }
        wetL = wetCur_ * out_[0][phase_];
        wetR = wetCur_ * out_[1][phase_];
        if (factor_ > 1) ++phase_;
        return true;
    }

    // True while the stage is audible (used by tests and diagnostics).
    bool active() const { return activeRoom_ >= 0 || wetCur_ > 0.0; }
    double wetGain() const { return wetCur_; }

private:
    // One reflection: when and how loud it reaches each ear. The far ear's
    // delay includes the interaural time difference.
    struct Tap {
        std::size_t delayL = 0, delayR = 0;   // samples
        double gainL = 0.0, gainR = 0.0;
    };
    using TapTable = std::array<std::array<Tap, kMaxTaps>, 2>;   // left speaker, right speaker

    struct RoomSpec {
        double lx, ly, lz;        // room dimensions, m
        double rt60;              // broadband decay time, s
        double srcDist;           // virtual speaker distance, m
        double predelayMs;
        double wetDb;             // reverb-to-direct level at amount = 50
        double dampHz;            // one-pole damping cutoff in the tail
        double lateFrac;          // share of the wet energy carried by the tail
        // Speaker profile (late field only): its own level, how far behind the
        // direct sound it starts, and how much darker it is. Kept per room so
        // the three rooms are as distinct on speakers as they are on headphones.
        double speakerWetScale;
        double speakerPredelayMs;
        double speakerDampScale;
        // How far past the reference level the Amount slider may push this room.
        // Past a point more wet stops sounding like more space and starts
        // sounding like comb filtering against the dry signal — measured as
        // third-octave ripple, and the bigger the room the sooner it happens.
        double amountCeiling;
        double lineMs[kLines];    // FDN delay lengths
    };

    // Three rooms that have to sound like three different places, not three
    // settings of one. Every cue a listener uses to size a room is pulled apart
    // between them: how long the first reflection takes to arrive (predelay),
    // how long the tail runs, how much of the sound is room rather than source,
    // how fast the top end dies, and how much of the energy is late rather than
    // early. Studio stays the conservative default — the smallest simulated room
    // is the least likely to fight the listener's real one.
    static constexpr RoomSpec kRooms[kNumRooms] = {
        // Studio — small, tight, close. Mostly early reflections.
        {4.5, 3.6, 2.8, 0.22, 1.8, 3.0, -15.0, 7000.0, 0.35,
         0.60, 6.0, 0.85, 1.80,
         {19.0, 23.0, 29.0, 31.0, 37.0, 41.0, 43.0, 47.0}},
        // Living Room — clearly bigger: tail 2.5x longer, audibly wetter, darker.
        {7.0, 5.5, 2.8, 0.55, 2.6, 12.0, -12.5, 4500.0, 0.60,
         0.85, 14.0, 0.70, 1.50,
         {29.0, 37.0, 43.0, 53.0, 59.0, 67.0, 71.0, 79.0}},
        // Hall — a big space where the tail dominates and arrives well behind.
        {24.0, 16.0, 11.0, 1.70, 6.0, 26.0, -11.0, 3000.0, 0.78,
         1.15, 28.0, 0.55, 1.30,
         {53.0, 67.0, 79.0, 89.0, 101.0, 113.0, 127.0, 139.0}},
    };

    struct RoomTables {
        TapTable taps{};
        std::size_t tapCount = 0;
        std::array<std::size_t, kLines> lineSamples{};
        std::array<double, kLines> lineGain{};
        std::size_t predelaySamples = 1;
        std::size_t speakerPredelaySamples = 1;
        double dampA = 0.5;
        double speakerDampA = 0.5;
        double speakerWetLin = 0.0;
        double erWeight = 0.7071067811865476;   // energy split, er² + late² = 1
        double lateWeight = 0.7071067811865476;
        double lateNorm = 1.0;                  // makes the tail unit-energy
        double amountCeiling = 1.5;             // how far past reference Amount may go
        double wetLin = 0.0;                    // reverb-to-direct amplitude
    };

    static constexpr double kPi = 3.14159265358979323846;
    static constexpr double kSpeedOfSound = 343.0;       // m/s, 20 °C
    static constexpr double kHeadRadius = 0.0875;        // m (Woodworth ITD)
    static constexpr double kSendHighpassHz = 180.0;
    static constexpr double kListenerAcross = 0.45;      // of the room's width; 0.5 is the centre line
    static constexpr double kFrontReflectionGain = 0.35; // -9 dB within 60 degrees of straight ahead
    static constexpr double kMaxPredelaySec = 0.040;   // 26 ms Hall + the speaker offset
    static constexpr double kMaxErSec = 0.100;           // longest reflection kept
    static constexpr float kLineInScale = 0.35355339059327373f;  // 1/sqrt(8)
    static constexpr double kLineOutScale = 0.5;                 // 1/sqrt(4)

    static constexpr std::size_t kAhead = 32;

    static float flush(float v) { return std::fabs(v) < 1.0e-20f ? 0.0f : v; }

    // One frame of the room's own rate.
    inline void step(float left, float right, float& outL, float& outR) {
        if (aheadAt_ >= ahead_) renderAhead();
        // Send: high-passed, so only the band that carries directional and
        // envelopment cues drives the room.
        const float hpL = sendHpA_ * (sendHpYL_ + left - sendHpXL_);
        sendHpXL_ = left; sendHpYL_ = hpL;
        const float hpR = sendHpA_ * (sendHpYR_ + right - sendHpXR_);
        sendHpXR_ = right; sendHpYR_ = hpR;
        erL_[erWrite_] = hpL;
        erR_[erWrite_] = hpR;
        erWrite_ = erWrite_ + 1 < erLen_ ? erWrite_ + 1 : 0;
        // The late tail has one mono send.
        predelay_[predelayWrite_] = (hpL + hpR) * 0.5f;
        predelayWrite_ = predelayWrite_ + 1 < predelay_.size() ? predelayWrite_ + 1 : 0;
        outL = aheadL_[aheadAt_];
        outR = aheadR_[aheadAt_];
        ++aheadAt_;
    }

    // Calls use(offset, source, count) for `count` samples of a ring that start
    // `delay` samples before `write`.
    template <class Use>
    static inline void span(const std::vector<float>& ring, std::size_t write, std::size_t delay, std::size_t count, Use use) {
        const std::size_t from = write >= delay ? write - delay : write + ring.size() - delay;
        const std::size_t whole = std::min(count, ring.size() - from);
        use(std::size_t{0}, ring.data() + from, whole);
        if (whole < count) use(whole, ring.data(), count - whole);
    }

    // The next ahead_ frames of the room, all from samples already written.
    void renderAhead() {
        const std::size_t n = ahead_;
        aheadAt_ = 0;
        float earlyL[kAhead] = {}, earlyR[kAhead] = {};
        if (erWeight_ > 0.0f) {
            // Early reflections, one table per virtual speaker.
            auto add = [&](const std::vector<float>& ring, std::size_t delay, float gain, float* out) {
                span(ring, erWrite_, delay, n, [out, gain](std::size_t at, const float* from, std::size_t count) {
                    float* __restrict to = out + at;
                    for (std::size_t k = 0; k < count; ++k) to[k] += gain * from[k];
                });
            };
            for (std::size_t side = 0; side < 2; ++side) {
                const auto& ring = side == 0 ? erL_ : erR_;
                for (std::size_t t = 0; t < tapCount_; ++t) {
                    const Tap& tap = taps_[side][t];
                    add(ring, tap.delayL, static_cast<float>(tap.gainL), earlyL);
                    add(ring, tap.delayR, static_cast<float>(tap.gainR), earlyR);
                }
            }
            // Walls absorb the top end on every bounce. One filter on the bus
            // stands in for that (cheaper than filtering each reflection) and it
            // also takes the edge off the comb the discrete taps would leave.
            for (std::size_t k = 0; k < n; ++k) {
                earlyL[k] = erLpL_ += dampA_ * (earlyL[k] - erLpL_);
                earlyR[k] = erLpR_ += dampA_ * (earlyR[k] - erLpR_);
            }
        }

        // Late tail: the lines are read out in two interleaved groups so the
        // tail is decorrelated between the ears.
        float send[kAhead], read[kLines][kAhead], state[kAhead][kLines];
        span(predelay_, predelayWrite_, predelaySamples_, n, [&send](std::size_t at, const float* from, std::size_t count) {
            for (std::size_t k = 0; k < count; ++k) send[at + k] = from[k] * kLineInScale;
        });
        for (std::size_t i = 0; i < kLines; ++i) {
            float* to = read[i];
            const float gain = lineGain_[i];
            span(lines_[i], lineWrite_, lineSamples_[i], n, [to, gain](std::size_t at, const float* from, std::size_t count) {
                for (std::size_t k = 0; k < count; ++k) to[at + k] = from[k] * gain;
            });
        }
        for (std::size_t k = 0; k < n; ++k) {
            float* now = state[k];
            for (std::size_t i = 0; i < kLines; ++i) now[i] = read[i][k];
            for (std::size_t i = 0; i < kLines; ++i) damp_[i] = flush(damp_[i] + dampA_ * (now[i] - damp_[i]));   // HF damping
            for (std::size_t i = 0; i < kLines; ++i) now[i] = damp_[i];
            const float even = (now[0] + now[2]) + (now[4] + now[6]), odd = (now[1] + now[3]) + (now[5] + now[7]);
            aheadL_[k] = erWeight_ * earlyL[k] + lateWeight_ * even;
            aheadR_[k] = erWeight_ * earlyR[k] + lateWeight_ * odd;
            // Householder feedback matrix: y_i = (2/N)·Σx − x_i. Unitary, so the
            // decay is set purely by the per-line gains and the network cannot
            // build up energy on its own.
            const float mixed = (even + odd) * (2.0f / static_cast<float>(kLines));
            for (std::size_t i = 0; i < kLines; i += 2) {
                now[i] = mixed - now[i] + send[k];
                now[i + 1] = mixed - now[i + 1] - send[k];
            }
        }
        const std::size_t whole = std::min(n, lineLen_ - lineWrite_);
        for (std::size_t i = 0; i < kLines; ++i) {
            float* line = lines_[i].data();
            for (std::size_t k = 0; k < whole; ++k) line[lineWrite_ + k] = state[k][i];
            for (std::size_t k = whole; k < n; ++k) line[k - whole] = state[k][i];
        }
        lineWrite_ = lineWrite_ + n < lineLen_ ? lineWrite_ + n : lineWrite_ + n - lineLen_;
    }

    // Woodworth's frequency-independent ITD for a sphere: the extra path the
    // far ear adds for a source at azimuth |az|.
    static double itdSeconds(double azRad) {
        const double a = std::min(std::fabs(azRad), kPi * 0.5);
        return (kHeadRadius / kSpeedOfSound) * (a + std::sin(a));
    }

    void buildRooms() {
        for (std::size_t r = 0; r < kNumRooms; ++r) buildRoom(r);
    }

    void buildRoom(std::size_t r) {
        const RoomSpec& s = kRooms[r];
        RoomTables& t = rooms_[r];

        // Sabine: RT60 = 0.161·V / (S·α) → the absorption that produces the
        // room's decay time, and with it the wall reflection coefficient.
        const double volume = s.lx * s.ly * s.lz;
        const double surface = 2.0 * (s.lx * s.ly + s.lx * s.lz + s.ly * s.lz);
        const double alpha = std::min(0.9, std::max(0.02, 0.161 * volume / (surface * s.rt60)));
        const double beta = std::sqrt(1.0 - alpha);

        // Listener a third of the way into the room, virtual speakers at ±30°.
        const double listener[3] = {s.lx * kListenerAcross, s.ly * 0.35, 1.2};
        t.tapCount = kMaxTaps;
        for (std::size_t side = 0; side < 2; ++side)
            t.tapCount = std::min(t.tapCount, reflections(s, beta, listener, side == 0 ? -1.0 : 1.0, t.taps[side]));

        // Normalise the reflection set to unit energy per speaker, and equally
        // between the ears. The taps sit at distinct delays, so their
        // contributions are uncorrelated and the energies add; after this the
        // wet level below means exactly "reverb relative to the direct sound",
        // independent of how many reflections a room produced, and a room never
        // leans to one side.
        double energyL = 0.0, energyR = 0.0;
        for (const auto& table : t.taps)
            for (std::size_t i = 0; i < t.tapCount; ++i) {
                energyL += table[i].gainL * table[i].gainL;
                energyR += table[i].gainR * table[i].gainR;
            }
        for (auto& table : t.taps)
            for (std::size_t i = 0; i < t.tapCount; ++i) {
                table[i].gainL *= energyL > 0.0 ? 1.0 / std::sqrt(energyL) : 0.0;
                table[i].gainR *= energyR > 0.0 ? 1.0 / std::sqrt(energyR) : 0.0;
            }

        for (std::size_t i = 0; i < kLines; ++i) {
            const std::size_t n = std::max<std::size_t>(
                1, static_cast<std::size_t>(std::lround(fs_ * s.lineMs[i] * 0.001)));
            t.lineSamples[i] = n;
            // Per-line gain for the target decay: −60 dB after rt60 seconds.
            const double seconds = static_cast<double>(n) / fs_;
            t.lineGain[i] = std::min(0.9999, std::pow(10.0, -3.0 * seconds / s.rt60));
        }
        t.predelaySamples = earlier(static_cast<std::size_t>(std::lround(fs_ * s.predelayMs * 0.001)));
        t.dampA = 1.0 - std::exp(-2.0 * kPi * std::min(s.dampHz, fs_ * 0.45) / fs_);
        t.speakerPredelaySamples = earlier(static_cast<std::size_t>(std::lround(fs_ * s.speakerPredelayMs * 0.001)));
        t.speakerDampA = 1.0 - std::exp(
            -2.0 * kPi * std::min(s.dampHz * s.speakerDampScale, fs_ * 0.45) / fs_);
        t.erWeight = std::sqrt(1.0 - s.lateFrac);
        t.lateWeight = std::sqrt(s.lateFrac);
        t.wetLin = std::pow(10.0, s.wetDb / 20.0);
        t.speakerWetLin = t.wetLin * s.speakerWetScale;   // after wetLin, not before
        t.amountCeiling = s.amountCeiling;
        // The tail's own gain depends on the line lengths and the decay time,
        // so it is measured rather than guessed: run the network's impulse
        // response once here (prepare time, never on the render thread) and
        // scale it to unit energy at 48 kHz, the same in-band gain at any rate.
        const double lateEnergy = measureLateEnergy(t, s.rt60) * fs_ / 48000.0;
        t.lateNorm = lateEnergy > 0.0 ? 1.0 / std::sqrt(lateEnergy) : 0.0;
    }

    // The strongest reflections of one virtual speaker (`side` -1 left, +1
    // right). Returns how many there are.
    std::size_t reflections(const RoomSpec& s, double beta, const double (&listener)[3], double side,
                            std::array<Tap, kMaxTaps>& taps) const {
        const double source[3] = {
            listener[0] + side * s.srcDist * 0.5,         // sin(30°)
            listener[1] + s.srcDist * 0.8660254037844387, // cos(30°)
            listener[2]};

        struct Candidate { double delaySec; double gain; double az; };
        Candidate found[512];
        std::size_t count = 0;
        const double maxDelay = kMaxErSec;

        // Image sources up to third order. Mirroring along an axis flips the
        // coordinate and multiplies the amplitude by the wall coefficient.
        for (int kx = -3; kx <= 3; ++kx) {
            for (int ky = -3; ky <= 3; ++ky) {
                for (int kz = -3; kz <= 3; ++kz) {
                    const int order = std::abs(kx) + std::abs(ky) + std::abs(kz);
                    if (order == 0 || order > 3) continue;
                    const double img[3] = {
                        mirror(source[0], s.lx, kx),
                        mirror(source[1], s.ly, ky),
                        mirror(source[2], s.lz, kz)};
                    const double dx = img[0] - listener[0];
                    const double dy = img[1] - listener[1];
                    const double dz = img[2] - listener[2];
                    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (dist < 1.0e-3) continue;
                    const double delaySec = (dist - s.srcDist) / kSpeedOfSound;
                    if (delaySec <= 0.0 || delaySec > maxDelay) continue;
                    // Level relative to the direct sound: spherical spreading
                    // plus one wall coefficient per reflection.
                    const double az = std::atan2(dx, dy);  // 0 = front, + = right
                    const double front = std::fabs(az) < kPi / 3.0 ? kFrontReflectionGain : 1.0;
                    const double gain = front * (s.srcDist / dist) * std::pow(beta, order);
                    if (gain < 0.02) continue;
                    if (count < 512) {
                        found[count].delaySec = delaySec;
                        found[count].gain = gain;
                        found[count].az = az;
                        ++count;
                    }
                }
            }
        }

        // Keep the strongest reflections; they are the ones that carry the cue.
        std::sort(found, found + count,
                  [](const Candidate& a, const Candidate& b) { return a.gain > b.gain; });
        const std::size_t kept = std::min(count, kMaxTaps);
        for (std::size_t i = 0; i < kept; ++i) {
            const Candidate& c = found[i];
            // Constant-power lateral placement; the far ear also gets the ITD.
            const double pan = std::sin(c.az);
            const double gNear = std::sqrt(0.5 * (1.0 + std::fabs(pan)));
            const double gFar = std::sqrt(0.5 * (1.0 - std::fabs(pan)));
            const double base = std::lround(c.delaySec * fs_);
            const double itd = std::lround(itdSeconds(c.az) * fs_);
            const std::size_t dNear = clampDelay(static_cast<std::size_t>(base));
            const std::size_t dFar = clampDelay(static_cast<std::size_t>(base + itd));
            const bool fromRight = pan >= 0.0;
            taps[i].delayL = fromRight ? dFar : dNear;
            taps[i].delayR = fromRight ? dNear : dFar;
            taps[i].gainL = (fromRight ? gFar : gNear) * c.gain;
            taps[i].gainR = (fromRight ? gNear : gFar) * c.gain;
        }
        return kept;
    }

    // Offline probe of the FDN, using the same arithmetic as renderAhead().
    // Runs on the prepare path and leaves the delay lines zeroed.
    double measureLateEnergy(const RoomTables& t, double rt60) {
        for (auto& line : lines_) std::fill(line.begin(), line.end(), 0.0f);
        std::array<float, kLines> damp{};
        std::size_t write = 0;
        const std::size_t n = static_cast<std::size_t>(fs_ * (rt60 * 1.5 + 0.1));
        const float a = static_cast<float>(t.dampA);
        double total = 0.0;
        for (std::size_t s = 0; s < n; ++s) {
            const float send = s == 0 ? kLineInScale : 0.0f;
            float read[kLines];
            float even = 0.0f, odd = 0.0f;
            for (std::size_t i = 0; i < kLines; ++i) {
                const std::size_t d = t.lineSamples[i], idx = write >= d ? write - d : write + lineLen_ - d;
                damp[i] = flush(damp[i] + a * (lines_[i][idx] * static_cast<float>(t.lineGain[i]) - damp[i]));
                read[i] = damp[i];
                (i % 2 == 0 ? even : odd) += read[i];
            }
            const float mixed = (even + odd) * (2.0f / static_cast<float>(kLines));
            for (std::size_t i = 0; i < kLines; ++i) lines_[i][write] = mixed - read[i] + (i % 2 == 0 ? send : -send);
            write = write + 1 < lineLen_ ? write + 1 : 0;
            total += (even * even + odd * odd) * 0.5 * kLineOutScale * kLineOutScale;
        }
        for (auto& line : lines_) std::fill(line.begin(), line.end(), 0.0f);
        return total;
    }

    static double mirror(double coord, double length, int k) {
        // Even k: the source translated by whole rooms. Odd k: its reflection.
        return (k % 2 == 0) ? (k * length + coord) : ((k + 1) * length - coord);
    }

    // A delay of the room, less what the resamplers already add.
    std::size_t earlier(std::size_t d) const { return std::max<std::size_t>(d, resamplerDelay_ + 1) - resamplerDelay_; }
    std::size_t clampDelay(std::size_t d) const { return std::min(earlier(d), erLen_ - 1); }

    void loadRoom(std::size_t r) {
        const RoomTables& t = rooms_[r];
        taps_ = t.taps;
        tapCount_ = t.tapCount;
        lineSamples_ = t.lineSamples;
        for (std::size_t i = 0; i < kLines; ++i) lineGain_[i] = static_cast<float>(t.lineGain[i]);
        if (activeHeadphone_) {
            dampA_ = static_cast<float>(t.dampA);
            predelaySamples_ = std::min(t.predelaySamples, predelay_.size() - 1);
            erWeight_ = static_cast<float>(t.erWeight);
            lateWeight_ = static_cast<float>(t.lateWeight * t.lateNorm * kLineOutScale);
        } else {
            // Speakers: no synthetic early reflections (the real room owns those),
            // the whole wet signal is the late field, it starts later so it sits
            // behind the direct sound, and it is darker.
            dampA_ = static_cast<float>(t.speakerDampA);
            predelaySamples_ = std::min(t.speakerPredelaySamples, predelay_.size() - 1);
            erWeight_ = 0.0f;
            lateWeight_ = static_cast<float>(t.lateNorm * kLineOutScale);
        }
        std::size_t shortest = std::min(kAhead, predelaySamples_);
        for (const std::size_t delay : lineSamples_) shortest = std::min(shortest, delay);
        if (erWeight_ > 0.0f)
            for (const auto& table : taps_)
                for (std::size_t t = 0; t < tapCount_; ++t) shortest = std::min({shortest, table[t].delayL, table[t].delayR});
        ahead_ = std::max<std::size_t>(shortest, 1);
        aheadAt_ = ahead_;
    }

    // Clear the audible state without touching the ramp (used at a room swap,
    // which only happens while the wet level is exactly zero).
    void silence() {
        std::fill(predelay_.begin(), predelay_.end(), 0.0f);
        std::fill(erL_.begin(), erL_.end(), 0.0f);
        std::fill(erR_.begin(), erR_.end(), 0.0f);
        for (auto& line : lines_) std::fill(line.begin(), line.end(), 0.0f);
        damp_.fill(0.0f);
        lineWrite_ = predelayWrite_ = erWrite_ = 0;
        erLpL_ = erLpR_ = 0.0f;
        sendHpXL_ = sendHpYL_ = sendHpXR_ = sendHpYR_ = 0.0f;
        down_.reset();
        up_.reset();
        for (auto& channel : out_) std::fill(std::begin(channel), std::end(channel), 0.0f);
        phase_ = 0;
        aheadAt_ = ahead_;
    }

    double streamFs_ = 48000.0, fs_ = 48000.0;      // fs_ is the room's own rate
    std::size_t factor_ = 1, resamplerDelay_ = 0;
    IntegerDecimator down_;
    IntegerInterpolator up_;
    float out_[2][integer_resampler::kMaxFactor] = {};
    std::size_t phase_ = 0;
    double rampStep_ = 1.0;
    double sendIn_ = 1.0;       // fades the programme into a room that just started
    bool midStream_ = false;    // frames have passed since reset()
    float sendHpA_ = 0.99f;
    float sendHpXL_ = 0.0f, sendHpYL_ = 0.0f, sendHpXR_ = 0.0f, sendHpYR_ = 0.0f;

    std::array<RoomTables, kNumRooms> rooms_{};
    int activeRoom_ = -1;       // index into rooms_, −1 = silent
    int requestedRoom_ = -1;
    bool activeHeadphone_ = true;
    bool requestedHeadphone_ = true;
    double amount_ = 50.0;
    double wetTarget_ = 0.0;
    double wetCur_ = 0.0;

    TapTable taps_{};
    std::size_t tapCount_ = 0;
    std::array<std::size_t, kLines> lineSamples_{};
    std::array<float, kLines> lineGain_{};
    std::size_t predelaySamples_ = 1;
    float dampA_ = 0.5f;
    float erWeight_ = 0.0f;
    float lateWeight_ = 0.0f;

    std::vector<float> predelay_, erL_, erR_;
    std::array<std::vector<float>, kLines> lines_{};
    std::array<float, kLines> damp_{};
    std::size_t erLen_ = 0, lineLen_ = 0;
    std::size_t predelayWrite_ = 0, erWrite_ = 0, lineWrite_ = 0;
    float erLpL_ = 0.0f, erLpR_ = 0.0f;   // reflection-bus absorption
    std::size_t ahead_ = 1, aheadAt_ = 1;
    float aheadL_[kAhead] = {}, aheadR_[kAhead] = {};
};

} // namespace roomcut

#endif // ROOMCUT_ROOM_SIM_HPP
