// SceneSplitter: the parts add up to the delayed input, sources go where they
// were panned, and none of it depends on the stream rate.
#include "SceneSplitter.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <vector>

using namespace roomcut;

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

struct Noise {
    uint32_t state;
    explicit Noise(uint32_t seed) : state(seed) {}
    double next() { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state / 4294967296.0 - 0.5; }
};

// White noise below ~8 kHz at any rate, so every rate hears the same programme.
struct Programme {
    Noise noise;
    double a, y1 = 0.0, y2 = 0.0;
    Programme(uint32_t seed, double fs) : noise(seed), a(1.0 - std::exp(-2.0 * 3.14159265358979 * 4000.0 / fs)) {}
    double next() { y1 += a * (noise.next() - y1); y2 += a * (y1 - y2); return y2; }
};

double db(double ratio) { return 10.0 * std::log10(ratio + 1e-20); }

struct Energies { double centre = 0, pannedL = 0, pannedR = 0, ambience = 0, inL = 0, inR = 0; };

template <class Source>
Energies run(double fs, Source source) {
    auto splitter = std::make_unique<SceneSplitter>();
    splitter->prepare(fs);
    Energies e;
    const std::size_t n = static_cast<std::size_t>(fs * 1.2), from = static_cast<std::size_t>(fs * 0.4);
    for (std::size_t i = 0; i < n; ++i) {
        double l = 0.0, r = 0.0;
        source(l, r);
        SceneFrame s;
        splitter->process(l, r, s);
        if (i < from) continue;
        e.centre += s.centre * s.centre;
        e.pannedL += s.pannedL() * s.pannedL();
        e.pannedR += s.pannedR() * s.pannedR();
        e.ambience += s.ambienceL * s.ambienceL + s.ambienceR * s.ambienceR;
        e.inL += s.dryL * s.dryL;
        e.inR += s.dryR * s.dryR;
    }
    return e;
}

}  // namespace

static void test_the_parts_add_up_to_the_delayed_input() {
    for (double fs : {44100.0, 48000.0, 96000.0, 192000.0, 384000.0, 768000.0}) {
        auto splitter = std::make_unique<SceneSplitter>();
        splitter->prepare(fs);
        const std::size_t delay = splitter->latencyFrames(), n = 20000 + delay;
        std::vector<float> l(n), r(n);
        Noise noise(5);
        for (std::size_t i = 0; i < n; ++i) { l[i] = static_cast<float>(noise.next()); r[i] = static_cast<float>(0.4 * l[i] + noise.next()); }
        double worst = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            SceneFrame s;
            splitter->process(l[i], r[i], s);
            const double sumL = s.centre + s.pannedL() + s.ambienceL, sumR = s.centre + s.pannedR() + s.ambienceR;
            const double wantL = i >= delay ? l[i - delay] : 0.0, wantR = i >= delay ? r[i - delay] : 0.0;
            worst = std::max({worst, std::fabs(sumL - wantL), std::fabs(sumR - wantR)});
        }
        std::printf("  %6.0f Hz: delay %zu frames (%.2f ms), parts against input %.1e\n", fs, delay, 1000.0 * delay / fs, worst);
        CHECK(worst < 1e-6, "centre + panned + ambience is the input");
        CHECK(delay / fs < 0.0065, "the split costs less than 6.5 ms");
    }
}

static void test_sources_go_where_they_were_panned() {
    for (double fs : {48000.0, 192000.0}) {
        Programme voice(11, fs);
        const Energies centre = run(fs, [&](double& l, double& r) { l = r = voice.next(); });
        Programme guitar(12, fs);
        const Energies left = run(fs, [&](double& l, double&) { l = guitar.next(); });
        Programme a(13, fs), b(14, fs);
        const Energies hall = run(fs, [&](double& l, double& r) { l = a.next(); r = b.next(); });
        std::printf("  %6.0f Hz: middle -> centre %.1f dB, its leak to the sides %.1f; hard left -> centre %.1f, ambience %.1f; hall -> ambience %.1f\n", fs,
                    db(2 * centre.centre / (centre.inL + centre.inR)), db((centre.pannedL + centre.pannedR + centre.ambience) / (centre.inL + centre.inR)),
                    db(left.centre / left.inL), db(left.ambience / left.inL), db(hall.ambience / (hall.inL + hall.inR)));
        CHECK(std::fabs(db(2 * centre.centre / (centre.inL + centre.inR))) < 0.3, "a centred voice lands in the centre");
        CHECK(db((centre.pannedL + centre.pannedR + centre.ambience) / (centre.inL + centre.inR)) < -25.0, "and nowhere else");
        CHECK(db(left.centre / left.inL) < -25.0, "a hard-panned source stays out of the centre");
        CHECK(db(left.ambience / left.inL) < -20.0, "and out of the ambience");
        CHECK(db(hall.ambience / (hall.inL + hall.inR)) > -3.5, "an uncorrelated pair is mostly ambience");
    }
}

