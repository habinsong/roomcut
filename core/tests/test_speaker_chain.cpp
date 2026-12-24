// The speaker stage inside the whole chain: free while it is off, honest about
// its delay, silent when it comes and goes, and careful with the headroom.
#include "DSPChain.hpp"

#include <algorithm>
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

ChainParams speakers(double surround, double crosstalk = 0.0, bool ambience = false) {
    ChainParams p = ChainParams::flat();
    p.spatialMode = ambience ? 3.0 : 0.0;
    p.surroundType = surround;
    p.crossfeed = crosstalk;
    return p;
}

std::unique_ptr<DSPChain> chainWith(double fs, const ChainParams& p) {
    auto chain = std::make_unique<DSPChain>();
    chain->prepare(fs, 2);
    chain->setParams(p);
    chain->reset();
    return chain;
}

}  // namespace

static void test_off_touches_nothing() {
    auto chain = chainWith(48000.0, speakers(0.0));
    CHECK(chain->latencySeconds() < 0.0025, "off costs no more than the limiter's look-ahead");
    const std::size_t delay = static_cast<std::size_t>(std::lround(chain->latencySeconds() * 48000.0));
    std::vector<float> in(2 * 24000), out;
    Noise noise(1);
    for (float& v : in) v = static_cast<float>(noise.next());
    out = in;
    chain->processInterleaved(out.data(), out.size() / 2);
    bool same = true;
    for (std::size_t i = delay; i < in.size() / 2; ++i) same = same && out[2 * i] == in[2 * (i - delay)] && out[2 * i + 1] == in[2 * (i - delay) + 1];
    CHECK(same, "with every speaker effect off the samples come out as they went in");
}

static void test_the_reported_latency_is_the_real_one() {
    for (double fs : {44100.0, 48000.0, 96000.0, 192000.0, 384000.0, 768000.0}) {
        for (const ChainParams& p : {speakers(0, 60), speakers(0, 0, true), speakers(2), speakers(3)}) {
            auto chain = chainWith(fs, p);
            const double said = chain->latencySeconds();
            CHECK(said < 0.0085, "the speaker stage keeps the whole chain under 8.5 ms");
            // A click in the middle of the image passes the stage untouched.
            const std::size_t n = static_cast<std::size_t>(fs * 0.4), at = n / 2;
            std::vector<float> x(2 * n, 0.0f);
            x[2 * at] = x[2 * at + 1] = 0.5f;
            chain->processInterleaved(x.data(), n);
            std::size_t peak = 0;
            for (std::size_t i = 0; i < n; ++i) if (std::fabs(x[2 * i]) > std::fabs(x[2 * peak])) peak = i;
            const double real = (static_cast<double>(peak) - static_cast<double>(at)) / fs;
            CHECK(std::fabs(real - said) < 1.5 / fs, "at " + std::to_string(fs) + " Hz reported " + std::to_string(said * 1e3) + " ms, arrives after " + std::to_string(real * 1e3));
        }
    }
}

// A quiet low tone, so any step stands out: the largest second difference while
// the stage comes and goes against the largest one while it simply runs.
static void test_switching_makes_no_click() {
    const double fs = 48000.0;
    const ChainParams choices[] = {speakers(0), speakers(3), speakers(2), speakers(0, 70), speakers(0, 0, true), speakers(0), speakers(3, 100), speakers(0)};
    auto chain = chainWith(fs, choices[0]);
    std::vector<float> all;
    std::size_t n = 0;
    for (const ChainParams& p : choices) {
        chain->setParams(p);
        for (int block = 0; block < 90; ++block) {
            float x[2 * 512];
            for (int i = 0; i < 512; ++i, ++n) {
                const double t = static_cast<double>(n) / fs;
                x[2 * i] = static_cast<float>(0.25 * std::sin(2 * M_PI * 180.0 * t) + 0.1 * std::sin(2 * M_PI * 97.0 * t));
                x[2 * i + 1] = static_cast<float>(0.25 * std::sin(2 * M_PI * 180.0 * t) - 0.1 * std::sin(2 * M_PI * 131.0 * t));
            }
            if (block == 45) chain->setSpeakerAngle(&p - choices & 1 ? 30.0 : 60.0);
            chain->processInterleaved(x, 512);
            all.insert(all.end(), x, x + 1024);
        }
    }
    double worst = 0.0, peak = 0.0;
    for (std::size_t i = 4096; i + 4 < all.size() / 2; ++i) {   // past the start of the tone
        for (int c = 0; c < 2; ++c) {
            worst = std::max(worst, std::fabs(static_cast<double>(all[2 * i + c]) - 2.0 * all[2 * i - 2 + c] + all[2 * i - 4 + c]));
            peak = std::max(peak, static_cast<double>(std::fabs(all[2 * i + c])));
        }
    }
    // 180 Hz at the largest level seen bends by this much per sample squared.
    const double tone = peak * std::pow(2 * M_PI * 180.0 / fs, 2.0);
    std::printf("  switching: largest bend %.1f times that of the tone itself\n", worst / tone);
    CHECK(worst < 6.0 * tone, "switching between the choices makes no click");
}

