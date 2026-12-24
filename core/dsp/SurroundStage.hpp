/*
 * SurroundStage.hpp — renders the programme onto the speakers the listener
 * actually has, real or virtual.
 *
 * Placing the programme in space means different things on the two outputs. On
 * headphones it means virtual loudspeakers (anchored to the room while the head
 * turns, if a tracker is attached), fed by the upmix in Upmixer.hpp. On real
 * speakers it means undoing what the acoustic path between them and the ears
 * does to the sides of the mix, which is SpeakerStage.hpp; this class engages
 * it, crossfades it and hands its levels on.
 *
 * On headphones the whole stage turns with you: look left and the singer goes
 * with you, which is the main reason a mix stays "inside the head". Anchoring
 * the speakers to the room instead — the head moves, the speakers do not — is
 * what the externalisation literature finds helps most for centre-front
 * sources (Best et al., Trends in Hearing 24, 2020).
 *
 * Structure: a set of virtual loudspeakers, each rendered by VirtualSpeaker. A
 * head yaw of +psi (turning right) moves every speaker to -psi relative to the
 * head. The set depends on what is being played:
 *
 *   - A stereo pair goes to speakers at -30 and +30, the stereo standard.
 *   - An upmixed programme (see Upmixer) goes to the ITU-R BS.775 layout:
 *     5.1 places C/L/R/Ls/Rs at 0, -+30 and -+110; 7.1 moves the surrounds to
 *     -+90 and adds a back pair at -+135.
 *
 * The upmix path is what makes this stage useful without a head tracker: a
 * centre channel has nowhere to go on headphones unless something renders it as
 * a speaker standing in front of the listener.
 *
 * Level: each ear now hears BOTH speakers, the way it does in a real room, so
 * a centred signal arrives hotter than in plain headphone playback and an
 * uncorrelated pair less so (the head shadow takes back part of the sum). One
 * fixed bus gain cannot hold both at unity, so kBusGain is set from measured
 * output — halfway between the two cases — leaving about +-0.9 dB at the
 * extremes and less than that for real music.
 *
 * Engaging and disengaging ramps over 20 ms, so losing the head tracker mid
 * track fades back to ordinary playback instead of clicking.
 *
 * Real-time safe after prepare(): no allocation, no locks.
 */
#ifndef ROOMCUT_SURROUND_STAGE_HPP
#define ROOMCUT_SURROUND_STAGE_HPP

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "ChannelProbe.hpp"
#include "ExternalBed.hpp"
#include "SpeakerColour.hpp"
#include "SpeakerStage.hpp"
#include "Upmixer.hpp"
#include "VirtualSpeaker.hpp"

namespace roomcut {

class SurroundStage {
public:
    // Where the front pair stands when the listener faces forward.
    static constexpr double kBaseAngleDegrees = 30.0;
    // Measured the same way as kUpmixBusGain: halfway between the two extremes.
    // At 0.7486 a centred mix came out +0.35 dB and an uncorrelated one -1.15,
    // so the pair is centred by trimming the difference. (It moves whenever the
    // far-ear emphasis below changes — that takes level out of wide material.)
    static constexpr double kBusGain = 0.7839;
    // Head rotation is not limited. It used to stop at 60 degrees, which meant
    // the stage quietly stopped following once a listener turned further and
    // the sound no longer agreed with where their head was. A 5.1 or 7.1 layout
    // has speakers all the way round, so a full turn is exactly what it should
    // render; a stereo pair simply ends up behind the listener, which is also
    // what really happens when you turn your back on two speakers.
    // C, L, R, Ls, Rs, Lb, Rb — the widest layout this renders.
    static constexpr std::size_t kMaxSpeakers = 7;
    static constexpr double kPi = 3.14159265358979323846;

