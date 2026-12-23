/*
 * RoomcutClock.h — the virtual device's sample clock, kept pure so it can be
 * tested without coreaudiod.
 *
 * GetZeroTimeStamp() relates sample time to host time in whole periods. The
 * engine steers the rate of this clock to the real output device's (see
 * RoomcutHealthReply.clockAdjustPpb), so the ring neither fills nor drains over
 * hours. Advancing from the last reported stamp, rather than recomputing from
 * the anchor, lets the rate change without the timeline jumping.
 */
#ifndef ROOMCUT_CLOCK_H
#define ROOMCUT_CLOCK_H

#include <math.h>
#include <stdint.h>

/* The host refuses a period below 10923 frames (AudioServerPlugIn.h). */
#define kRoomcut_ZeroTimeStampPeriod 16384u

/* Largest correction the driver applies: real devices are within ±200 ppm. */
#define ROOMCUT_CLOCK_MAX_ADJUST_PPB 500000

typedef struct {
    double hostTicks;   /* host time of the last zero time stamp     */
    double sampleTime;  /* sample time of the last zero time stamp   */
} RoomcutZeroStamp;

/* Rate multiplier for a correction in parts per billion (positive = faster). */
static inline double RoomcutClock_Scale(int32_t ppb)
{
    if (ppb > ROOMCUT_CLOCK_MAX_ADJUST_PPB) ppb = ROOMCUT_CLOCK_MAX_ADJUST_PPB;
    if (ppb < -ROOMCUT_CLOCK_MAX_ADJUST_PPB) ppb = -ROOMCUT_CLOCK_MAX_ADJUST_PPB;
    return 1.0 + (double)ppb * 1.0e-9;
}

/* Move the stamp forward by every whole period that has passed by `nowTicks`. */
static inline void RoomcutClock_Advance(RoomcutZeroStamp* stamp, double nowTicks,
                                        double ticksPerFrame, double rateScale)
{
    if (!(ticksPerFrame > 0.0) || !(rateScale > 0.0)) return;
    const double periodTicks = (double)kRoomcut_ZeroTimeStampPeriod * ticksPerFrame / rateScale;
    const double elapsed = nowTicks - stamp->hostTicks;
    if (!(elapsed >= periodTicks)) return;
    const double periods = floor(elapsed / periodTicks);
    stamp->hostTicks += periods * periodTicks;
    stamp->sampleTime += periods * (double)kRoomcut_ZeroTimeStampPeriod;
}

#endif /* ROOMCUT_CLOCK_H */
