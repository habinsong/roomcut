/*
 * RingPacer.hpp — keeps the shared ring's standing backlog small.
 *
 * The ring is only seen at each read, and it moves in whole blocks: what is left
 * in it jumps by a block as the producer's and consumer's phases slide past each
 * other. Steering on that alone swings the clock back and forth (-200..+150 ppm
 * at 48 kHz in simulation). Given when the producer last wrote and how much, the
 * ring is read as if it filled continuously, which does not jump.
 *
 * The driver's virtual clock and the output device's clock are two different
 * clocks. Left alone, a device 11 ppm slow (measured: iFi USB Audio SE) fills
 * the ring over about an hour of continuous play and then drops a block every
 * few minutes; a fast one runs it dry. The engine measures what is left in the
 * ring after each read and steers the driver's clock so that stays at a small
 * cushion. A backlog that steering cannot drain in time (left over from a
 * stalled or restarted output) is skipped once.
 *
 * The render thread calls observe(); the control thread reads slack(). Pure:
 * no CoreAudio, no Mach, so the whole loop can be simulated.
 */
#ifndef ROOMCUT_RING_PACER_HPP
#define ROOMCUT_RING_PACER_HPP

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace roomcut {

class RingPacer {
public:
    static constexpr int32_t kNoSlack = INT32_MIN;
    static constexpr double kCushionSeconds = 0.003;

    // Control thread, with output IO stopped. `ringRate` is the ring's rate.
    void prepare(uint32_t ringRate) {
        rate_ = std::max(ringRate, 1u);
        consumed_ = 0;
        empty_ = 0;
        low_ = INT32_MAX;
        position_ = 0;
        positions_ = 0;
        slack_.store(kNoSlack, std::memory_order_relaxed);
    }

    // Frames to leave unread in the ring as a margin against scheduling jitter.
    static uint32_t cushion(uint32_t ringRate, uint32_t capacity) {
        const auto wanted = static_cast<uint32_t>(std::lround(ringRate * kCushionSeconds));
        return std::min(wanted, capacity / 8);
    }

    // Render thread, before each read: `available` frames are in the ring and
    // `wanted` are about to be read. `block` is the producer's latest write (0 if
    // it does not say) and `ahead` the frames it has made since then. Returns how
    // many of the oldest frames to skip first (almost always 0).
    uint32_t observe(uint32_t available, uint32_t wanted, uint32_t capacity,
                     uint32_t block = 0, double ahead = 0.0) {
        if (available == 0) {
            // Nothing for 100 ms means nobody is playing: a partial window says
            // nothing about the clocks, and there is nothing to steer.
            empty_ += wanted;
            if (empty_ > rate_ / 10) {
                consumed_ = 0;
                low_ = INT32_MAX;
                position_ = 0;
                positions_ = 0;
                slack_.store(kNoSlack, std::memory_order_relaxed);
                return 0;
            }
        } else {
            empty_ = 0;
        }
        low_ = std::min(low_, static_cast<int32_t>(available) - static_cast<int32_t>(wanted));
        if (block != 0) {
            position_ += static_cast<double>(available) + std::clamp(ahead, 0.0, static_cast<double>(block))
                - static_cast<double>(wanted);
            ++positions_;
            block_ = block;
        }
        consumed_ += wanted;
        if (consumed_ < rate_) return 0;

        // One window (about a second of audio) done. Its lowest slack is what
        // was never needed at any point in it: the standing backlog. To steer,
        // the continuous position less one block says the same thing without
        // depending on where in a block this window happened to read.
        const int32_t low = low_;
        const int32_t standing = positions_ != 0
            ? static_cast<int32_t>(std::lround(position_ / positions_)) - static_cast<int32_t>(block_)
            : low;
        consumed_ = 0;
        low_ = INT32_MAX;
        position_ = 0;
        positions_ = 0;
        slack_.store(standing, std::memory_order_relaxed);

        const int32_t surplus = low - static_cast<int32_t>(cushion(rate_, capacity));
        // About 21 ms of backlog is worth a skip; less is left to the clock. The
        // lowest slack can sit up to one block above the cushion by phase alone,
        // which is never backlog.
        const uint32_t worthIt = std::max(std::min(capacity / 4, rate_ / 48), std::min(block, wanted));
        if (surplus <= static_cast<int32_t>(worthIt)) return 0;
        const auto skip = std::min(static_cast<uint32_t>(surplus), available);
        slack_.store(standing - static_cast<int32_t>(skip), std::memory_order_relaxed);
        return skip;
    }

    // Control thread: the standing slack of the last full window, or kNoSlack
    // while nothing is playing.
    int32_t slack() const { return slack_.load(std::memory_order_relaxed); }

private:
    std::atomic<int32_t> slack_{kNoSlack};
    uint32_t rate_ = 1;
    uint32_t consumed_ = 0;
    uint32_t empty_ = 0;
    int32_t low_ = INT32_MAX;
    double position_ = 0;
    uint32_t positions_ = 0;
    uint32_t block_ = 0;
};

// The driver clock's correction in parts per billion (positive = run faster).
// The measured rate of the output device does most of it; the ring's slack,
// when there is one, takes out what the measurement misses (time constant about
// 20 s).
inline int32_t clockAdjustPpb(double actualRate, double nominalRate,
                              int32_t slack, uint32_t cushion, uint32_t ringRate) {
    double ppb = 0.0;
    if (nominalRate > 0.0 && actualRate > 0.0) {
        const double error = actualRate / nominalRate - 1.0;
        // Real converters are within a few hundred ppm; more than 1000 ppm is
        // a measurement that has not settled.
        if (std::fabs(error) <= 1.0e-3) ppb = error * 1.0e9;
    }
    if (slack != RingPacer::kNoSlack && ringRate > 0) {
        const double seconds = (static_cast<double>(slack) - cushion) / ringRate;
        ppb += std::clamp(-0.05 * seconds * 1.0e9, -200000.0, 200000.0);
    }
    return static_cast<int32_t>(std::lround(std::clamp(ppb, -500000.0, 500000.0)));
}

} // namespace roomcut
#endif
