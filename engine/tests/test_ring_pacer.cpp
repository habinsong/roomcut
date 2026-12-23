/*
 * The ring pacer and the driver clock it steers, simulated together: a producer
 * writing blocks on the virtual device's clock and a consumer pulling blocks on
 * an output device's clock, both with scheduling jitter, for hours.
 */
#include "RingPacer.hpp"

#include <cstdio>
#include <random>

using namespace roomcut;

static int failures = 0;
#define CHECK(condition, message) do { if (!(condition)) { \
    std::fprintf(stderr, "FAIL: %s (%d)\n", message, __LINE__); ++failures; } } while (0)

namespace {

struct Scenario {
    const char* name;
    uint32_t rate = 96000;
    uint32_t capacity = 8192;
    uint32_t producerBlock = 512;
    uint32_t consumerBlock = 512;
    double devicePpm = 0;        // output device against the host clock
    double measureErrorPpm = 0;  // error of the measured device rate
    double jitterMs = 0.5;
    bool steered = true;         // false: a driver that ignores the correction
    bool reportsBlock = true;    // false: an older driver that leaves writeFrames 0
    uint32_t startBacklog = 0;
    double seconds = 3600;
};

struct Outcome {
    uint64_t underrunFrames = 0;   // after the first minute
    uint64_t overrunBlocks = 0;
    uint64_t skips = 0;
    int32_t finalSlack = 0;
    uint32_t maxFill = 0;          // after the first minute
    double lowPpm = 0, highPpm = 0; // the range of the correction, once settled (300 s)
};

Outcome run(const Scenario& s) {
    std::mt19937 random(7);
    std::uniform_real_distribution<double> jitter(-s.jitterMs / 1000.0, s.jitterMs / 1000.0);
    RingPacer pacer;
    pacer.prepare(s.rate);
    Outcome out;
    const double deviceRate = s.rate * (1.0 + s.devicePpm * 1e-6);
    const double measured = deviceRate * (1.0 + s.measureErrorPpm * 1e-6);
    double scale = 1.0;
    double produceAt = 0.0, consumeAt = 0.0013, steerAt = 1.0;
    double produceDue = produceAt, consumeDue = consumeAt, written = 0.0;
    bool corrected = false;
    int64_t fill = s.startBacklog;
    while (consumeDue < s.seconds) {
        if (produceDue <= consumeDue) {
            if (fill + s.producerBlock > s.capacity) ++out.overrunBlocks;
            else fill += s.producerBlock;
            written = produceDue;
            produceAt += s.producerBlock / (s.rate * scale);
            produceDue = produceAt + jitter(random);
            continue;
        }
        const double now = consumeDue;
        const uint32_t skip = pacer.observe(static_cast<uint32_t>(fill), s.consumerBlock, s.capacity,
            s.reportsBlock ? s.producerBlock : 0, (now - written) * s.rate);
        if (skip) { ++out.skips; fill -= skip; }
        const auto got = std::min<int64_t>(fill, s.consumerBlock);
        if (now > 60.0) {
            out.underrunFrames += s.consumerBlock - got;
            out.maxFill = std::max(out.maxFill, static_cast<uint32_t>(fill));
        }
        fill -= got;
        consumeAt += s.consumerBlock / deviceRate;
        consumeDue = consumeAt + jitter(random);
        if (s.steered && now >= steerAt) {
            steerAt += 1.0;
            const int32_t ppb = clockAdjustPpb(measured, s.rate, pacer.slack(),
                                               RingPacer::cushion(s.rate, s.capacity), s.rate);
            scale = 1.0 + ppb * 1e-9;
            if (now > 300.0) {
                const double ppm = ppb / 1000.0;
                out.lowPpm = corrected ? std::min(out.lowPpm, ppm) : ppm;
                out.highPpm = corrected ? std::max(out.highPpm, ppm) : ppm;
                corrected = true;
            }
        }
    }
    out.finalSlack = pacer.slack();
    std::printf("%-28s underrun=%llu overrun=%llu skips=%llu slack=%d maxFill=%u ppm=[%.1f, %.1f]\n", s.name,
                (unsigned long long)out.underrunFrames, (unsigned long long)out.overrunBlocks,
                (unsigned long long)out.skips, out.finalSlack, out.maxFill, out.lowPpm, out.highPpm);
    return out;
}

void testSteeringKeepsTheRingAtItsCushion() {
    for (const double ppm : {-11.45, 0.855, 100.0, -200.0}) {
        Scenario s{"steered"};
        s.devicePpm = ppm;
        s.measureErrorPpm = 3.0;
        const auto out = run(s);
        CHECK(out.underrunFrames == 0, "a steered clock does not run the ring dry");
        CHECK(out.overrunBlocks == 0 && out.skips == 0, "nor fill it");
        CHECK(out.finalSlack >= 0 && out.finalSlack < 1024, "and what is never needed stays near the cushion");
    }
}

// The correction holds still instead of swinging with the block phase.
void testTheCorrectionHoldsStill() {
    for (const uint32_t rate : {48000u, 96000u, 384000u}) {
        Scenario s{"continuous position"};
        s.rate = rate;
        s.capacity = rate >= 384000 ? 32768 : 8192;
        s.devicePpm = 0.33;
        const auto out = run(s);
        CHECK(out.highPpm - out.lowPpm < 20.0, "within a few ppm of the device");
        CHECK(out.underrunFrames == 0 && out.overrunBlocks == 0 && out.skips == 0, "nothing dropped or dry");

        s.name = "older driver, no block size";
        s.reportsBlock = false;
        const auto old = run(s);
        CHECK(old.underrunFrames == 0 && old.overrunBlocks == 0 && old.skips == 0, "still safe");
    }
}

void testDifferentBlockSizes() {
    Scenario s{"producer 2048, consumer 480"};
    s.producerBlock = 2048;
    s.consumerBlock = 480;
    s.devicePpm = -50.0;
    const auto out = run(s);
    CHECK(out.underrunFrames == 0 && out.overrunBlocks == 0, "large producer blocks are not backlog");
    CHECK(out.skips == 0, "and are never skipped");
}

// The longest IO buffer the host allows, on a backlog, still fits the ring.
void testTheLargestProducerBlockFits() {
    Scenario s{"producer 4096 at 48 kHz"};
    s.rate = 48000;
    s.producerBlock = 4096;
    s.devicePpm = -11.45;
    const auto out = run(s);
    CHECK(out.underrunFrames == 0 && out.overrunBlocks == 0 && out.skips == 0,
          "nothing dropped, nothing run dry");
}

void testWithoutSteeringTheBacklogStaysBounded() {
    Scenario s{"old driver"};
    s.devicePpm = -11.45;
    s.steered = false;
    s.seconds = 7200;
    const auto out = run(s);
    CHECK(out.overrunBlocks == 0, "the pacer skips before the producer has to drop");
    CHECK(out.skips > 0 && out.skips < 20, "rarely");
}

void testAStaleBacklogIsSkippedOnce() {
    Scenario s{"stale backlog"};
    s.startBacklog = 3000;
    s.seconds = 120;
    const auto out = run(s);
    CHECK(out.skips == 1, "left-over audio is skipped in the first window");
    CHECK(out.finalSlack < 1024, "and the delay is gone");
}

void testIdleReportsNothing() {
    RingPacer pacer;
    pacer.prepare(48000);
    for (int i = 0; i < 100; ++i) pacer.observe(1024, 512, 4096);
    CHECK(pacer.slack() != RingPacer::kNoSlack, "playing is measured");
    for (int i = 0; i < 20; ++i) pacer.observe(0, 512, 4096);
    CHECK(pacer.slack() == RingPacer::kNoSlack, "silence from the producer is not");
    CHECK(clockAdjustPpb(47999.0, 48000.0, pacer.slack(), 144, 48000) < 0, "the measured rate still steers");
}

void testCorrectionBounds() {
    CHECK(clockAdjustPpb(48100.0, 48000.0, RingPacer::kNoSlack, 144, 48000) == 0,
          "an unsettled measurement is ignored");
    CHECK(clockAdjustPpb(0.0, 48000.0, RingPacer::kNoSlack, 144, 48000) == 0, "no measurement, no correction");
    CHECK(clockAdjustPpb(48000.0, 48000.0, 100000, 144, 48000) == -200000, "a full ring slows the producer");
    CHECK(clockAdjustPpb(48000.0, 48000.0, -100000, 144, 48000) == 200000, "an empty one speeds it up");
    CHECK(RingPacer::cushion(768000, 4096) == 512, "the cushion fits inside small high-rate rings");
    CHECK(RingPacer::cushion(48000, 4096) == 144, "3 ms otherwise");
}

} // namespace

int main() {
    testSteeringKeepsTheRingAtItsCushion();
    testTheCorrectionHoldsStill();
    testDifferentBlockSizes();
    testTheLargestProducerBlockFits();
    testWithoutSteeringTheBacklogStaysBounded();
    testAStaleBacklogIsSkippedOnce();
    testIdleReportsNothing();
    testCorrectionBounds();
    if (failures) {
        std::fprintf(stderr, "ring_pacer test: %d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("ring_pacer test: ALL PASSED\n");
    return 0;
}