// The largest second difference in the half second after each change, against
// the tone before and after it.
static void test_changes_behind_the_stage_make_no_click() {
    for (double fs : {48000.0, 192000.0}) {
        ChainParams p = ChainParams::flat();
        p.spatialMode = 1.0;
        p.surroundType = 3.0;
        p.roomType = 1.0;
        p.roomAmount = 90.0;
        auto chain = chainWith(fs, p);
        chain->setHeadPose(20.0, true);
        std::vector<float> all;
        std::size_t n = 0;
        auto play = [&](double seconds) {
            for (std::size_t k = 0; k < static_cast<std::size_t>(seconds * fs / 256.0); ++k) {
                float x[2 * 256];
                for (int i = 0; i < 256; ++i, ++n) {
                    const double t = 2 * M_PI * 122.0 * static_cast<double>(n) / fs;
                    x[2 * i] = static_cast<float>(0.17 * std::sin(t));
                    x[2 * i + 1] = static_cast<float>(0.15 * std::sin(t + 0.5));
                }
                chain->processInterleaved(x, 256);
                all.insert(all.end(), x, x + 512);
            }
        };
        auto bend = [&](std::size_t from, std::size_t to) {
            double worst = 0.0;
            for (std::size_t i = 2 * from; i < 2 * to; ++i)
                worst = std::max(worst, std::fabs(static_cast<double>(all[i]) - 2.0 * all[i - 2] + all[i - 4]));
            return worst;
        };
        const std::size_t tail = static_cast<std::size_t>(0.1 * fs);
        auto check = [&](const char* what, double allowed) {
            const std::size_t at = all.size() / 2;
            const double before = bend(at - tail, at);
            return [&, what, allowed, at, before]() {
                play(0.7);
                const std::size_t end = all.size() / 2;
                const double extra = bend(at, end) - 1.3 * std::max(before, bend(end - tail, end));
                CHECK(extra < allowed, std::string(what) + " at " + std::to_string(fs) + " Hz bends the wave by " + std::to_string(extra));
            };
        };
        play(1.0);
        auto on = check("linear phase on", 1.5e-3);
        chain->setLinearPhase(true);
        on();
        auto off = check("linear phase off", 1.5e-3);
        chain->setLinearPhase(false);
        off();
        auto rest = check("suspending the stage", 1.5e-3);
        chain->setSpatialSuspended(true);
        rest();
        auto moved = check("headphones to speakers while suspended", 1.5e-3);
        p.spatialMode = 0.0;
        chain->setParams(p);
        moved();
        auto back = check("back to headphones while suspended", 1.5e-3);
        p.spatialMode = 1.0;
        chain->setParams(p);
        back();
    }
}

// Loud, wide and touching full scale: the case the filters have no room for.
static void test_the_headroom_guard_spares_the_limiter() {
    const double fs = 48000.0;
    auto chain = chainWith(fs, speakers(3));
    Noise a(21), b(22);
    double la = 0, lb = 0;
    std::vector<float> x(2 * 480);
    double early = 0.0, late = 0.0, worst = 0.0;
    for (int block = 0; block < 1500; ++block) {   // 15 s
        for (int i = 0; i < 480; ++i) {
            la += 0.05 * (a.next() - la);
            lb += 0.05 * (b.next() - lb);
            x[2 * i] = static_cast<float>(std::clamp(9.0 * la, -1.0, 1.0));
            x[2 * i + 1] = static_cast<float>(std::clamp(9.0 * lb, -1.0, 1.0));
        }
        chain->processInterleaved(x.data(), 480);
        const double reduction = chain->limiterGainReductionDb();
        if (block < 50) early = std::max(early, reduction);
        if (block >= 1000) late += reduction / 500.0;
        for (float v : x) worst = std::max(worst, static_cast<double>(std::fabs(v)));
    }
    std::printf("  full-scale wide programme in 3D: limiter takes off %.1f dB at first, %.1f dB on average once settled\n", early, late);
    CHECK(worst <= 1.0, "nothing leaves above full scale");
    CHECK(late < 2.5, "the limiter is left with only its share");
}

static void test_nothing_allocates() {
    auto chain = chainWith(96000.0, speakers(3));
    std::vector<float> x(2 * 512, 0.1f);
    g_allocated = 0;
    g_counting = true;
    for (int i = 0; i < 400; ++i) {
        if (i % 50 == 0) chain->setParams(speakers(i / 50 % 4, i % 100, i % 3 == 0));
        if (i % 30 == 0) chain->setSpeakerAngle(20.0 + i % 50);
        chain->processInterleaved(x.data(), 512);
    }
    g_counting = false;
    CHECK(g_allocated == 0, "rendering, switching and moving the speakers allocate nothing");
}

int main() {
    test_off_touches_nothing();
    test_the_reported_latency_is_the_real_one();
    test_switching_makes_no_click();
    test_changes_behind_the_stage_make_no_click();
    test_the_headroom_guard_spares_the_limiter();
    test_nothing_allocates();
    if (g_failures == 0) std::printf("test_speaker_chain: all checks passed\n");
    return g_failures == 0 ? 0 : 1;
}