static void test_centre_amount_leaves_the_middle_in_place() {
    auto splitter = std::make_unique<SceneSplitter>();
    splitter->setCentre(0.0);
    splitter->prepare(48000.0);
    Noise noise(3);
    double centre = 0.0;
    for (int i = 0; i < 48000; ++i) { SceneFrame s; const double v = noise.next(); splitter->process(v, v, s); centre += s.centre * s.centre; }
    CHECK(centre < 1e-9, "centre 0 takes nothing out of the middle");
}

static void test_reset_forgets_and_nothing_allocates() {
    auto splitter = std::make_unique<SceneSplitter>();
    splitter->prepare(192000.0);
    Noise noise(9);
    SceneFrame s;
    g_allocated = 0;
    g_counting = true;
    for (int i = 0; i < 60000; ++i) splitter->process(noise.next(), noise.next(), s);
    splitter->reset();
    g_counting = false;
    CHECK(g_allocated == 0, "processing and reset allocate nothing");
    double after = 0.0;
    for (int i = 0; i < 30000; ++i) { splitter->process(0.0, 0.0, s); after = std::max({after, std::fabs(s.dryL), std::fabs(s.centre), std::fabs(s.ambienceR)}); }
    CHECK(after == 0.0, "nothing of the old programme comes out after a reset");
}

template <std::size_t N>
static void test_the_transform() {
    static Fft<N> fft;
    static float re[N], im[N], lateRe[N], lateIm[N], tailRe[N / 4], tailIm[N / 4];
    Noise noise(5);
    std::vector<double> inRe(N), inIm(N);
    for (std::size_t n = 0; n < N; ++n) {
        re[n] = lateRe[n] = static_cast<float>(noise.next());
        im[n] = lateIm[n] = static_cast<float>(noise.next());
        inRe[n] = re[n];
        inIm[n] = im[n];
    }
    fft.forward(re, im);
    fft.tail(lateRe, lateIm, tailRe, tailIm);
    double off = 0.0, tailOff = 0.0;
    for (std::size_t k = 0; k < N; ++k) {
        double sumRe = 0.0, sumIm = 0.0;
        for (std::size_t n = 0; n < N; ++n) {
            const double angle = -2.0 * 3.14159265358979323846 * static_cast<double>((k * n) % N) / static_cast<double>(N);
            sumRe += inRe[n] * std::cos(angle) - inIm[n] * std::sin(angle);
            sumIm += inRe[n] * std::sin(angle) + inIm[n] * std::cos(angle);
        }
        off = std::max({off, std::fabs(re[k] - sumRe), std::fabs(im[k] - sumIm)});
        if (k >= N - N / 4) {
            const std::size_t t = k - (N - N / 4);
            tailOff = std::max({tailOff, std::fabs(tailRe[t] - sumRe), std::fabs(tailIm[t] - sumIm)});
        }
    }
    const double allowed = 2e-6 * std::sqrt(static_cast<double>(N));
    CHECK(off < allowed, "forward of " + std::to_string(N) + ": " + std::to_string(off));
    CHECK(tailOff < allowed, "tail of " + std::to_string(N) + ": " + std::to_string(tailOff));
}

int main() {
    test_the_transform<16>();
    test_the_transform<32>();
    test_the_transform<512>();
    test_the_transform<1024>();
    test_the_parts_add_up_to_the_delayed_input();
    test_sources_go_where_they_were_panned();
    test_centre_amount_leaves_the_middle_in_place();
    test_reset_forgets_and_nothing_allocates();
    if (g_failures == 0) std::printf("test_scene_splitter: all checks passed\n");
    return g_failures == 0 ? 0 : 1;
}
