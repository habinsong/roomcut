// surroundType 4 (Auto) through the whole chain, both outputs.
#include "DSPChain.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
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

constexpr double kFs = 48000.0;

struct Noise {
    uint32_t state;
    explicit Noise(uint32_t seed) : state(seed) {}
    double next() { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state / 4294967296.0 - 0.5; }
};

struct Stereo { std::vector<double> l, r; };

double pink(double white, double (&s)[3]) {
    s[0] = 0.99765 * s[0] + white * 0.0990460;
    s[1] = 0.96300 * s[1] + white * 0.2965164;
    s[2] = 0.57000 * s[2] + white * 1.0526913;
    return s[0] + s[1] + s[2] + white * 0.1848;
}

// Steady band: a centre, two parts panned `sides` strong and uncorrelated sound.
Stereo music(std::size_t n, double ambience, double sides = 1.0) {
    Stereo out{std::vector<double>(n), std::vector<double>(n)};
    Noise c(1), a(2), b(3), u(4), v(5);
    double cs[3] = {}, as[3] = {}, bs[3] = {}, us[3] = {}, vs[3] = {};
    for (std::size_t i = 0; i < n; ++i) {
        const double centre = pink(c.next(), cs), left = pink(a.next(), as), right = pink(b.next(), bs);
        out.l[i] = 0.07 * (centre + sides * (0.9 * left + 0.3 * right) + ambience * pink(u.next(), us));
        out.r[i] = 0.07 * (centre + sides * (0.3 * left + 0.9 * right) + ambience * pink(v.next(), vs));
    }
    return out;
}

// Syllables of 180 ms at 4 Hz with a 400 ms pause every two seconds, centred.
Stereo speech(std::size_t n) {
    Stereo out{std::vector<double>(n), std::vector<double>(n)};
    Noise c(9);
    double cs[3] = {};
    for (std::size_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / kFs, inPhrase = std::fmod(t, 2.0), inBeat = std::fmod(t, 0.25);
        const double open = inPhrase < 1.6 && inBeat < 0.18 ? std::pow(std::sin(M_PI * inBeat / 0.18), 2.0) : 0.0;
        out.l[i] = out.r[i] = 0.2 * (open + 0.002) * pink(c.next(), cs);
    }
    return out;
}

ChainParams with(bool headphone, double surround, double depth = 50.0) {
    ChainParams p = ChainParams::flat();
    p.spatialMode = headphone ? 1.0 : 0.0;
    p.surroundType = surround;
    p.surroundDepth = depth;
    return p;
}

std::unique_ptr<DSPChain> chainWith(double fs, const ChainParams& p) {
    auto chain = std::make_unique<DSPChain>();
    chain->prepare(fs, 2);
    chain->setParams(p);
    chain->reset();
    return chain;
}

struct Heard { double correlation, level; };

// Over the last three seconds, above 300 Hz.
Heard render(const ChainParams& p, const Stereo& in) {
    auto chain = chainWith(kFs, p);
    std::vector<float> x(2 * in.l.size());
    for (std::size_t i = 0; i < in.l.size(); ++i) { x[2 * i] = static_cast<float>(in.l[i]); x[2 * i + 1] = static_cast<float>(in.r[i]); }
    for (std::size_t at = 0; at < in.l.size(); at += 512)
        chain->processInterleaved(x.data() + 2 * at, std::min<std::size_t>(512, in.l.size() - at));
    const double a = 1.0 - std::exp(-2.0 * M_PI * 300.0 / kFs);
    double lowL = 0, lowR = 0, ll = 0, rr = 0, lr = 0;
    const std::size_t from = in.l.size() - static_cast<std::size_t>(3.0 * kFs);
    for (std::size_t i = from; i < in.l.size(); ++i) {
        lowL += a * (x[2 * i] - lowL);
        lowR += a * (x[2 * i + 1] - lowR);
        const double l = x[2 * i] - lowL, r = x[2 * i + 1] - lowR;
        ll += l * l; rr += r * r; lr += l * r;
    }
    return {lr / std::sqrt(ll * rr), 10.0 * std::log10((ll + rr) / (6.0 * kFs))};
}

}  // namespace

static void test_music_opens_up_and_speech_stays() {
    const std::size_t n = static_cast<std::size_t>(9.0 * kFs);
    const Stereo band = music(n, 0.15), voice = speech(n);
    for (bool headphone : {false, true}) {
        const std::string where = headphone ? "headphones" : "speakers";
        const Heard flat = render(with(headphone, 0), band), open = render(with(headphone, 4), band);
        const Heard dry = render(with(headphone, 0), voice), spoken = render(with(headphone, 4), voice);
        std::printf("  %s: music correlation %.2f -> %.2f (%+.1f dB), speech %.3f -> %.3f (%+.1f dB)\n", where.c_str(),
                    flat.correlation, open.correlation, open.level - flat.level,
                    dry.correlation, spoken.correlation, spoken.level - dry.level);
        CHECK(open.correlation < flat.correlation - 0.15, "ordinary stereo music opens up on " + where);
        CHECK(spoken.correlation > 0.95, "a voice stays in the middle on " + where);
        CHECK(std::fabs(open.level - flat.level) < 3.0, "and the level holds on " + where);
    }
}

