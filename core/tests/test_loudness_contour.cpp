// Loudness contour: its response at every rate, no steps while the volume
// moves, the input untouched at the reference level, peaks under the ceiling.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <vector>

#include "ComparisonProcessor.hpp"
#include "LoudnessContour.hpp"

using namespace roomcut;

static int g_failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++g_failures; } } while (0)

static double measuredDb(double fs, double hz, double depth) {
    LoudnessContour contour;
    contour.prepare(fs);
    contour.setDepth(depth);
    contour.reset();
    const double w = 2.0 * M_PI * hz / fs;
    const std::size_t settle = static_cast<std::size_t>(fs * 0.05), count = static_cast<std::size_t>(std::round(fs / hz) * std::max(4.0, std::ceil(hz * 0.02)));
    std::complex<double> in, out;
    for (std::size_t n = 0; n < settle + count; ++n) {
        float frame[2] = {static_cast<float>(0.1 * std::sin(w * n)), 0.0f};
        const double x = frame[0];
        contour.processFrame(frame, 2);
        if (n < settle) continue;
        const std::complex<double> turn(std::cos(w * n), -std::sin(w * n));
        in += x * turn;
        out += static_cast<double>(frame[0]) * turn;
    }
    return 20.0 * std::log10(std::abs(out) / std::abs(in));
}

static void testResponse() {
    // Rounded equal-loudness differences, 80 against 60 phon.
    const double anchors[][2] = {{40, 8.8}, {63, 7.6}, {100, 6.2}, {160, 4.7}, {250, 3.2}, {500, 1.2}, {1000, 0.0}, {2500, -0.6}, {10000, 1.4}};
    for (const auto& a : anchors)
        CHECK(std::fabs(LoudnessContour::responseDb(a[0], 20.0) - a[1]) < 0.9, "20 dB down follows the equal-loudness difference");
    double worst = 0.0;
    for (double fs : {44100.0, 48000.0, 96000.0, 768000.0})
        for (double hz : {40.0, 100.0, 250.0, 1000.0, 4000.0, 8000.0})
            for (double depth : {6.0, 20.0, 30.0})
                worst = std::max(worst, std::fabs(measuredDb(fs, hz, depth) - LoudnessContour::responseDb(hz, depth)));
    std::printf("  response error up to 8 kHz, 44.1-768 kHz: %.2f dB\n", worst);
    CHECK(worst < 0.5, "the filter does the same at every rate");
    for (double hz = 10.0; hz < 500.0; hz *= 1.3)
        for (double d = 1.0; d <= LoudnessContour::kMaxDepthDb; d += 1.0) {
            const double step = LoudnessContour::responseDb(hz, d) - LoudnessContour::responseDb(hz, d - 1.0);
            CHECK(step >= 0.0 && step < 0.65, "bass grows with depth, by less than the volume fell");
        }
}

static void testGlide() {
    const double fs = 48000.0;
    ComparisonProcessor chain;
    chain.prepare(fs, 2, ComparisonSettings{});
    std::vector<float> out;
    const double w = 2.0 * M_PI * 60.0 / fs;
    for (int n = 0; n < 120000; ++n) {
        if (n == 24000) chain.setLoudnessDepth(30.0);
        if (n == 48000) chain.setLoudnessDepth(12.0);
        if (n == 60000) chain.setLoudnessDepth(0.0);
        float frame[2];
        frame[0] = frame[1] = static_cast<float>(0.1 * std::sin(w * n));
        chain.processInterleaved(frame, 1);
        out.push_back(frame[0]);
    }
    double jerk = 0.0, loud = 0.0;
    for (std::size_t n = 4800; n < out.size(); ++n) {
        jerk = std::max(jerk, std::fabs(double(out[n]) - 2.0 * out[n - 1] + out[n - 2]));
        loud = std::max(loud, std::fabs(double(out[n])));
    }
    std::printf("  largest bend while the volume moves: %.1f x the tone's own\n", jerk / (loud * w * w));
    CHECK(jerk < 3.0 * loud * w * w, "a moving volume leaves no step");
    bool same = true;
    const std::size_t late = out.size() - 4800;
    const std::size_t delay = static_cast<std::size_t>(std::lround(chain.latencySeconds() * fs));
    for (std::size_t n = late; n < out.size(); ++n)
        same = same && out[n] == static_cast<float>(0.1 * std::sin(w * static_cast<double>(n - delay)));
    CHECK(same, "back at the reference the output is the input, bit for bit");
}

static void testLoudMaster() {
    const double fs = 48000.0;
    DSPChain chain;
    chain.prepare(fs, 2);
    chain.setLoudnessDepth(30.0);
    double peak = 0.0, late = 0.0;
    const int frames = 48000 * 8;
    for (int n = 0; n < frames; ++n) {
        const double beat = std::exp(-std::fmod(n, 24000.0) / 6000.0);
        float frame[2];
        frame[0] = frame[1] = static_cast<float>(0.7 * beat * std::sin(2.0 * M_PI * 55.0 * n / fs) + 0.3 * std::sin(2.0 * M_PI * 700.0 * n / fs));
        chain.processInterleaved(frame, 1);
        peak = std::max(peak, std::fabs(double(frame[0])));
        if (n > frames / 2) late = std::max(late, chain.limiterGainReductionDb());
    }
    std::printf("  full-scale bass, 30 dB down: peak %.4f, limiter %.1f dB once settled\n", peak, late);
    CHECK(peak <= 1.0, "peaks stay under the ceiling");
    CHECK(late < 2.0, "the output is turned down instead of being limited");

    chain.setBypass(true);
    float frame[2] = {0.0f, 0.0f};
    for (int n = 0; n < 48000 * 30; ++n) { frame[0] = frame[1] = 0.25f; chain.processInterleaved(frame, 1); }
    CHECK(frame[0] == 0.25f, "bypass leaves it out");
}

int main() {
    testResponse();
    testGlide();
    testLoudMaster();
    if (g_failures == 0) std::printf("all loudness contour tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
