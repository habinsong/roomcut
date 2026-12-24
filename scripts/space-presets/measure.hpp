// measure.hpp — measurements shared by tune.cpp: interaural cross-correlation,
// K-weighted level, the mono fold and two loudspeakers heard at the ears through
// AUSpatialMixer's HRTF. Measurement tooling only; nothing here ships.
#pragma once
#include "BinauralMeasure.hpp"
#include "DSPChain.hpp"
#include "KWeightedLevel.hpp"
#include "SpatialMixerBedRenderer.hpp"

#include <AudioToolbox/AudioToolbox.h>
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace roomcut;
static const double kFs = 48000;
struct Stereo { std::vector<float> l, r; };

static double loudness(const std::vector<float>& l, const std::vector<float>& r, double skip) {
    KWeightedLevel k; k.prepare(kFs, 2, 30);
    double p = 0; int n = 0;
    for (size_t i = 0; i < l.size(); ++i) { const float f[2] = {l[i], r[i]}; if (k.processFrame(f) && i > skip * kFs) { p += k.power(); ++n; } }
    return 10 * std::log10(p / n);
}

static Stereo mono(const Stereo& x) { Stereo m{x.l, x.r}; for (size_t i = 0; i < x.l.size(); ++i) m.l[i] = m.r[i] = 0.5f * (x.l[i] + x.r[i]); return m; }

// Ear signals of loudspeakers at the given azimuths (degrees, right positive),
// one signal each, through AUSpatialMixer's HRTF (anechoic).
static Stereo layoutToEars(const std::vector<std::pair<const std::vector<float>*, double>>& speakers) {
    const UInt32 count = (UInt32)speakers.size();
    const size_t length = speakers[0].first->size();
    AudioComponentDescription desc{kAudioUnitType_Mixer, kAudioUnitSubType_SpatialMixer, kAudioUnitManufacturer_Apple, 0, 0};
    AudioUnit au = nullptr; AudioComponentInstanceNew(AudioComponentFindNext(nullptr, &desc), &au);
    AudioStreamBasicDescription in{kFs, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved, 4, 1, 4, 2, 32, 0};
    AudioStreamBasicDescription out = in;
    in.mChannelsPerFrame = count;
    UInt32 one = 1; AudioUnitSetProperty(au, kAudioUnitProperty_ElementCount, kAudioUnitScope_Input, 0, &one, sizeof one);
    AudioUnitSetProperty(au, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &in, sizeof in);
    AudioUnitSetProperty(au, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &out, sizeof out);
    std::vector<uint8_t> bytes(offsetof(AudioChannelLayout, mChannelDescriptions) + count * sizeof(AudioChannelDescription), 0);
    auto* layout = reinterpret_cast<AudioChannelLayout*>(bytes.data());
    layout->mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions; layout->mNumberChannelDescriptions = count;
    for (UInt32 c = 0; c < count; ++c) { auto& d = layout->mChannelDescriptions[c]; d.mChannelLabel = kAudioChannelLabel_UseCoordinates; d.mChannelFlags = kAudioChannelFlags_SphericalCoordinates; d.mCoordinates[kAudioChannelCoordinates_Azimuth] = (Float32)speakers[c].second; d.mCoordinates[kAudioChannelCoordinates_Distance] = 1; }
    AudioUnitSetProperty(au, kAudioUnitProperty_AudioChannelLayout, kAudioUnitScope_Input, 0, layout, (UInt32)bytes.size());
    UInt32 v = kSpatializationAlgorithm_UseOutputType; AudioUnitSetProperty(au, kAudioUnitProperty_SpatializationAlgorithm, kAudioUnitScope_Input, 0, &v, sizeof v);
    v = kSpatialMixerSourceMode_AmbienceBed; AudioUnitSetProperty(au, kAudioUnitProperty_SpatialMixerSourceMode, kAudioUnitScope_Input, 0, &v, sizeof v);
    v = kSpatialMixerOutputType_Headphones; AudioUnitSetProperty(au, kAudioUnitProperty_SpatialMixerOutputType, kAudioUnitScope_Global, 0, &v, sizeof v);
    v = 0; AudioUnitSetProperty(au, kAudioUnitProperty_UsesInternalReverb, kAudioUnitScope_Global, 0, &v, sizeof v);
    struct Src { const std::vector<std::pair<const std::vector<float>*, double>>* speakers; size_t at; } src{&speakers, 0};
    AURenderCallbackStruct cb{[](void* ctx, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) -> OSStatus {
        auto* s = static_cast<Src*>(ctx);
        for (UInt32 c = 0; c < io->mNumberBuffers; ++c) {
            const std::vector<float>& x = *(*s->speakers)[c].first;
            for (UInt32 i = 0; i < frames; ++i) static_cast<float*>(io->mBuffers[c].mData)[i] = s->at + i < x.size() ? x[s->at + i] : 0;
        }
        s->at += frames; return noErr; }, &src};
    AudioUnitSetProperty(au, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
    UInt32 maxFrames = 512; AudioUnitSetProperty(au, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &maxFrames, sizeof maxFrames);
    AudioUnitInitialize(au);
    Stereo ears{std::vector<float>(length), std::vector<float>(length)};
    AudioBufferList* abl = (AudioBufferList*)calloc(1, sizeof(AudioBufferList) + sizeof(AudioBuffer)); abl->mNumberBuffers = 2;
    AudioTimeStamp ts{}; ts.mFlags = kAudioTimeStampSampleTimeValid;
    for (size_t i = 0; i < length; i += 512) {
        const UInt32 k = (UInt32)std::min<size_t>(512, length - i);
        abl->mBuffers[0] = {1, k * 4, ears.l.data() + i}; abl->mBuffers[1] = {1, k * 4, ears.r.data() + i};
        AudioUnitRenderActionFlags flags = 0; AudioUnitRender(au, &flags, &ts, 0, k, abl); ts.mSampleTime += k;
    }
    AudioUnitUninitialize(au); AudioComponentInstanceDispose(au); free(abl);
    return ears;
}

static Stereo speakersToEars(const Stereo& x, double deg) { return layoutToEars({{&x.l, -deg}, {&x.r, deg}}); }

// What the recording gives in a room with real surround speakers: the product's
// 5.1 upmix on the ITU-R BS.775 layout (centre, +-30, +-110).
static Stereo surroundRoomToEars(const Stereo& x) {
    Upmixer upmix;
    upmix.prepare(kFs);
    upmix.setLayout(Upmixer::k51);
    upmix.reset();
    std::vector<float> c(x.l.size()), fl(c), fr(c), sl(c), sr(c);
    for (size_t i = 0; i < x.l.size(); ++i) {
        UpmixFrame f; double dryL, dryR;
        upmix.process(x.l[i], x.r[i], f, dryL, dryR);
        c[i] = (float)f.centre; fl[i] = (float)f.frontL; fr[i] = (float)f.frontR; sl[i] = (float)f.sideL; sr[i] = (float)f.sideR;
    }
    // The centre channel carries what two speakers shared, so it plays 3 dB up.
    for (float& v : c) v *= 1.41421356f;
    return layoutToEars({{&c, 0.0}, {&fl, -30.0}, {&fr, 30.0}, {&sl, -110.0}, {&sr, 110.0}});
}