static void test_the_room_answers_the_programme() {
    const std::size_t n = static_cast<std::size_t>(8.0 * kFs);
    auto settle = [&](const Stereo& in, double offset) {
        SceneAdapter adapter;
        adapter.prepare(kFs);
        adapter.setActive(true, SceneAdapter::kSpeakers);
        adapter.setOffset(offset);
        SceneSplitter splitter;
        splitter.prepare(kFs);
        Noise a(31), b(32);
        for (std::size_t i = 0; i < n; ++i) {
            SceneFrame frame;
            splitter.process(in.l[i], in.r[i], frame);
            const double level = 0.5 * (std::fabs(in.l[i]) + std::fabs(in.r[i]));
            adapter.process(in.l[i], in.r[i], level * 2.0 * a.next(), level * 2.0 * b.next(), splitter.shares());
        }
        return adapter;
    };
    const SceneAdapter close = settle(music(n, 0.1, 0.0), 0.0), wide = settle(music(n, 2.0, 0.0), 0.0), said = settle(speech(n), 0.0);
    const SceneAdapter more = settle(music(n, 0.1, 0.0), 6.0);
    std::printf("  room gain: dry mix %.2f, ambient mix %.2f, speech %.2f; speech score %.2f / %.2f / %.2f\n",
                close.roomGain(), wide.roomGain(), said.roomGain(), close.speech(), wide.speech(), said.speech());
    CHECK(close.roomGain() > 1.3 * wide.roomGain(), "a mix with its own ambience gets less room");
    CHECK(close.speech() < 0.05 && wide.speech() < 0.05 && said.speech() > 0.9, "speech is told from music");
    CHECK(close.roomGain() > 3.0 * said.roomGain(), "speech gets hardly any room");
    CHECK(std::fabs(20.0 * std::log10(more.roomGain() / close.roomGain()) - 6.0) < 0.5, "Surround Depth moves the target by its dB");
}

static void test_a_pause_changes_nothing() {
    SceneAdapter adapter;
    adapter.prepare(kFs);
    adapter.setActive(true, SceneAdapter::kSpeakers);
    const std::size_t n = static_cast<std::size_t>(6.0 * kFs);
    const Stereo in = music(n, 0.2);
    const SceneShares shares{1.0f, 0.1f, 0.5f};
    Noise a(41), b(42);
    for (std::size_t i = 0; i < n; ++i) adapter.process(in.l[i], in.r[i], 0.03 * a.next(), 0.03 * b.next(), shares);
    const double before = adapter.roomGain();
    for (std::size_t i = 0; i < 4 * n; ++i) adapter.process(0.0, 0.0, 0.0, 0.0, shares);
    CHECK(std::fabs(20.0 * std::log10(adapter.roomGain() / before)) < 1.0, "silence leaves the room where it was");
    adapter.setActive(false, SceneAdapter::kSpeakers);
    for (std::size_t i = 0; i < n; ++i) adapter.process(in.l[i], in.r[i], 0.0, 0.0, shares);
    CHECK(adapter.roomGain() == 1.0, "switched off, a picked room is at its own level");
}

static void test_latency_switching_and_memory() {
    for (double fs : {44100.0, 48000.0, 192000.0, 768000.0})
        for (bool headphone : {false, true}) {
            auto chain = chainWith(fs, with(headphone, 4));
            CHECK(chain->latencySeconds() < 0.0085, "Auto stays under 8.5 ms");
        }
    auto chain = chainWith(kFs, with(false, 0));
    const double choices[] = {0, 4, 3, 4, 2, 4, 0, 4, 0};
    std::vector<float> all;
    all.reserve(2 * 512 * 90 * std::size(choices));
    std::size_t n = 0, step = 0;
    float x[2 * 512];
    g_allocated = 0;
    g_counting = true;
    for (double choice : choices) {
        chain->setParams(with(step++ >= 5, choice));
        for (int block = 0; block < 90; ++block) {
            for (int i = 0; i < 512; ++i, ++n) {
                const double t = static_cast<double>(n) / kFs;
                x[2 * i] = static_cast<float>(0.25 * std::sin(2 * M_PI * 180.0 * t) + 0.1 * std::sin(2 * M_PI * 97.0 * t));
                x[2 * i + 1] = static_cast<float>(0.25 * std::sin(2 * M_PI * 180.0 * t) - 0.1 * std::sin(2 * M_PI * 131.0 * t));
            }
            chain->processInterleaved(x, 512);
            all.insert(all.end(), x, x + 1024);
        }
    }
    g_counting = false;
    CHECK(g_allocated == 0, "Auto allocates nothing while rendering or switching");
    double worst = 0.0, peak = 0.0;
    for (std::size_t i = 4096; i < all.size() / 2; ++i)
        for (int c = 0; c < 2; ++c) {
            worst = std::max(worst, std::fabs(static_cast<double>(all[2 * i + c]) - 2.0 * all[2 * i - 2 + c] + all[2 * i - 4 + c]));
            peak = std::max(peak, static_cast<double>(std::fabs(all[2 * i + c])));
        }
    const double tone = peak * std::pow(2 * M_PI * 180.0 / kFs, 2.0);
    std::printf("  switching: largest bend %.1f times that of the tone itself\n", worst / tone);
    CHECK(worst < 6.0 * tone, "switching Auto on, off and between outputs makes no click");
}

int main() {
    test_music_opens_up_and_speech_stays();
    test_the_room_answers_the_programme();
    test_a_pause_changes_nothing();
    test_latency_switching_and_memory();
    if (g_failures == 0) std::printf("test_auto_surround: all checks passed\n");
    return g_failures == 0 ? 0 : 1;
}
