// Track gain: the meter against the EBU Tech 3341 signals, the gain for tracks
// heard before and for the first time, peaks, and the input untouched when off.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>

#include "TrackGain.hpp"

using namespace roomcut;

static int g_failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++g_failures; } } while (0)

using Parts = std::vector<std::pair<double, double>>;   // dBFS peak, seconds

static double measured(double fs, const Parts& parts, double hz = 1000.0) {
    ProgrammeLoudness meter;
    meter.prepare(fs);
    std::size_t n = 0;
    for (const auto& [db, seconds] : parts) {
        const double a = std::pow(10.0, db / 20.0);
        for (std::size_t end = n + static_cast<std::size_t>(seconds * fs); n < end; ++n) {
            const float x = static_cast<float>(a * std::sin(2.0 * M_PI * hz * n / fs));
            const float frame[2] = {x, x};
            meter.process(frame);
        }
    }
    return meter.loudness();
}

static void testMeter() {
    for (double fs : {44100.0, 48000.0, 192000.0}) {
        CHECK(std::fabs(measured(fs, {{-23, 20}}) + 23.0) <= 0.1, "EBU Tech 3341, case 1");
        CHECK(std::fabs(measured(fs, {{-33, 20}}) + 33.0) <= 0.1, "case 2");
    }
    CHECK(std::fabs(measured(48000, {{-36, 10}, {-23, 60}, {-36, 10}}) + 23.0) <= 0.1, "case 3");
    CHECK(std::fabs(measured(48000, {{-72, 10}, {-36, 10}, {-23, 60}, {-36, 10}, {-72, 10}}) + 23.0) <= 0.1, "case 4");
    CHECK(std::fabs(measured(48000, {{-26, 20}, {-20, 20.1}, {-26, 20}}) + 23.0) <= 0.1, "case 5");
    CHECK(measured(48000, {{-120, 5}}) == ProgrammeLoudness::kSilence, "silence has no loudness");
}

struct Player {
    TrackGain gain;
    double fs = 48000.0;
    std::size_t n = 0;
    double largestStepDb = 0.0;
    explicit Player(double rate = 48000.0) : fs(rate) { gain.prepare(fs); }
    // Level of the output's last tenth of a second against the input, dB.
    double play(double db, double seconds) {
        const double a = std::pow(10.0, db / 20.0);
        double applied = gain.gainDb();
        for (std::size_t end = n + static_cast<std::size_t>(seconds * fs); n < end;) {
            float block[2 * 480];
            for (std::size_t f = 0; f < 480; ++f, ++n) block[2 * f] = block[2 * f + 1] = static_cast<float>(a * std::sin(2.0 * M_PI * 1000.0 * n / fs));
            gain.process(block, 480);
            largestStepDb = std::max(largestStepDb, std::fabs(gain.gainDb() - applied));
            applied = gain.gainDb();
        }
        return applied;
    }
};

static TrackGainSettings track(uint64_t id, double expected = -12.0, bool known = false, double peakDb = -120.0) {
    TrackGainSettings s;
    s.on = true;
    s.track = id;
    s.expected = expected;
    s.basis = known ? TrackGainSettings::kTrack : TrackGainSettings::kGuess;
    s.expectedPeakDb = peakDb;
    return s;
}

static void testKnownTrack() {
    Player p;
    p.gain.set(track(1, -9.0, true, 0.0));
    CHECK(std::fabs(p.play(-9.0, 1.0) + 7.0) < 0.05, "a known track has its gain within a second");
    CHECK(std::fabs(p.play(-30.0, 20.0) + 7.0) < 0.01, "and keeps it through quiet passages");
    p.gain.set(track(2, -20.0, true, -3.0));
    CHECK(std::fabs(p.play(-20.0, 1.0) - 2.0) < 0.05, "boost stops 1 dB below full scale");
    p.gain.set(track(3, -20.0, true, -12.0));
    CHECK(std::fabs(p.play(-20.0, 1.0) - 4.0) < 0.05, "and goes further with room");
    CHECK(p.largestStepDb < 2.0, "over a tenth of a second, not at once");
    const TrackLevel level = p.gain.level();
    CHECK(level.track == 3 && level.seconds == 0.0, "the first second belongs to the track before");
    p.play(-20.0, 10.0);
    CHECK(std::fabs(p.gain.level().loudness + 20.0) < 0.1 && std::fabs(p.gain.level().peakDb + 20.0) < 0.1
          && p.gain.level().seconds > 9.0, "the track is measured either way");
}

