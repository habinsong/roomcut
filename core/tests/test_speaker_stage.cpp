// SpeakerStage on a pair of loudspeakers, judged where it matters: at the ears.
// (SphereEars.hpp), with the listener's head on the axis and beside it.
#include "SpeakerStage.hpp"
#include "SphereEars.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <vector>

using namespace roomcut;
using sphere::Complex;
using sphere::heardAngle;
using sphere::toEar;

static int g_failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s (%s:%d)\n", std::string(msg).c_str(), __FILE__, __LINE__); ++g_failures; } } while (0)

static bool g_counting = false;
static std::size_t g_allocated = 0;
void* operator new(std::size_t bytes) {
    if (g_counting) g_allocated += bytes;
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Noise {
    uint32_t state;
    explicit Noise(uint32_t seed) : state(seed) {}
    double next() { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state / 4294967296.0 - 0.5; }
};

double db(double magnitude) { return 20.0 * std::log10(magnitude + 1e-20); }

// What the filter does to the sum and to the difference, from impulses.
struct Response {
    std::vector<double> mid, side;
    double fs;
    Response(TransauralFilter::Kind kind, double halfAngle, double rate) : fs(rate) {
        const std::size_t n = static_cast<std::size_t>(rate * 0.08);
        TransauralFilter filter(kind);
        filter.setHalfAngle(halfAngle);
        filter.prepare(rate);
        for (auto* out : {&mid, &side}) {
            filter.reset();
            out->resize(n);
            for (std::size_t i = 0; i < n; ++i) {
                double l = i == 0 ? 1.0 : 0.0, r = out == &mid ? l : -l;
                filter.process(l, r);
                (*out)[i] = l;
            }
        }
    }
    Complex at(const std::vector<double>& h, double f) const {
        const Complex step = std::exp(Complex(0, -2.0 * kPi * f / fs));
        Complex sum = 0.0, z = 1.0;
        for (double v : h) { sum += v * z; z *= step; }
        return sum;
    }
    // Input channel (0 left, 1 right) to one ear.
    Complex toEar(int channel, int ear, double f, double speakers, double across = 0.0) const {
        const Complex m = at(mid, f), s = at(side, f);
        const Complex same = 0.5 * (m + s), other = 0.5 * (m - s);
        const Complex fromLeft = sphere::toEar(-speakers, ear, f, across), fromRight = sphere::toEar(speakers, ear, f, across);
        return channel == 0 ? same * fromLeft + other * fromRight : other * fromLeft + same * fromRight;
    }
};

const std::array<double, 6> kLocalising{300, 400, 500, 630, 800, 900};

}  // namespace

static void test_a_hard_panned_source_leaves_the_speakers() {
    for (double speakers : {15.0, 22.0, 30.0}) {
        for (double across : {0.0, 0.02, 0.04}) {
            const Response filter(TransauralFilter::Kind::Panned, speakers, 48000.0);
            double angle = 0.0, plain = 0.0;
            for (double f : kLocalising) {
                angle += heardAngle(filter.toEar(0, -1, f, speakers, across) / filter.toEar(0, 1, f, speakers, across), f) / kLocalising.size();
                plain += heardAngle(toEar(-speakers, -1, f, across) / toEar(-speakers, 1, f, across), f) / kLocalising.size();
            }
            std::printf("  speakers +-%.0f, head %.0f cm aside: hard left heard at %.0f degrees (%.0f without)\n", speakers, across * 100, angle, plain);
            CHECK(angle > (across > 0.03 ? 45.0 : 58.0), "a hard-panned source is heard well outside the speakers");
            CHECK(angle > plain + 20.0, "and far outside where the speaker alone would put it");
        }
    }
}

static void test_the_near_ear_keeps_its_spectrum() {
    // Also with the angle left at its default on a pair that stands elsewhere.
    for (auto [design, speakers] : {std::pair{15.0, 15.0}, {22.0, 22.0}, {30.0, 30.0}, {22.0, 15.0}, {22.0, 30.0}}) {
        const Response filter(TransauralFilter::Kind::Panned, design, 48000.0);
        double worst = 0.0;
        for (double octave : {125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0}) {
            double with = 0.0, without = 0.0;
            for (int i = -4; i <= 4; ++i) {
                const double f = octave * std::pow(2.0, i / 9.0);
                with += std::norm(filter.toEar(0, -1, f, speakers));
                without += std::norm(toEar(-speakers, -1, f));
            }
            worst = std::max(worst, std::fabs(10.0 * std::log10(with / without)));
        }
        std::printf("  designed for +-%.0f on +-%.0f: near ear within %.1f dB per octave\n", design, speakers, worst);
        CHECK(worst < 3.0, "a panned source keeps its spectrum at the near ear");
    }
}

