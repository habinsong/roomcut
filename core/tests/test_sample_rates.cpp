/*
 * test_sample_rates.cpp — every Space choice sounds the same at 48 kHz and at
 * the high rates: octave levels and the correlation between the outputs.
 */
#include <cmath>
#include <cstdio>
#include <vector>

#include "DSPChain.hpp"

using namespace roomcut;

static int g_failures = 0;
#define CHECK(cond, ...) do { \
    if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } \
} while (0)

constexpr double kPi = 3.14159265358979323846;
constexpr double kSeconds = 1.5, kSkip = 0.5;
constexpr int kTones = 90;
constexpr double kBands[] = {250, 500, 1000, 2000, 4000, 8000};

// Tones on a 1 / (kSeconds - kSkip) = 1 Hz grid, 150 Hz to 11 kHz, half of them
// shared between the channels.
struct Tone { double hz, amplitude, left, right; };
static std::vector<Tone> tones() {
    std::vector<Tone> all;
    for (int i = 0; i < kTones; ++i) {
        const double hz = std::floor(150.0 * std::pow(11000.0 / 150.0, i / double(kTones - 1)));
        const double phase = std::fmod(i * i * 2.399963, 2.0 * kPi);
        all.push_back({hz, 0.02, phase, i % 2 ? phase : std::fmod(phase + 1.7 * i, 2.0 * kPi)});
    }
    return all;
}

struct Case { const char* name; double mode, surround, room, crossfeed; };
struct Reading { double level[6], correlation[6]; };

static Reading measure(const Case& c, double fs, const std::vector<Tone>& programme) {
    const std::size_t frames = static_cast<std::size_t>(fs * kSeconds), skip = static_cast<std::size_t>(fs * kSkip);
    std::vector<float> audio(2 * frames, 0.0f);
    for (const Tone& tone : programme) {
        // Rotation instead of a sine per sample.
        const double w = 2.0 * kPi * tone.hz / fs, turn = std::cos(w), by = std::sin(w);
        double x[2] = {std::cos(tone.left), std::cos(tone.right)}, y[2] = {std::sin(tone.left), std::sin(tone.right)};
        for (std::size_t n = 0; n < frames; ++n)
            for (int ch = 0; ch < 2; ++ch) {
                audio[2 * n + ch] += static_cast<float>(tone.amplitude * y[ch]);
                const double next = x[ch] * turn - y[ch] * by;
                y[ch] = y[ch] * turn + x[ch] * by;
                x[ch] = next;
            }
    }
    ChainParams p;
    p.spatialMode = c.mode;
    p.surroundType = c.surround;
    p.roomType = c.room;
    p.crossfeed = c.crossfeed;
    static DSPChain chain;
    chain.setParams(p);
    chain.prepare(fs, 2);
    for (std::size_t at = 0; at < frames; at += 256)
        chain.processInterleaved(&audio[2 * at], std::min<std::size_t>(256, frames - at));

    Reading out{};
    double power[6][2] = {}, cross[6] = {};
    for (const Tone& tone : programme) {
        std::size_t band = 0;
        while (band < 5 && tone.hz > kBands[band] * std::sqrt(2.0)) ++band;
        // Goertzel on both channels.
        const double w = 2.0 * kPi * tone.hz / fs, k = 2.0 * std::cos(w);
        double re[2], im[2];
        for (int ch = 0; ch < 2; ++ch) {
            double s1 = 0.0, s2 = 0.0;
            for (std::size_t n = skip; n < frames; ++n) {
                const double s0 = audio[2 * n + ch] + k * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            re[ch] = (s1 - s2 * std::cos(w)) / fs;
            im[ch] = s2 * std::sin(w) / fs;
            power[band][ch] += re[ch] * re[ch] + im[ch] * im[ch];
        }
        cross[band] += re[0] * re[1] + im[0] * im[1];
    }
    for (int b = 0; b < 6; ++b) {
        out.level[b] = 10.0 * std::log10(power[b][0] + power[b][1]);
        out.correlation[b] = cross[b] / std::sqrt(power[b][0] * power[b][1]);
    }
    return out;
}

int main() {
    const Case cases[] = {
        {"headphones Hall", 1, 0, 3, 0},  {"headphones 5.1", 1, 2, 0, 0},  {"headphones 7.1", 1, 3, 0, 0},
        {"headphones Ambience", 2, 0, 0, 0}, {"speakers Hall", 0, 0, 3, 0}, {"speakers Wide", 0, 2, 0, 0},
        {"speakers 3D", 0, 3, 0, 0}, {"speakers Crosstalk", 0, 0, 0, 60},
    };
    const auto programme = tones();
    for (const Case& c : cases) {
        const Reading reference = measure(c, 48000.0, programme);
        for (double fs : {96000.0, 384000.0}) {
            const Reading high = measure(c, fs, programme);
            double level = 0.0, correlation = 0.0;
            for (int b = 0; b < 6; ++b) {
                level = std::max(level, std::fabs(high.level[b] - reference.level[b]));
                correlation = std::max(correlation, std::fabs(high.correlation[b] - reference.correlation[b]));
            }
            std::printf("  %-20s %6.0f Hz: level %.2f dB, correlation %.3f\n", c.name, fs, level, correlation);
            CHECK(level < 0.2, "%s at %.0f Hz: octave level off by %.2f dB", c.name, fs, level);
            CHECK(correlation < 0.04, "%s at %.0f Hz: correlation off by %.3f", c.name, fs, correlation);
        }
    }
    if (g_failures == 0) std::printf("test_sample_rates: all checks passed\n");
    return g_failures ? 1 : 0;
}