static void testFirstPlay() {
    Player loud;
    loud.gain.set(track(1));
    CHECK(std::fabs(loud.play(-6.0, 0.9) + 4.0) < 0.05, "a new track starts from the expected loudness");
    CHECK(loud.play(-6.0, 15.0) < -8.0, "louder than expected: most of the way in 15 s");
    CHECK(std::fabs(loud.play(-6.0, 200.0) + 10.0) < 0.2, "and all of it in the end");

    // Quiet intro, then loud: the gain must not have run up to it.
    Player intro;
    intro.gain.set(track(1));
    CHECK(intro.play(-32.0, 15.0) < 4.5, "a quiet intro is not brought up at once");
    intro.play(-8.0, 5.0);
    CHECK(intro.gain.gainDb() < 0.0 && intro.play(-8.0, 60.0) < -6.0, "and the loud part comes down");

    Player quiet;
    quiet.gain.set(track(1));
    CHECK(std::fabs(quiet.play(-24.0, 300.0) - 7.2) < 0.4, "a quiet track comes up");

    // A guess from the artist's tracks is trusted for longer.
    Player usual, like;
    usual.gain.set(track(1, -9.0));
    TrackGainSettings liked = track(1, -9.0);
    liked.basis = TrackGainSettings::kLike;
    like.gain.set(liked);
    CHECK(usual.play(-24.0, 20.0) > like.play(-24.0, 20.0) + 1.5, "a quiet intro moves it less");
    CHECK(std::fabs(like.play(-24.0, 600.0) - 7.0) < 1.0, "a quiet track still comes up");

    // The rate changes with the output device; the estimate stays.
    const double before = loud.gain.gainDb();
    loud.gain.prepare(96000.0);
    loud.fs = 96000.0;
    CHECK(std::fabs(loud.play(-6.0, 0.5) - before) < 0.1, "a new rate keeps the gain");
    TrackGainSettings lower = track(1);
    lower.target = -20.0;
    loud.gain.set(lower);
    CHECK(std::fabs(loud.play(-6.0, 1.0) - before + 4.0) < 0.1, "and so does a new target after it");

    // The app hears of the artist's last track just after this one started.
    Player late;
    late.gain.set(track(1));
    late.play(-20.0, 0.2);
    late.gain.set(liked);
    CHECK(std::fabs(late.play(-20.0, 0.7) + 7.0) < 0.05, "a better guess counts at once");
}

static TrackGainSettings albumTrack(uint64_t id, uint64_t album, uint32_t basis = TrackGainSettings::kGuess,
                                    double loudest = -12.0, double peakDb = -120.0) {
    TrackGainSettings s = track(id, loudest, false, peakDb);
    s.album = album;
    s.basis = basis;
    return s;
}

