#ifndef ROOMCUT_ANALYSIS_TAP_HPP
#define ROOMCUT_ANALYSIS_TAP_HPP

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "RealtimeMailbox.hpp"

namespace roomcut {

struct AnalysisWindow {
    static constexpr uint32_t kFrames = 2048;
    static constexpr uint32_t kChannels = 2;
    std::array<float, kFrames * kChannels> samples{};
    uint64_t endFrame = 0;
    uint64_t generation = 0;
    uint32_t sampleRate = 0;
};

// Audio-thread producer / analyzer-thread consumer. A slow analyzer receives
// the latest COMPLETE window; its samples and format are a single snapshot.
//
// The window must span the same time at every output rate, or the bass bins
// (31 Hz and up) cannot be told apart: 2048 frames at 384 kHz is 5 ms. So rates
// of 88.2 kHz and above are averaged down to 44.1-48 kHz first; the window then
// carries that rate. Averaging is a mild low-pass, enough for a display.
class AnalysisTap {
public:
    // Control thread, after output callbacks have been quiesced. The analyzer
    // may keep reading its own slot while the producer starts a new format.
    void prepare(uint32_t sampleRate) {
        step_ = std::max(1u, sampleRate / 44100u);
        rate_ = sampleRate / step_;
        left_ = right_ = 0;
        summed_ = 0;
        filled_ = 0;
        frames_ = 0;
        generation_.fetch_add(1, std::memory_order_release);
    }

    void push(const float* samples, uint32_t frames) {
        if (step_ > 1) {
            pushAveraged(samples, frames);
            return;
        }
        while (frames > 0) {
            auto& window = mailbox_.writable();
            const uint32_t count = std::min(frames, AnalysisWindow::kFrames - filled_);
            std::memcpy(window.samples.data() + filled_ * AnalysisWindow::kChannels, samples,
                        (size_t)count * AnalysisWindow::kChannels * sizeof(float));
            filled_ += count;
            frames_ += count;
            samples += count * AnalysisWindow::kChannels;
            frames -= count;
            if (filled_ == AnalysisWindow::kFrames) publish(window);
        }
    }

    bool readLatest(AnalysisWindow& window) { return mailbox_.readLatest(window); }
    uint64_t generation() const { return generation_.load(std::memory_order_acquire); }

private:
    void publish(AnalysisWindow& window) {
        window.endFrame = frames_;
        window.sampleRate = rate_;
        window.generation = generation_.load(std::memory_order_relaxed);
        mailbox_.publish();
        filled_ = 0;
    }

    void pushAveraged(const float* samples, uint32_t frames) {
        const float scale = 1.0f / static_cast<float>(step_);
        for (uint32_t f = 0; f < frames; ++f) {
            left_ += samples[f * AnalysisWindow::kChannels];
            right_ += samples[f * AnalysisWindow::kChannels + 1];
            ++frames_;
            if (++summed_ < step_) continue;
            auto& window = mailbox_.writable();
            window.samples[filled_ * AnalysisWindow::kChannels] = left_ * scale;
            window.samples[filled_ * AnalysisWindow::kChannels + 1] = right_ * scale;
            left_ = right_ = 0;
            summed_ = 0;
            if (++filled_ == AnalysisWindow::kFrames) publish(window);
        }
    }

    RealtimeMailbox<AnalysisWindow> mailbox_;
    std::atomic<uint64_t> generation_{0};
    uint32_t rate_ = 0;
    uint32_t filled_ = 0;
    uint64_t frames_ = 0;      // input frames seen since prepare()
    uint32_t step_ = 1;        // input frames averaged into one window frame
    uint32_t summed_ = 0;
    float left_ = 0, right_ = 0;
};

} // namespace roomcut
#endif