    // Angles live on (-180, 180]. A speaker turned past the rear centre line
    // comes round the other side rather than sticking against a limit.
    static double wrap180(double degrees) {
        degrees = std::fmod(degrees, 360.0);
        if (degrees > 180.0) degrees -= 360.0;
        if (degrees < -180.0) degrees += 360.0;
        return degrees;
    }
    // The upmixed path has no fixed bus gain: matchLevel() hands back exactly
    // the level that came in, whatever the programme is, which is the only way
    // "how wide" and "how loud" stay separate controls.
    // Headphones: extra attenuation of the far ear, scaled by how far to the
    // side the speaker currently stands (nothing at all straight ahead).
    //
    // The sphere model's own ILD is already realistic — measured 15.4 dB at 90
    // degrees, inside the 10-15 dB the literature reports — so this is NOT a
    // correction to the model. It is a deliberate step past it, and the reason
    // is that headphones are not a room: raw headphone stereo gives every source
    // perfect channel separation, so an accurate virtual stage lands NARROWER
    // than the thing it replaces (measured IACC 0.71 against 0.56 dry) and reads
    // as "nothing happened". This buys the contrast back. Measured at this
    // value, a 40-degree head turn moves the image 8.5 dB instead of 3.6.
    //
    // It also buys back what Surround Depth costs. Material steered to the
    // surrounds sits at -+110, where the ear difference is already near its
    // maximum, so rotating it changes almost nothing — turning Depth up used to
    // take the head-tracking cue from 7.2 dB down to 5.8. At this emphasis the
    // same setting reads 6.8 dB, so the two controls stop fighting each other.
    static constexpr double kIldEmphasisDb = 9.0;

    // --- How the surround channels are delivered -----------------------------
    //
    // NOT as two more virtual loudspeakers. That was the whole problem with the
    // first attempt: on headphones every virtual speaker reaches both ears, and
    // raw headphone stereo already has perfect channel separation, so rendering
    // 5.1 that way came out NARROWER than doing nothing (measured IACC 0.671
    // against 0.584 dry). Pushing the far-ear emphasis to 30 dB only reached
    // parity; decorrelating the surrounds made it worse (0.737); widening the
    // angles made it worse. The approach could not win, because it was trying to
    // beat infinite channel separation with a model that adds crosstalk.
    //
    // What envelopment actually needs is the opposite: energy at one ear that
    // the other ear does NOT get. So the surround bus is delivered the way a
    // room delivers late sound — a little later, a little darker, and weighted
    // towards the difference between the ears rather than their sum. Measured
    // with these values, 5.1 lands at IACC -0.03 against 0.584 dry: clearly
    // wider than no processing at all, which is what the feature promises.
    //
    // The front three (centre and the L/R pair) still go through the virtual
    // speakers, so the image in front stays where it is and keeps following the
    // listener's head. Diffuse sound does not localise anyway, which is why
    // turning Surround Depth up no longer costs the head-tracking cue.
    // The side pair and the back pair arrive at different times, which is the
    // only thing that makes 7.1 different from 5.1 here: a second, later and
    // wider layer rather than two more speakers in a place headphones cannot
    // really put them.
    static constexpr double kSurroundDelayMs = 13.0;
    static constexpr double kSurroundSkewMs = 6.5;     // right ear later than left
    static constexpr double kBackDelayMs = 23.0;
    static constexpr double kBackSkewMs = 9.0;
    static constexpr double kSurroundLowpassHz = 6000.0;
    // How hard the two ears are pushed apart. This is what buys the
    // envelopment, and on its own it would also multiply uncorrelated energy by
    // (1 + B*B)/2 — nearly 8 dB, so a decorrelated passage would jump in
    // loudness while a centred one did not. It does not, because the bus is
    // level-matched below: the same energy goes out as came in, just arranged
    // so the ears disagree about it.
    static constexpr double kSurroundSideBias = 2.2;
    static constexpr double kSurroundGain = 1.5;
    // How wide the result is and how loud it is have to be separate controls,
    // and with a fixed gain they are not: pushing the ears apart adds energy in
    // exact proportion to how much side content the programme already had, so a
    // wide passage came out 8 dB hotter than a narrow one. The stage therefore
    // hands back the level it was given — one scalar on both ears, which cannot
    // touch the spatial arrangement at all, only how loud it is. Slow enough not
    // to pump on programme, fast enough to follow a cut.
    static constexpr double kSurroundMatchSeconds = 0.25;
    void prepare(double fs) {
        fs_ = fs > 0.0 ? fs : 48000.0;
        rampStep_ = 1.0 / std::max(1.0, fs_ * 0.020);
        emphasisStep_ = 1.0 - std::exp(-1.0 / (fs_ * 0.012));
        for (auto& speaker : speaker_) speaker.prepare(fs_);
        upmix_.prepare(fs_);
        probe_.prepare(fs_);
        for (auto& colour : colour_) colour.prepare(fs_);
        delay_ = std::min<std::size_t>(kSurroundLine - 2,
                    static_cast<std::size_t>(std::lround(fs_ * kSurroundDelayMs * 0.001)));
        delaySkew_ = std::min<std::size_t>(kSurroundLine - 2,
                    static_cast<std::size_t>(std::lround(fs_ * (kSurroundDelayMs + kSurroundSkewMs) * 0.001)));
        backDelay_ = std::min<std::size_t>(kSurroundLine - 2,
                    static_cast<std::size_t>(std::lround(fs_ * kBackDelayMs * 0.001)));
        backSkew_ = std::min<std::size_t>(kSurroundLine - 2,
                    static_cast<std::size_t>(std::lround(fs_ * (kBackDelayMs + kBackSkewMs) * 0.001)));
        for (auto* line : {&line_, &lineR_, &backLine_, &backLineR_}) line->assign(backSkew_ + 2, 0.0f);
        lowA_ = 1.0 - std::exp(-2.0 * kPi * kSurroundLowpassHz / fs_);
        matchA_ = 1.0 - std::exp(-1.0 / (fs_ * kSurroundMatchSeconds));
        matchStep_ = 1.0 - std::exp(-1.0 / (fs_ * 0.05));
        external_.prepare(fs_);
        speakers_.prepare(fs_);
        speakerQuietFrames_ = static_cast<std::size_t>(fs_ * 0.1);
        computeNormalisation();
        applyYaw();
        reset();
    }

