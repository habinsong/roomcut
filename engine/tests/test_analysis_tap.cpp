#include "AnalysisTap.hpp"
#include "AnalysisWorker.hpp"
#include <chrono>
#include <cmath>
#include <utility>
#include <cstdio>
#include <thread>
#include <vector>

using namespace roomcut;
static int failures = 0;
#define CHECK(condition, message) do { if (!(condition)) { \
    std::fprintf(stderr, "FAIL: %s (%d)\n", message, __LINE__); ++failures; } } while (0)

static std::vector<float> ramp(uint64_t first, uint32_t count) {
    std::vector<float> samples((size_t)count * 2);
    for (uint32_t f = 0; f < count; ++f) {
        samples[f * 2] = (float)(first + f);
        samples[f * 2 + 1] = -samples[f * 2];
    }
    return samples;
}

static bool coherent(const AnalysisWindow& window) {
    if (window.endFrame < AnalysisWindow::kFrames) return false;
    const uint64_t first = window.endFrame - AnalysisWindow::kFrames;
    for (uint32_t f = 0; f < AnalysisWindow::kFrames; ++f) {
        if (window.samples[f * 2] != (float)(first + f)
            || window.samples[f * 2 + 1] != -(float)(first + f)) return false;
    }
    return true;
}

static void testPartialAndMultipleWindows() {
    AnalysisTap tap;
    tap.prepare(48000);
    AnalysisWindow window;
    auto input = ramp(0, 8193);
    tap.push(input.data(), 1023);
    CHECK(!tap.readLatest(window), "a partial window is never exposed");
    tap.push(input.data() + 1023 * 2, 1025);
    CHECK(tap.readLatest(window) && coherent(window), "split callbacks produce one intact window");
    CHECK(window.sampleRate == 48000 && window.endFrame == 2048, "format accompanies its samples");
    tap.push(input.data() + 2048 * 2, 6145);
    CHECK(tap.readLatest(window) && window.endFrame == 8192 && coherent(window),
          "a slow consumer receives the most recent complete window");
    tap.prepare(44100);
    input = ramp(0, 2048);
    tap.push(input.data(), 2048);
    CHECK(tap.readLatest(window) && coherent(window), "format reset drops the partial old window");
    CHECK(window.sampleRate == 44100 && window.generation == tap.generation(), "generation travels with data");
}

// High rates are averaged down so the window keeps spanning the same time.
static void testHighRatesAreAveragedDown() {
    for (const auto& [rate, step] : {std::pair<uint32_t, uint32_t>{88200, 2}, {96000, 2}, {192000, 4},
                                     {384000, 8}, {768000, 17}}) {
        AnalysisTap tap;
        tap.prepare(rate);
        AnalysisWindow window;
        const uint32_t frames = AnalysisWindow::kFrames * step;
        const auto input = ramp(0, frames);
        // Split unevenly, so an average spans two callbacks.
        tap.push(input.data(), 1001);
        tap.push(input.data() + 1001 * 2, frames - 1001);
        CHECK(tap.readLatest(window), "one window per 2048 averaged frames");
        CHECK(window.sampleRate == rate / step && window.endFrame == frames, "labelled with its effective rate");
        CHECK(window.sampleRate >= 44100 && window.sampleRate < 88200, "always near 44.1-48 kHz");
        bool averaged = true;
        for (uint32_t f = 0; f < AnalysisWindow::kFrames; ++f) {
            const float expected = static_cast<float>(f * step) + static_cast<float>(step - 1) / 2.0f;
            averaged &= std::fabs(window.samples[f * 2] - expected) <= expected * 1e-6f + 1e-3f;
            averaged &= window.samples[f * 2 + 1] == -window.samples[f * 2];
        }
        CHECK(averaged, "each frame is the mean of its input frames");
    }
}

static void testConcurrentWrapAndFormatChanges() {
    AnalysisTap tap;
    std::atomic<bool> done{false};
    std::thread producer([&] {
        uint64_t frame = 0;
        for (int block = 0; block < 32000; ++block) {
            if (block % 1000 == 0) {
                tap.prepare(block % 2000 == 0 ? 48000 : 44100);
                frame = 0;
            }
            auto samples = ramp(frame, 257);
            tap.push(samples.data(), 257);
            frame += 257;
        }
        done.store(true, std::memory_order_release);
    });
    AnalysisWindow window;
    bool valid = true;
    uint64_t generation = 0;
    uint32_t reads = 0;
    do {
        if (tap.readLatest(window)) {
            valid &= coherent(window) && window.generation >= generation;
            valid &= window.sampleRate == (window.generation % 2 ? 48000u : 44100u);
            generation = window.generation;
            ++reads;
            std::this_thread::yield();
        }
    } while (!done.load(std::memory_order_acquire));
    producer.join();
    if (tap.readLatest(window)) valid &= coherent(window);
    CHECK(valid && reads > 0, "concurrent overwrites cannot tear samples or their format");
    CHECK(window.generation == tap.generation(), "the final generation remains readable");
}

static void testWorkerDoesNotSmoothAcrossFormats() {
    AnalysisWorker worker;
    worker.start();
    for (const auto [rate, amplitude] : {std::pair{48000u, 0.1f}, {96000u, 0.5f},
                                         {96000u, 0.25f}, {384000u, 0.7f}}) {
        worker.prepare(rate);
        CHECK(!worker.snapshot().valid, "a format reset immediately hides old analysis");
        const uint32_t step = rate / 44100u;  // high rates are averaged down first
        std::vector<float> input((size_t)AnalysisWindow::kFrames * step * 2, amplitude);
        worker.push(input.data(), AnalysisWindow::kFrames * step);
        AnalysisSnapshot snapshot;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        do {
            snapshot = worker.snapshot();
            if (snapshot.valid) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (std::chrono::steady_clock::now() < deadline);
        CHECK(snapshot.valid && snapshot.sampleRate == rate / step, "worker publishes the new format");
        CHECK(std::abs(snapshot.rmsDb - 20 * std::log10(amplitude)) < 0.01,
              "new generations do not inherit the old level's smoothing");
    }
    const auto start = std::chrono::steady_clock::now();
    worker.stop();
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(250),
          "stopping wakes the worker instead of waiting a full analysis interval");
}

int main() {
    testPartialAndMultipleWindows();
    testHighRatesAreAveragedDown();
    testConcurrentWrapAndFormatChanges();
    testWorkerDoesNotSmoothAcrossFormats();
    if (failures == 0) std::puts("all analysis handoff tests passed");
    return failures == 0 ? 0 : 1;
}
