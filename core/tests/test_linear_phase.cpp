// Linear-phase EQ: the bands' own magnitude at every rate, no phase shift,
// bypass and flat settings unchanged but later, quiet switching, no allocation.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vector>

#include "ComparisonProcessor.hpp"
#include "LinearPhaseEQ.hpp"

using namespace roomcut;

static int g_failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++g_failures; } } while (0)

static bool g_counting = false;
static std::size_t g_allocations = 0;
void* operator new(std::size_t size) {
    if (g_counting) ++g_allocations;
    if (void* p = std::malloc(size)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

static ChainParams curve() {
    ChainParams p;
    for (std::size_t b = 0; b < GraphicEQ::kNumBands; ++b) p.eqGainsDb[b] = b % 2 ? -9.0 : 9.0;
    p.parametric[0] = {true, 0, 560.0, -8.0, 6.0};
    p.parametric[1] = {true, 2, 6000.0, 5.0, 0.7};
    p.parametric[2] = {true, 5, 3000.0, 0.0, 8.0};
    p.highpassHz = 60.0;
    return p;
}

// The magnitude the minimum-phase bands have.
static double expectedDb(const ChainParams& p, double fs, double hz) {
    GraphicEQ graphic;
    ParametricEQ parametric;
    graphic.prepare(fs);
    parametric.prepare(fs);
    for (std::size_t b = 0; b < GraphicEQ::kNumBands; ++b) graphic.setBandGain(b, p.eqGainsDb[b]);
    for (std::size_t b = 0; b < ParametricEQ::kNumBands; ++b) parametric.setBand(b, p.parametric[b]);
    double db = graphic.magnitudeDbAt(hz) + parametric.magnitudeDbAt(hz);
    if (p.highpassHz >= 20.0) {
        Biquad highpass;
        highpass.set(BiquadType::HighPass, fs, p.highpassHz, 0.0, 0.70710678);
        db += highpass.magnitudeDbAt(hz, fs);
    }
    return db;
}

// Of these, the bands the filter leaves to the path.
static ChainParams left(ChainParams p) {
    LinearPhaseEQ::removeCovered(p);
    return p;
}

static void testResponse() {
    for (double fs : {44100.0, 48000.0, 96000.0, 192000.0, 768000.0}) {
        const ChainParams p = curve();
        LinearPhaseEQ eq;
        eq.prepare(fs);
        eq.setParams(p);
        eq.finishDesign();
        eq.start();
        const std::size_t centre = eq.latencyFrames(), length = 2 * centre;
        std::vector<float> h(length + 1), right(length + 1);
        for (std::size_t n = 0; n <= length; ++n) {
            float frame[2] = {n == 0 ? 1.0f : 0.0f, n == 0 ? -0.5f : 0.0f}, late[2];
            eq.process(frame, late);
            h[n] = frame[0];
            right[n] = frame[1];
            CHECK(late[0] == (n == centre ? 1.0f : 0.0f), "the delayed input lines up with the middle of the filter");
        }
        double peak = 0.0, skew = 0.0, leak = 0.0;
        for (std::size_t n = 0; n <= centre; ++n) {
            peak = std::max(peak, std::fabs(static_cast<double>(h[centre - n])));
            skew = std::max(skew, std::fabs(static_cast<double>(h[centre - n]) - h[centre + n]));
            leak = std::max(leak, std::fabs(static_cast<double>(h[n]) + 2.0 * right[n]));
        }
        // Through the decimated branch, what little is left lies above 19 kHz.
        CHECK(skew < (fs < 88000.0 ? 1.0e-6 : 2.0e-3) * peak, "the impulse response is symmetric");
        CHECK(leak < 1.0e-6 * std::max(1.0, peak), "left and right do not mix");
        double worst = 0.0, at = 0.0;
        for (double hz = 20.0; hz < 18500.0; hz *= 1.06) {
            // Around the notch the depth is limited by the filter's length.
            if (hz > 2700.0 && hz < 3300.0) continue;
            std::complex<double> sum;
            const std::complex<double> turn = std::polar(1.0, -2.0 * M_PI * hz / fs);
            std::complex<double> z = 1.0;
            for (float x : h) { sum += static_cast<double>(x) * z; z *= turn; }
            const double error = 20.0 * std::log10(std::abs(sum)) - (expectedDb(p, fs, hz) - expectedDb(left(p), fs, hz));
            if (std::fabs(error) > std::fabs(worst)) { worst = error; at = hz; }
        }
        std::printf("%6.0f Hz: latency %.1f ms, worst %.2f dB at %.0f Hz\n", fs, 1000.0 * centre / fs, worst, at);
        CHECK(std::fabs(worst) < 0.6, "the magnitude is the minimum-phase bands'");
        CHECK(centre / fs < 0.025, "latency under 25 ms");
    }
}

static float noise(unsigned& seed) {
    seed = seed * 1664525u + 1013904223u;
    return 0.25f * (static_cast<float>(seed >> 8) / 8388608.0f - 1.0f);
}

static void testFlatAndBypassAreTheInputLater() {
    for (double fs : {48000.0, 192000.0}) {
        for (bool bypass : {false, true}) {
            DSPChain chain;
            chain.prepare(fs);
            ChainParams p = bypass ? curve() : ChainParams{};
            chain.setParams(p);
            chain.setLinearPhase(true);
            chain.setBypass(bypass);
            chain.reset();
            CHECK(chain.linearPhase(), "on from the first frame after a reset");
            const std::size_t delay = static_cast<std::size_t>(std::lround(chain.latencySeconds() * fs));
            CHECK(delay > static_cast<std::size_t>(0.022 * fs), "the reported latency includes the filter");
            unsigned seed = 7;
            std::vector<float> in, out;
            for (std::size_t n = 0; n < static_cast<std::size_t>(0.4 * fs); ++n) {
                float frame[2] = {noise(seed), noise(seed)};
                in.push_back(frame[0]);
                chain.processInterleaved(frame, 1);
                out.push_back(frame[0]);
            }
            double worst = 0.0;
            for (std::size_t n = delay; n < out.size(); ++n) worst = std::max(worst, std::fabs(static_cast<double>(out[n]) - in[n - delay]));
            CHECK(bypass ? worst == 0.0 : worst < 3.0e-6, "the input, later");
        }
    }
}

// Bands too narrow for the filter, and dynamic ones, stay in the path.
static void testSharedBands() {
    ChainParams p;
    p.eqGainsDb[5] = 6.0;
    p.eqGainsDb[0] = 7.0;
    p.eqGainsDb[2] = -5.0;
    p.parametric[0] = {true, 0, 300.0, -9.0, 8.0};
    CHECK(left(p).eqGainsDb[0] == 7.0 && left(p).eqGainsDb[2] == 0.0 && left(p).eqGainsDb[5] == 0.0, "the lowest of the ten bands stay");
    CHECK(!LinearPhaseEQ::covers(p.parametric[0]) && LinearPhaseEQ::covers({true, 0, 300.0, -9.0, 2.0})
          && !LinearPhaseEQ::covers({true, 1, 30.0, 6.0, 0.7}) && LinearPhaseEQ::covers({true, 1, 100.0, 6.0, 0.7}) && !LinearPhaseEQ::covers({true, 0, 1000.0, 3.0, 1.0, true, -24.0, 6.0})
          && !LinearPhaseEQ::covers({false, 0, 1000.0, 3.0, 1.0}), "which bands the filter renders");
    const double fs = 48000.0;
    for (double hz : {31.0, 125.0, 300.0, 1000.0, 5000.0}) {
        DSPChain chain;
        chain.prepare(fs);
        chain.setParams(p);
        chain.setLinearPhase(true);
        chain.reset();
        double in = 0.0, out = 0.0;
        for (std::size_t n = 0; n < 96000; ++n) {
            const float x = static_cast<float>(0.1 * std::sin(2.0 * M_PI * hz * n / fs));
            float frame[2] = {x, x};
            chain.processInterleaved(frame, 1);
            if (n < 48000) continue;
            in += x * x;
            out += static_cast<double>(frame[0]) * frame[0];
        }
        CHECK(std::fabs(10.0 * std::log10(out / in) - expectedDb(p, fs, hz)) < 0.15, "every band is rendered once");
    }
}

// The largest second difference, against the tone's own: the corners of the
// linear fades reach 2.4, a step 51 dB below the tone would be 4.
static void testSwitching() {
    const double fs = 48000.0, hz = 200.0;
    ComparisonProcessor processor;
    ChainParams p;
    p.eqGainsDb[3] = 4.0;
    processor.prepare(fs, 2, ComparisonSettings{p, p, false, 0});
    const double smooth = 0.4 * std::pow(10.0, 5.0 / 20.0) * std::pow(2.0 * M_PI * hz / fs, 2.0);
    std::vector<float> out;
    std::size_t n = 0;
    auto run = [&](double seconds) {
        const std::size_t frames = static_cast<std::size_t>(seconds * fs / 256.0) * 256;
        std::vector<float> block(512);
        for (std::size_t i = 0; i < frames; i += 256) {
            for (std::size_t f = 0; f < 256; ++f, ++n) block[2 * f] = block[2 * f + 1] = static_cast<float>(0.4 * std::sin(2.0 * M_PI * hz * n / fs));
            g_counting = true;
            processor.processInterleaved(block.data(), 256);
            g_counting = false;
            for (std::size_t f = 0; f < 256; ++f) out.push_back(block[2 * f]);
        }
    };
    auto roughest = [&](std::size_t from) {
        double worst = 0.0;
        for (std::size_t i = std::max<std::size_t>(from, 2); i < out.size(); ++i)
            worst = std::max(worst, std::fabs(static_cast<double>(out[i]) - 2.0 * out[i - 1] + out[i - 2]));
        return worst;
    };
    auto level = [&](double seconds) {
        double sum = 0.0;
        const std::size_t count = static_cast<std::size_t>(seconds * fs);
        for (std::size_t i = out.size() - count; i < out.size(); ++i) sum += static_cast<double>(out[i]) * out[i];
        return 10.0 * std::log10(2.0 * sum / count);
    };
    run(0.5);
    const double before = level(0.1);
    const double quick = processor.latencySeconds();
    std::size_t mark = out.size();
    g_counting = true;
    processor.setLinearPhase(true);
    g_counting = false;
    run(0.02);
    CHECK(processor.latencySeconds() == quick && std::fabs(level(0.02) - before) < 0.01, "nothing is heard while the filter fills up");
    run(0.3);
    CHECK(processor.latencySeconds() > quick + 0.022, "then it takes over");
    CHECK(std::fabs(level(0.1) - before) < 0.02, "at the same level");
    CHECK(roughest(mark) < 2.6 * smooth, "no step when it does");

    // A move of a band is heard within 50 ms, without a step.
    mark = out.size();
    p.eqGainsDb[3] = -4.0;
    g_counting = true;
    processor.setParams(p);
    g_counting = false;
    run(0.05);
    CHECK(std::fabs(level(0.005) - (before + 2.0 * expectedDb(p, fs, hz))) < 0.2, "the new gain is in");
    CHECK(roughest(mark) < 2.6 * smooth, "no step between curves");
    // Many moves in a row, as a drag sends them.
    mark = out.size();
    for (int i = 0; i < 40; ++i) {
        p.eqGainsDb[3] = 5.0 * std::sin(0.4 * i);
        p.parametric[0] = {true, 0, 700.0, 0.5 * i - 10.0, i < 20 ? 10.0 : 2.0};   // crosses into the filter
        processor.setParams(p);
        run(0.0107);
    }
    CHECK(roughest(mark) < 2.6 * smooth, "no step during a drag");

    mark = out.size();
    processor.setLinearPhase(false);
    run(0.3);
    CHECK(processor.latencySeconds() == quick, "off again, at the old latency");
    CHECK(roughest(mark) < 2.6 * smooth, "no step when it leaves");
    CHECK(g_allocations == 0, "no allocation while rendering");
}

// Both sides of an A/B comparison stay on the same samples.
static void testComparison() {
    const double fs = 48000.0;
    ChainParams a, b;
    ComparisonProcessor processor;
    processor.prepare(fs, 2, ComparisonSettings{a, b, true, 0});
    processor.setLinearPhase(true);
    unsigned seed = 3;
    std::vector<float> in, out;
    b.eqGainsDb[9] = 0.0;
    for (std::size_t n = 0; n < 96000; ++n) {
        if (n == 60000) processor.setComparison(ComparisonSettings{b, a, true, 1});
        float frame[2] = {noise(seed), 0.0f};
        in.push_back(frame[0]);
        processor.processInterleaved(frame, 1);
        out.push_back(frame[0]);
    }
    const std::size_t delay = static_cast<std::size_t>(std::lround(processor.latencySeconds() * fs));
    double worst = 0.0;
    for (std::size_t n = 40000; n < out.size(); ++n) worst = std::max(worst, std::fabs(static_cast<double>(out[n]) - in[n - delay]));
    CHECK(delay > 1000 && worst < 1.0e-5, "A and B line up");
}

int main() {
    testResponse();
    testFlatAndBypassAreTheInputLater();
    testSharedBands();
    testSwitching();
    testComparison();
    if (g_failures == 0) std::printf("all linear phase tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