static void test_ambience_arrives_unrelated_at_the_ears() {
    for (double speakers : {15.0, 22.0, 30.0}) {
        const Response filter(TransauralFilter::Kind::Diffuse, speakers, 48000.0);
        // Uncorrelated inputs: the coherence follows from the four paths.
        auto coherence = [&](auto path) {
            double total = 0.0, n = 0.0;
            for (double f = 300.0; f <= 4000.0; f *= std::pow(2.0, 1.0 / 6.0), ++n) {
                const Complex ll = path(0, -1, f), rl = path(1, -1, f), lr = path(0, 1, f), rr = path(1, 1, f);
                total += std::abs(ll * std::conj(lr) + rl * std::conj(rr))
                    / std::sqrt((std::norm(ll) + std::norm(rl)) * (std::norm(lr) + std::norm(rr)));
            }
            return total / n;
        };
        const double with = coherence([&](int c, int ear, double f) { return filter.toEar(c, ear, f, speakers); });
        const double without = coherence([&](int c, int ear, double f) { return toEar(c == 0 ? -speakers : speakers, ear, f); });
        std::printf("  speakers +-%.0f: interaural coherence of ambience %.2f (%.2f without)\n", speakers, with, without);
        CHECK(with < 0.35, "ambience arrives nearly unrelated at the two ears");
        CHECK(with < 0.6 * without, "and far less related than from the speakers alone");
    }
}

static void test_the_filter_is_the_same_at_every_rate() {
    for (auto kind : {TransauralFilter::Kind::Panned, TransauralFilter::Kind::Diffuse}) {
        const Response reference(kind, 22.0, 48000.0);
        for (double fs : {44100.0, 96000.0, 192000.0, 384000.0, 768000.0}) {
            const Response other(kind, 22.0, fs);
            double worst = 0.0;
            for (double f = 60.0; f < 10000.0; f *= 1.3)
                worst = std::max({worst, std::fabs(db(std::abs(other.at(other.side, f) / reference.at(reference.side, f)))),
                                  std::fabs(db(std::abs(other.at(other.mid, f) / reference.at(reference.mid, f))))});
            CHECK(worst < 0.6, "one curve at every rate, " + std::to_string(fs) + " Hz off by " + std::to_string(worst) + " dB");
        }
    }
}

static void test_with_nothing_asked_for_the_input_comes_back() {
    for (double fs : {48000.0, 192000.0}) {
        auto stage = std::make_unique<SpeakerStage>();
        stage->setMix({0.0, 0.0, 1.0, 1.0});
        stage->prepare(fs);
        const std::size_t delay = stage->latencyFrames(), n = delay + 30000;
        std::vector<double> l(n), r(n);
        Noise noise(4);
        double worst = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            l[i] = noise.next();
            r[i] = noise.next() + 0.3 * l[i];
            SpeakerStage::Output out;
            stage->process(l[i], r[i], out);
            if (i >= delay) worst = std::max({worst, std::fabs(out.left - l[i - delay]), std::fabs(out.right - r[i - delay]), std::fabs(out.diffuseL)});
        }
        CHECK(worst < 1e-6, "nothing asked for, nothing changed but the delay");
    }
}

static void test_a_voice_in_the_middle_is_left_alone() {
    auto stage = std::make_unique<SpeakerStage>();
    stage->setMix({1.0, 1.0, 1.5, 1.0});
    stage->prepare(48000.0);
    const std::size_t delay = stage->latencyFrames(), n = 96000;
    std::vector<double> x(n);
    Noise noise(8);
    double error = 0.0, power = 0.0, voice = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        voice += 0.3 * (noise.next() - voice);
        x[i] = voice * (0.6 + 0.4 * std::sin(2.0 * kPi * 4.0 * i / 48000.0));   // syllables
        SpeakerStage::Output out;
        stage->process(x[i], x[i], out);
        double l = out.diffuseL, r = out.diffuseR;
        stage->surround(l, r);
        if (i < 24000) continue;
        const double d = out.left + l - x[i - delay];
        error += d * d;
        power += x[i - delay] * x[i - delay];
    }
    std::printf("  centred voice through the full effect: changed by %.0f dB\n", 10.0 * std::log10(error / power + 1e-20));
    CHECK(error < power * 1e-3, "a centred voice passes unchanged with everything turned up");
}

static void test_reset_forgets_and_nothing_allocates() {
    auto stage = std::make_unique<SpeakerStage>();
    stage->prepare(96000.0);
    Noise noise(2);
    SpeakerStage::Output out;
    g_allocated = 0;
    g_counting = true;
    for (int i = 0; i < 60000; ++i) {
        if (i % 480 == 0) { stage->setMix({(i / 480 % 10) * 0.1, 0.7, 1.2, 0.8}); stage->setHalfAngle(10.0 + i / 480 % 30); }
        stage->process(noise.next(), noise.next(), out);
        stage->surround(out.diffuseL, out.diffuseR);
    }
    stage->reset();
    g_counting = false;
    CHECK(g_allocated == 0, "the render path allocates nothing, however the settings move");
    double after = 0.0;
    for (int i = 0; i < 20000; ++i) {
        stage->process(0.0, 0.0, out);
        stage->surround(out.diffuseL, out.diffuseR);
        after = std::max({after, std::fabs(out.left), std::fabs(out.diffuseL), std::fabs(out.dryR)});
    }
    CHECK(after == 0.0, "nothing of the old programme comes out after a reset");
}

int main() {
    test_a_hard_panned_source_leaves_the_speakers();
    test_the_near_ear_keeps_its_spectrum();
    test_ambience_arrives_unrelated_at_the_ears();
    test_the_filter_is_the_same_at_every_rate();
    test_with_nothing_asked_for_the_input_comes_back();
    test_a_voice_in_the_middle_is_left_alone();
    test_reset_forgets_and_nothing_allocates();
    if (g_failures == 0) std::printf("test_speaker_stage: all checks passed\n");
    return g_failures == 0 ? 0 : 1;
}