static void testAlbum() {
    // First time: the first track sets the gain, quieter ones keep it.
    Player p;
    p.gain.set(albumTrack(1, 9));
    CHECK(std::fabs(p.play(-10.0, 0.9) + 2.0) < 0.05, "starts from the usual loudness");
    const double first = p.play(-10.0, 200.0);
    CHECK(std::fabs(first + 4.0) < 0.2, "2 dB above the target of a single track");
    p.gain.set(albumTrack(2, 9));
    p.largestStepDb = 0.0;
    CHECK(std::fabs(p.play(-22.0, 60.0) - first) < 0.01 && p.largestStepDb < 0.01, "a quieter track plays quieter");
    p.gain.set(albumTrack(3, 9));
    const double third = p.play(-7.0, 200.0);
    CHECK(std::fabs(third + 7.0) < 0.2, "a louder one brings the album down");
    p.gain.set(albumTrack(4, 9));
    CHECK(std::fabs(p.play(-15.0, 60.0) - third) < 0.05, "and it stays there");
    p.gain.set(albumTrack(5, 9, TrackGainSettings::kTrack, -10.0));
    CHECK(std::fabs(p.play(-10.0, 5.0) - third) < 0.05, "also when the app has not heard of it yet");
    p.gain.set(track(6, -15.0, true));
    CHECK(std::fabs(p.play(-15.0, 1.0) + 1.0) < 0.05, "a track of no album is on its own");
    p.gain.set(albumTrack(7, 8, TrackGainSettings::kTrack, -9.0));
    CHECK(std::fabs(p.play(-16.0, 30.0) + 5.0) < 0.05, "a measured album has its gain from the start");
    p.gain.set(albumTrack(8, 8, TrackGainSettings::kAlbum, -9.0));
    CHECK(std::fabs(p.play(-25.0, 60.0) + 5.0) < 0.05, "for tracks not measured too");
    CHECK(std::fabs(p.play(-5.0, 200.0) + 9.0) < 0.3, "unless they are louder");

    // Skipping through says nothing about the album.
    Player skip;
    skip.gain.set(albumTrack(1, 9));
    skip.play(-28.0, 5.0);
    skip.gain.set(albumTrack(2, 9));
    CHECK(std::fabs(skip.play(-28.0, 0.9) + 2.0) < 0.05, "a few seconds do not count");

    // A quiet opening does not lift what follows by more than the floor allows.
    Player quiet;
    quiet.gain.set(albumTrack(1, 9));
    CHECK(std::fabs(quiet.play(-32.0, 120.0) - 4.0) < 0.05, "up to 6 dB below the usual loudness");
    // Its peaks count for the whole album.
    Player peaks;
    peaks.gain.set(albumTrack(1, 9, TrackGainSettings::kTrack, -20.0, -4.0));
    CHECK(std::fabs(peaks.play(-20.0, 1.0) - 3.0) < 0.05, "boost leaves room for the album's peak");
    peaks.gain.set(albumTrack(2, 9));
    CHECK(std::fabs(peaks.play(-20.0, 1.0) - 3.0) < 0.05, "and for the next track's");
    peaks.gain.prepare(96000.0);
    peaks.fs = 96000.0;
    CHECK(std::fabs(peaks.play(-20.0, 1.0) - 3.0) < 0.05, "at a new rate as well");
}

static void testOffAndBypass() {
    TrackGain gain;
    gain.prepare(48000.0);
    float block[960], copy[960];
    for (int i = 0; i < 960; ++i) copy[i] = block[i] = static_cast<float>(std::sin(0.37 * i));
    gain.process(block, 480);
    CHECK(std::equal(block, block + 960, copy), "off: the input");
    Player p;
    p.gain.set(track(1, -8.0, true));
    p.play(-8.0, 1.0);
    p.gain.setBypass(true);
    p.play(-8.0, 0.2);
    CHECK(p.gain.gainDb() == 0.0, "bypass: exactly the input");
    p.gain.setBypass(false);
    CHECK(std::fabs(p.play(-8.0, 1.5) + 8.0) < 0.05, "and back");
    TrackGainSettings none = track(0);
    p.gain.set(none);
    CHECK(std::fabs(p.play(-8.0, 1.0) + 8.0) < 0.05, "no track: the last gain stays");
    none.on = false;
    p.gain.set(none);
    p.play(-8.0, 3.0);
    CHECK(p.gain.gainDb() == 0.0, "off: exactly the input again");
    TrackGainSettings target = track(5, -14.0, true);
    p.gain.set(target);
    p.play(-14.0, 1.0);
    target.target = -20.0;
    p.gain.set(target);
    CHECK(std::fabs(p.play(-14.0, 1.0) + 6.0) < 0.05, "a new target applies at once");
}

int main() {
    testMeter();
    testKnownTrack();
    testFirstPlay();
    testAlbum();
    testOffAndBypass();
    if (g_failures == 0) std::printf("all track gain tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
