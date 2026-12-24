#ifndef ROOMCUT_ENGINE_STATE_HPP
#define ROOMCUT_ENGINE_STATE_HPP

#include <string>
#include "dsp/ChainParams.hpp"

namespace roomcut {

struct PersistentState {
    std::string realOutputUID;
    std::string presetId;
    std::string paramsLine;
    std::string parametricLine;
    std::string dynamicsLine;
    std::string preferredOutputUID;
    bool keepRoomcutDefault = false;
    double volumeBoost = 1.0;
    double speakerAngle = 0.0;   // degrees; 0 = never set
    bool loudness = false;
    double loudnessReference = 1.0;   // volume scalar
    bool linearPhase = false;
    bool trackGain = false;
    double trackGainTarget = -16.0;   // LUFS
};

double clampVolumeBoost(double boost);
// Into the range SpeakerStage covers; anything unusable becomes its default.
double clampSpeakerAngle(double degrees);
double clampLoudnessReference(double scalar);
double clampTrackGainTarget(double lufs);
// dB the volume (as attenuation from full) stands below the reference; 0 when off.
double loudnessDepthDb(bool on, double referenceScalar, double attenuationDb);
std::string serializeParamsLine(const ChainParams& params);
bool parseParamsLine(const std::string& line, ChainParams* params);
std::string serializeParametricLine(const ChainParams& params);
bool parseParametricLine(const std::string& line, ChainParams* params);
// Kept on its own line so a state file written before the dynamic side existed
// still loads: no line means every band is static, which is what it was.
std::string serializeDynamicsLine(const ChainParams& params);
bool parseDynamicsLine(const std::string& line, ChainParams* params);
void capturePersistentSound(PersistentState& state, const ChainParams& params, const char* presetID);

} // namespace roomcut
#endif
