#ifndef ROOMCUT_CLIENT_CORE_AUDIO_DEVICES_HPP
#define ROOMCUT_CLIENT_CORE_AUDIO_DEVICES_HPP

#include <CoreAudio/CoreAudio.h>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace roomcut::devices {

// Non-realtime HAL access only. Engine state, C ABI conversion and Mach
// connection ownership stay with the client. No device or engine cache here.
struct OutputDevice { AudioDeviceID id; std::string uid; std::string name; };
struct AudioFormat { uint32_t bitDepth; double sampleRate; double latencyMs; };
struct FormatOption { double sampleRate; uint32_t bitDepth; };

std::vector<OutputDevice> realOutputs();
AudioDeviceID realOutput(const char* uid);
AudioDeviceID roomcutOutput();
AudioDeviceID defaultOutput();
// 0 = change accepted, 1 = already selected, <0 = error.
int setDefaultOutput(AudioDeviceID device);

int audioFormat(AudioDeviceID device, AudioFormat* out);
// From the data source, else the first output stream's terminal type.
enum class OutputKind { Unknown, Speaker, Headphone };
OutputKind outputKind(AudioDeviceID device);
// Returns the total option count, or a negative error.
int formatOptions(AudioDeviceID device, std::vector<FormatOption>& out);
int setFormat(AudioDeviceID device, double sampleRate, unsigned bitDepth);

// Per-app volume: the Roomcut device's custom properties (roomcut_app_volume.h).
// perProcess: the driver can set this process alone, not only its bundle ID.
struct AudioApp { int pid; std::string bundleID; bool playing; bool played; bool perProcess; };
// 0 = ok, -1 = no Roomcut device, -4 = a driver without the property.
int audioApps(std::vector<AudioApp>& out);
int setAppGains(const std::vector<std::pair<std::string, float>>& gains);

bool volume(AudioDeviceID device, double* out);
int setVolume(AudioDeviceID device, double scalar);
int balance(AudioDeviceID device, double* out);
int setBalance(AudioDeviceID device, double pan);

} // namespace roomcut::devices
#endif