    void setHeadphone(bool headphone) {
        if (headphone == headphone_) return;
        headphone_ = headphone;
        // At once: DSPChain has the output faded out, or nothing renders. The
        // stage fades back in.
        mix_ = 0.0;
        speakerWarm_ = 0;
        speakers_.resetSurround();
        speakerQuiet_ = speakerQuietFrames_;
        applyUpmix();
        adopt();
    }
    bool headphone() const { return headphone_; }

    void setEnabled(bool on) {
        enabled_ = on;
        applyUpmix();
    }
    bool enabled() const { return enabled_; }
    bool active() const { return enabled_ || mix_ > 0.0; }

    // Which speakers to render: 0/1 keep the plain stereo pair, 2 and 3 upmix
    // the programme to 5.1 / 7.1 first. Switching is safe mid-playback — the
    // upmixer moves over from the plain front pair (see Upmixer).
    void setLayout(int layout) {
        const int wanted = layout >= Upmixer::k71 ? Upmixer::k71
                         : (layout >= Upmixer::k51 ? Upmixer::k51 : Upmixer::kOff);
        if (wanted == wanted_.layout) return;
        wanted_.layout = wanted;
        applyUpmix();
        adoptWhenQuiet();
    }
    int layout() const { return wanted_.layout; }

    // The upmix's two steering controls, 0-100 (see Upmixer).
    void setSurroundLevels(double centreWidth, double surroundDepth) {
        upmix_.setCentreWidth(centreWidth);
        upmix_.setSurroundDepth(surroundDepth);
    }

    // Ambience (spatialMode 2 on headphones, 3 on speakers). Its space is the
    // late, decorrelated room the chain adds after this stage (DSPChain::
    // surroundRoom); the stage leaves the mix itself where it was — through the
    // virtual speakers only while the head is tracked — and holds the level.
    void setAmbience(bool on) { wanted_.ambience = on; adoptWhenQuiet(); }
    bool ambience() const { return wanted_.ambience; }

