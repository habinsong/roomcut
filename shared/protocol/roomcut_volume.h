/*
 * roomcut_volume.h — the software volume curve, shared by the driver (what the
 * volume control reports) and the engine (what it applies to outputs that have
 * no hardware volume), so the two can never disagree.
 *
 * The curve is the one macOS applies to its own outputs: dB = min × (1 − √s).
 * Measured 2026-12-23 on the Mac mini speakers, an iFi USB DAC and an NK1 USB
 * dongle, each at its current setting (s 0.25 → −31.75 dB of a −63.5 dB range).
 * A linear gain (s = amplitude) is only −12 dB at a quarter of the slider, which
 * leaves the lower half of the volume keys with almost no effect.
 */
#ifndef ROOMCUT_VOLUME_H
#define ROOMCUT_VOLUME_H

#include <math.h>

#define ROOMCUT_VOLUME_MIN_DB (-64.0f)

static inline float roomcut_volume_scalar_to_db(float scalar)
{
    if (!(scalar > 0.0f)) return ROOMCUT_VOLUME_MIN_DB;
    if (scalar >= 1.0f) return 0.0f;
    return ROOMCUT_VOLUME_MIN_DB * (1.0f - sqrtf(scalar));
}

static inline float roomcut_volume_db_to_scalar(float db)
{
    if (!(db > ROOMCUT_VOLUME_MIN_DB)) return 0.0f;
    if (db >= 0.0f) return 1.0f;
    const float root = 1.0f - db / ROOMCUT_VOLUME_MIN_DB;
    return root * root;
}

/* Amplitude for a volume scalar; the bottom of the slider is silence, not −64 dB. */
static inline float roomcut_volume_gain(float scalar)
{
    if (!(scalar > 0.0f)) return 0.0f;
    return powf(10.0f, roomcut_volume_scalar_to_db(scalar) / 20.0f);
}

#endif /* ROOMCUT_VOLUME_H */