    // Headphones only: the front pair through virtual speakers (head tracking)
    // rather than straight through. The upmix layouts always use them.
    void setVirtualFront(bool on) { wanted_.virtualFront = on; adoptWhenQuiet(); }

    // Speakers: what goes beside the listener, and how far apart the speakers
    // stand (see SpeakerStage).
    void setSpeakerMix(const SpeakerStage::Mix& mix) { speakers_.setMix(mix); }
    void setSpeakerHalfAngle(double degrees) { speakers_.setHalfAngle(degrees); }
    // Speakers, after processFrame(): what the listener is meant to hear, before
    // the filters that undo the acoustic crosstalk. Rooms are driven by it and
    // levels are compared with it.
    double heardLeft() const { return heardL_; }
    double heardRight() const { return heardR_; }
    // What the splitter in use has measured of the programme (SceneAdapter).
    const SceneShares& shares() const { return headphone_ ? upmix_.shares() : speakers_.shares(); }
    // Speakers, last: takes the chain's room, returns what the speakers get for
    // it and for the ambience of this frame. Silent and free while neither runs.
    inline void surround(double& left, double& right) {
        left += diffuseL_;
        right += diffuseR_;
        if (left == 0.0 && right == 0.0) {
            if (speakerQuiet_ >= speakerQuietFrames_) return;
            if (++speakerQuiet_ == speakerQuietFrames_) speakers_.resetSurround();
        } else {
            speakerQuiet_ = 0;
        }
        speakers_.surround(left, right);
    }

    // Head yaw in degrees, positive when the listener turns to the right.
    void setYawDegrees(double yaw) {
        yaw_ = std::isfinite(yaw) ? wrap180(yaw) : 0.0;
        applyYaw();
    }
    double yawDegrees() const { return yaw_; }

    // Hands the headphone upmix to a renderer outside the DSP core (see
    // ExternalBed). Call before prepare(). While one is attached the stage's
    // output is delayed by latencyFrames(), in every mode, so nothing jumps in
    // time when the bed moves between the built-in render and the external one.
    void attachBedRenderer(BedRenderer* renderer) { external_.attach(renderer); }
    // Whether the attached renderer should take the bed when it can (the
    // default). Off hands it back to the built-in render over the same fade;
    // the delay stays, so the two can be switched mid-programme.
    void setPreferExternalBed(bool prefer) { preferExternal_ = prefer; }
    std::size_t latencyFrames() const {
        return external_.latencyFrames() + upmix_.latencyFrames()
            + (!headphone_ && enabled_ ? speakers_.latencyFrames() : 0);
    }
    // The input of the last frame, at the same time as the output (after the
    // external bed's delay), for a level comparison further down the chain.
    double alignedDryLeft() const { return alignedDryL_; }
    double alignedDryRight() const { return alignedDryR_; }
    double externalBedGain() const { return external_.externalGain(); }

    // A pink-noise burst on one upmix channel instead of the programme's bed,
    // for listening tests (ChannelProbe). Heard only while the stage renders a
    // 5.1/7.1 bed for headphones; it skips the level match, so it arrives at
    // the level asked for even over silence. The time runs either way. The
    // programme already inside the diffuse bus still plays out over its first
    // 32 ms.
    void startProbe(int channel, double seconds, double levelDb) { probe_.start(channel, seconds, levelDb); }
    bool probing() const { return probe_.active(); }

    void setHeadRadiusCm(double cm) {
        for (auto& speaker : speaker_) speaker.setHeadRadiusCm(cm);
    }

    void reset() {
        adopt();
        clearBed();
        dryEnergy_ = wetEnergy_ = 0.0;
        matchGain_ = 1.0;
        upmix_.reset();
        speakers_.reset();
        speakerWarm_ = 0;
        speakerQuiet_ = speakerQuietFrames_;
        diffuseL_ = diffuseR_ = heardL_ = heardR_ = 0.0;
        probe_.stop();
        mix_ = enabled_ ? 1.0 : 0.0;
        external_.reset(shape_.layout, externalWanted());
    }

    // Nothing to render, delay or fade: processFrame() would change nothing.
    bool resting() const {
        return !active() && !external_.attached() && !probe_.active() && upmix_.resting()
            && (headphone_ || speakerQuiet_ >= speakerQuietFrames_);
    }

    inline void processFrame(float* frame, std::size_t channels) {
        if (channels < 2) return;
        if (!headphone_ && upmix_.resting() && !external_.attached() && !probe_.active()) {
            upmix_.rest();
            processSpeakers(frame);
            return;
        }
        const bool probing = probe_.active() && headphone_ && shape_.layout >= Upmixer::k51;
        UpmixFrame probe;
        if (probe_.active()) {
            probe = probe_.next();
            if (shape_.layout == Upmixer::k51) probe.backL = probe.backR = 0.0;   // no back pair to put it in
        }
        ExternalBed::Frame now;
        upmix_.process(frame[0], frame[1], now.bed, now.dryL, now.dryR);
        if (external_.attached()) external_.input(now, shape_.layout, externalWanted(), yaw_, probing ? &probe : nullptr);
        frame[0] = static_cast<float>(now.dryL);
        frame[1] = static_cast<float>(now.dryR);
        if (!headphone_) {
            processSpeakers(frame);
            return;
        }
        if (rebuilding() && mix_ <= 0.0) adopt();
        const double target = enabled_ && !rebuilding() ? 1.0 : 0.0;
        if (mix_ <= 0.0 && target > 0.0) clearBed();
        if (mix_ < target)      mix_ = std::min(target, mix_ + rampStep_);
        else if (mix_ > target) mix_ = std::max(target, mix_ - rampStep_);
        if (mix_ <= 0.0 && target == 0.0) return;   // idle: untouched samples

        const double dryL = now.dryL;
        const double dryR = now.dryR;
        alignedDryL_ = dryL;
        alignedDryR_ = dryR;

        const bool upmixing = shape_.layout >= Upmixer::k51;
        if (!upmixing && shape_.ambience) {
            // The mix stays where it is (through virtual speakers only while the
            // head is tracked); the room after the stage is the ambience.
            double wetL = dryL, wetR = dryR;
            if (shape_.virtualFront) {
                UpmixFrame pair;
                pair.frontL = wetL;
                pair.frontR = wetR;
                wetL = wetR = 0.0;
                renderBed(pair, wetL, wetR);
                wetL *= kBusGain;
                wetR *= kBusGain;
            }
            matchLevel(dryL, dryR, wetL, wetR);
            frame[0] = static_cast<float>(dryL + (wetL - dryL) * mix_);
            frame[1] = static_cast<float>(dryR + (wetR - dryR) * mix_);
            return;
        }
        double wetL = 0.0, wetR = 0.0;
        if (upmixing) {
            renderBed(probing ? probe : now.bed, wetL, wetR);
        } else {
            UpmixFrame pair;
            pair.frontL = dryL;
            pair.frontR = dryR;
            renderBed(pair, wetL, wetR);
        }
        if (external_.attached()) external_.substitute(wetL, wetR);
        if (probing) {
            frame[0] = static_cast<float>(wetL);
            frame[1] = static_cast<float>(wetR);
            return;
        }
        if (upmixing) {
            // The match owns the level on this path, so it has to be the LAST
            // thing: a fixed bus gain applied after it would simply reappear as
            // an offset (it did — a measured +1.7 dB).
            matchLevel(dryL, dryR, wetL, wetR);
        } else {
            wetL *= kBusGain;
            wetR *= kBusGain;
        }
        frame[0] = static_cast<float>(dryL + (wetL - dryL) * mix_);
        frame[1] = static_cast<float>(dryR + (wetR - dryR) * mix_);
    }

    // The headphone render of one frame of channels, before any level matching
    // or bus gain: C/L/R on their virtual speakers, the surrounds on the diffuse
    // bus. processFrame() feeds it the upmix; it is public so a single channel
    // can be driven on its own, which is how its direction is measured. With
    // the plain stereo layout only frontL/frontR are read.
    inline void renderBed(const UpmixFrame& up, double& wetL, double& wetR) {
        const bool upmixing = shape_.layout >= Upmixer::k51;
        double feed[kMaxSpeakers];
        std::size_t count = 2;
        if (upmixing) {
            feed[0] = up.centre;
            feed[1] = up.frontL;
            feed[2] = up.frontR;
            count = 3;
        } else {
            feed[0] = up.frontL;
            feed[1] = up.frontR;
        }
        for (std::size_t i = 0; i < count; ++i) {
            double l = 0.0, r = 0.0;
            speaker_[i].process(upmixing ? colour_[i].process(feed[i]) : feed[i], l, r);
            // Follow the emphasis in rather than stepping it: the speaker's own
            // azimuth glides over about 12 ms, and a gain that jumped while it
            // glided would be audible on a fast head turn.
            farL_[i] += emphasisStep_ * (farTargetL_[i] - farL_[i]);
            farR_[i] += emphasisStep_ * (farTargetR_[i] - farR_[i]);
            wetL += l * farL_[i];
            wetR += r * farR_[i];
        }
        if (upmixing) {
            double envL = 0.0, envR = 0.0;
            envelop(up.sideL, up.sideR, up.backL, up.backR, envL, envR);
            wetL += envL;
            wetR += envR;
        }
    }

private:
    // ITU-R BS.775, in the order renderBed() feeds: C, L, R, then the surrounds.
    static constexpr double kStereoAngles[2] = {-kBaseAngleDegrees, kBaseAngleDegrees};
    static constexpr double k51Angles[5] = {0.0, -kBaseAngleDegrees, kBaseAngleDegrees, -110.0, 110.0};
    static constexpr double k71Angles[7] = {0.0, -kBaseAngleDegrees, kBaseAngleDegrees,
                                            -90.0, 90.0, -135.0, 135.0};

    // Speakers. The stage delays the mix by a few milliseconds, and only while
    // it is in use: engaging it fills its spectrum first and then crossfades
    // from the undelayed signal over the usual 20 ms.
    inline void processSpeakers(float* frame) {
        const double dryL = frame[0], dryR = frame[1];
        alignedDryL_ = heardL_ = dryL;
        alignedDryR_ = heardR_ = dryR;
        diffuseL_ = diffuseR_ = 0.0;
        if (!enabled_ && mix_ <= 0.0) {
            speakerWarm_ = 0;
            return;   // idle: untouched samples
        }
        if (speakerWarm_ == 0) speakers_.resetMix();
        SpeakerStage::Output out;
        speakers_.process(dryL, dryR, out);
        const bool warm = speakerWarm_ >= speakers_.warmUpFrames();
        if (!warm) ++speakerWarm_;
        if (!enabled_)              mix_ = std::max(0.0, mix_ - rampStep_);
        else if (warm && mix_ < 1.0) mix_ = std::min(1.0, mix_ + rampStep_);
        if (mix_ == 1.0) {
            frame[0] = static_cast<float>(out.left);
            frame[1] = static_cast<float>(out.right);
            alignedDryL_ = out.dryL;
            alignedDryR_ = out.dryR;
            heardL_ = out.heardL;
            heardR_ = out.heardR;
            diffuseL_ = out.diffuseL;
            diffuseR_ = out.diffuseR;
            return;
        }
        auto blend = [this](double from, double to) { return from + (to - from) * mix_; };
        frame[0] = static_cast<float>(blend(dryL, out.left));
        frame[1] = static_cast<float>(blend(dryR, out.right));
        alignedDryL_ = blend(dryL, out.dryL);
        alignedDryR_ = blend(dryR, out.dryR);
        heardL_ = blend(dryL, out.heardL);
        heardR_ = blend(dryR, out.heardR);
        diffuseL_ = out.diffuseL * mix_;
        diffuseR_ = out.diffuseR * mix_;
    }

    // The upmix runs for headphones alone, and only while the stage renders it.
    void applyUpmix() { upmix_.setLayout(headphone_ && enabled_ ? wanted_.layout : Upmixer::kOff); }

    // The headphone render as if nothing had played through it.
    void clearBed() {
        for (std::size_t i = 0; i < kMaxSpeakers; ++i) {
            farL_[i] = farTargetL_[i];
            farR_[i] = farTargetR_[i];
        }
        for (auto& speaker : speaker_) speaker.reset();
        for (auto& colour : colour_) colour.reset();
        for (auto* line : {&line_, &lineR_, &backLine_, &backLineR_}) std::fill(line->begin(), line->end(), 0.0f);
        write_ = 0;
        lowL_ = lowR_ = 0.0;
    }

    // What the headphone render is made of. A change between kinds of render
    // waits until the stage has faded to the dry signal; 5.1 <-> 7.1 moves over
    // inside the upmix.
    struct Shape { int layout = Upmixer::kOff; bool ambience = false, virtualFront = false; };
    bool rebuilding() const {
        const bool upmixed = shape_.layout >= Upmixer::k51;
        if (upmixed != (wanted_.layout >= Upmixer::k51)) return true;
        return !upmixed && (shape_.ambience != wanted_.ambience || shape_.virtualFront != wanted_.virtualFront);
    }
    void adoptWhenQuiet() {
        if (!headphone_ || mix_ <= 0.0 || !rebuilding()) adopt();
    }
    void adopt() {
        const bool moved = shape_.layout != wanted_.layout;
        shape_ = wanted_;
        if (moved) computeNormalisation();
        applyYaw();
    }

    bool externalWanted() const {
        return preferExternal_ && headphone_ && enabled_ && shape_.layout >= Upmixer::k51 && !rebuilding();
    }

    static std::size_t speakerCount(int layout) {
        return layout >= Upmixer::k71 ? 7u : (layout >= Upmixer::k51 ? 5u : 2u);
    }

    const double* layoutAngles() const {
        return shape_.layout >= Upmixer::k71 ? k71Angles
             : (shape_.layout >= Upmixer::k51 ? k51Angles : kStereoAngles);
    }

    // The stereo pair keeps its original, separately measured balance, so head
    // tracking on a plain stereo mix renders exactly as it did before.
    void computeNormalisation() {
        const double* angles = layoutAngles();
        const std::size_t count = speakerCount(shape_.layout);
        for (auto& colour : colour_) colour.setFlat();
        if (shape_.layout < Upmixer::k51) return;
        for (std::size_t i = 0; i < count; ++i) colour_[i].setAngle(angles[i]);
    }

    void applyYaw() {
        // Turning the head right moves every speaker to the left of the head.
        const double* angles = layoutAngles();
        const std::size_t count = speakerCount(shape_.layout);
        for (std::size_t i = 0; i < count; ++i) {
            const double azimuth = wrap180(angles[i] - yaw_);
            speaker_[i].setAzimuth(azimuth);
            // How far to the side this speaker now stands: 0 dead ahead or dead
            // behind, 1 beside the listener. A centred source is never touched,
            // so a mono programme stays exactly centred.
            const double lean = std::sin(azimuth * kPi / 180.0);
            farTargetL_[i] = lean > 0.0 ? std::pow(10.0, -kIldEmphasisDb * lean / 20.0) : 1.0;
            farTargetR_[i] = lean < 0.0 ? std::pow(10.0, kIldEmphasisDb * lean / 20.0) : 1.0;
        }
    }

    // One scalar on both ears, tracking the level that came in. A scalar cannot
    // change how alike the two ears are, so every bit of the widening survives
    // and only the loudness moves.
    inline void matchLevel(double dryL, double dryR, double& wetL, double& wetR) {
        const double dry = dryL * dryL + dryR * dryR;
        const double wet = wetL * wetL + wetR * wetR;
        dryEnergy_ += matchA_ * (dry - dryEnergy_);
        wetEnergy_ += matchA_ * (wet - wetEnergy_);
        if (wetEnergy_ <= 1.0e-12) return;
        double gain = std::sqrt(dryEnergy_ / wetEnergy_);
        if (gain > 2.0) gain = 2.0;          // never turn a quiet passage up
        matchGain_ += matchStep_ * (gain - matchGain_);
        wetL *= matchGain_;
        wetR *= matchGain_;
    }

    // Late, dark, and weighted to the difference between the ears — the three
    // things that make sound arrive from around the listener rather than from a
    // point. See the constants for why this is not another virtual speaker.
    inline void envelop(double sideInL, double sideInR, double backInL, double backInR,
                        double& outL, double& outR) {
        line_[write_] = static_cast<float>(sideInL);
        lineR_[write_] = static_cast<float>(sideInR);
        backLine_[write_] = static_cast<float>(backInL);
        backLineR_[write_] = static_cast<float>(backInR);
        const std::size_t size = line_.size();
        auto before = [this, size](std::size_t delay) { return write_ >= delay ? write_ - delay : write_ + size - delay; };
        const std::size_t sideL = before(delay_), sideR = before(delaySkew_);
        const std::size_t backL = before(backDelay_), backR = before(backSkew_);
        const double takenL = static_cast<double>(line_[sideL]) + backLine_[backL];
        const double takenR = static_cast<double>(lineR_[sideR]) + backLineR_[backR];
        write_ = write_ + 1 < size ? write_ + 1 : 0;
        lowL_ += lowA_ * (takenL - lowL_);
        lowR_ += lowA_ * (takenR - lowR_);
        const double mid = (lowL_ + lowR_) * 0.5;
        const double difference = (lowL_ - lowR_) * 0.5;
        const double wideL = mid + difference * kSurroundSideBias;
        const double wideR = mid - difference * kSurroundSideBias;
        outL = wideL * kSurroundGain;
        outR = wideR * kSurroundGain;
    }

    double fs_ = 48000.0;
    double rampStep_ = 1.0;
    double yaw_ = 0.0;
    double mix_ = 0.0;
    bool enabled_ = false;
    bool headphone_ = true;
    bool preferExternal_ = true;
    Shape shape_{}, wanted_{};
    double alignedDryL_ = 0.0, alignedDryR_ = 0.0;
    SpeakerColour colour_[kMaxSpeakers]{};
    // Long enough for the latest arrival (back pair plus its skew, 32 ms) at the
    // top rate the engine accepts, 768 kHz, plus the two slots the read index
    // keeps free. It was 16384, sized for 20 ms, and clamped the 7.1 back pair
    // above 512 kHz with no error: at 768 kHz both back ears landed at 21.3 ms.
    static constexpr double kMaxRateHz = 768000.0;
    static constexpr std::size_t kSurroundLine =
        static_cast<std::size_t>((kBackDelayMs + kBackSkewMs) * 0.001 * kMaxRateHz) + 2;
    std::vector<float> line_ = std::vector<float>(1), lineR_ = line_, backLine_ = line_, backLineR_ = line_;
    std::size_t write_ = 0, delay_ = 624, delaySkew_ = 936, backDelay_ = 1104, backSkew_ = 1536;
    double lowA_ = 0.5, lowL_ = 0.0, lowR_ = 0.0;
    double matchA_ = 0.0002, matchStep_ = 0.0002;
    double dryEnergy_ = 0.0, wetEnergy_ = 0.0, matchGain_ = 1.0;
    double farTargetL_[kMaxSpeakers] = {1,1,1,1,1,1,1};
    double farTargetR_[kMaxSpeakers] = {1,1,1,1,1,1,1};
    double farL_[kMaxSpeakers] = {1,1,1,1,1,1,1};
    double farR_[kMaxSpeakers] = {1,1,1,1,1,1,1};
    double emphasisStep_ = 0.002;
    Upmixer upmix_{};
    ChannelProbe probe_{};
    VirtualSpeaker speaker_[kMaxSpeakers]{};
    ExternalBed external_{};
    SpeakerStage speakers_{};
    std::size_t speakerWarm_ = 0;             // frames since the stage was engaged
    std::size_t speakerQuiet_ = 0, speakerQuietFrames_ = 4800;
    double diffuseL_ = 0.0, diffuseR_ = 0.0;
    double heardL_ = 0.0, heardR_ = 0.0;
};

} // namespace roomcut

#endif // ROOMCUT_SURROUND_STAGE_HPP
