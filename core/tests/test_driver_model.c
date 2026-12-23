/*
 * The driver's property model and clock, called the way coreaudiod calls them:
 * through the interface table, with a fake host. The transport is a stub, so
 * this never reaches an engine; the test plays the engine by calling the timing
 * callback the driver registered.
 */
#include "RoomcutDriver.h"
#include "RoomcutTransport.h"
#include "roomcut_volume.h"
#include "roomcut_app_volume.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(condition, message) do { if (!(condition)) { \
    fprintf(stderr, "FAIL: %s (%d)\n", message, __LINE__); ++failures; } } while (0)

/* ---- transport stub ---- */

static Roomcut_TimingFn gTiming = NULL;

void Roomcut_TransportSetRatesChangedCallback(Roomcut_RatesChangedFn fn) { (void)fn; }
void Roomcut_TransportSetTimingCallback(Roomcut_TimingFn fn) { gTiming = fn; }
void Roomcut_TransportStart(uint32_t sampleRate) { (void)sampleRate; }
void Roomcut_TransportSetSampleRate(uint32_t sampleRate) { (void)sampleRate; }
uint32_t Roomcut_PickNominalRate(uint32_t current, const uint32_t* rates, uint32_t count)
{
    (void)rates; (void)count; return current;
}
RoomcutRingHeader* Roomcut_TransportAcquireRing(void) { return NULL; }
void Roomcut_TransportReleaseRing(void) {}

/* ---- fake host ---- */

static int gRequests = 0;
static UInt64 gLastAction = 0;

static OSStatus Host_PropertiesChanged(AudioServerPlugInHostRef host, AudioObjectID object,
                                       UInt32 count, const AudioObjectPropertyAddress addresses[])
{
    (void)host; (void)object; (void)count; (void)addresses; return 0;
}
static OSStatus Host_Request(AudioServerPlugInHostRef host, AudioObjectID device, UInt64 action, void* info)
{
    (void)host; (void)device; (void)info;
    gRequests += 1;
    gLastAction = action;
    return 0;
}
static AudioServerPlugInHostInterface gHost = {
    .PropertiesChanged = Host_PropertiesChanged,
    .RequestDeviceConfigurationChange = Host_Request,
};

/* ---- helpers ---- */

static AudioServerPlugInDriverRef gDriver = NULL;

static OSStatus get(AudioObjectID object, AudioObjectPropertySelector selector,
                    UInt32 room, UInt32* used, void* out)
{
    const AudioObjectPropertyAddress address = {selector, kAudioObjectPropertyScopeGlobal,
                                                kAudioObjectPropertyElementMain};
    return (*gDriver)->GetPropertyData(gDriver, object, 0, &address, 0, NULL, room, used, out);
}

static UInt32 get32(AudioObjectID object, AudioObjectPropertySelector selector)
{
    UInt32 value = 0xFFFFFFFFu, used = 0;
    CHECK(get(object, selector, sizeof(value), &used, &value) == 0 && used == sizeof(value), "read a UInt32");
    return value;
}

/* A fixed-size property must refuse a buffer too small for it, and not write. */
static void expectRefused(AudioObjectID object, AudioObjectPropertySelector selector, UInt32 room)
{
    unsigned char buffer[64];
    memset(buffer, 0xAB, sizeof(buffer));
    UInt32 used = 0;
    CHECK(get(object, selector, room, &used, buffer) == kAudioHardwareBadPropertySizeError,
          "a short buffer is refused");
    for (size_t i = 0; i < sizeof(buffer); ++i) {
        if (buffer[i] != 0xAB) { CHECK(0, "and left untouched"); break; }
    }
}

static void testShortBuffers(void)
{
    expectRefused(kObjectID_Device, kAudioDevicePropertyNominalSampleRate, 4);
    expectRefused(kObjectID_Device, kAudioDevicePropertyDeviceUID, 4);
    expectRefused(kObjectID_Device, kAudioDevicePropertyPreferredChannelLayout, 4);
    expectRefused(kObjectID_Device, kAudioDevicePropertyPreferredChannelsForStereo, 4);
    expectRefused(kObjectID_Stream_Output, kAudioStreamPropertyVirtualFormat, 8);
    expectRefused(kObjectID_Volume_Output_Master, kAudioLevelControlPropertyDecibelRange, 8);

    AudioObjectID first = 0;
    UInt32 used = 0;
    CHECK(get(kObjectID_Device, kAudioObjectPropertyOwnedObjects, sizeof(first), &used, &first) == 0
              && used == sizeof(first) && first == kObjectID_Stream_Output,
          "a list still answers with what fits");
    CHECK(get32(kObjectID_Device, kAudioDevicePropertyZeroTimeStampPeriod) >= 10923u,
          "the zero time stamp period is at least the host's minimum");
}

static void testVolumeCurve(void)
{
    const AudioObjectPropertyAddress scalar = {kAudioLevelControlPropertyScalarValue,
        kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
    const Float32 quarter = 0.25f;
    CHECK((*gDriver)->SetPropertyData(gDriver, kObjectID_Volume_Output_Master, 0, &scalar, 0, NULL,
                                      sizeof(quarter), &quarter) == 0, "set volume");
    Float32 db = 0;
    UInt32 used = 0;
    CHECK(get(kObjectID_Volume_Output_Master, kAudioLevelControlPropertyDecibelValue, sizeof(db), &used, &db) == 0
              && fabsf(db + 32.0f) < 1e-4f, "a quarter of the slider is -32 dB, as macOS does");
    Float32 value = -16.0f;
    CHECK(get(kObjectID_Volume_Output_Master, kAudioLevelControlPropertyConvertDecibelsToScalar,
              sizeof(value), &used, &value) == 0 && fabsf(value - 0.5625f) < 1e-4f, "and back again");
    CHECK(roomcut_volume_gain(0.0f) == 0.0f && roomcut_volume_gain(1.0f) == 1.0f, "silent and unity ends");
}

static void testLatencyReports(void)
{
    CHECK(get32(kObjectID_Device, kAudioDevicePropertyLatency) == 0, "no engine, no latency");

    gTiming(0, 0);
    CHECK(gRequests == 0, "unknown latency changes nothing");
    gTiming(0, 6000);
    CHECK(gRequests == 1 && gLastAction == (kRoomcut_ChangeLatency | 6000u), "the first delay is reported, however small");
    gTiming(0, 6000);
    gTiming(0, 6200);
    CHECK(gRequests == 1, "once, while it is on its way");
    CHECK((*gDriver)->PerformDeviceConfigurationChange(gDriver, kObjectID_Device, gLastAction, NULL) == 0, "apply");
    CHECK(get32(kObjectID_Device, kAudioDevicePropertyLatency) == 288u, "6 ms at 48 kHz");

    gTiming(0, 9000);
    CHECK(gRequests == 1, "a small change is not worth restarting IO");
    gTiming(0, 25000);
    CHECK(gRequests == 2, "a large one is");
    gTiming(0, 27000);
    CHECK(gRequests == 2, "jitter around a pending change is not");
    CHECK((*gDriver)->PerformDeviceConfigurationChange(gDriver, kObjectID_Device, gLastAction, NULL) == 0, "apply");
    CHECK(get32(kObjectID_Device, kAudioDevicePropertyLatency) == 1200u, "25 ms at 48 kHz");

    gTiming(0, 180000);
    CHECK(gRequests == 3, "a new output is reported");
    CHECK((*gDriver)->AbortDeviceConfigurationChange(gDriver, kObjectID_Device, gLastAction, NULL) == 0, "abort");
    gTiming(0, 180000);
    CHECK(gRequests == 4, "an aborted change is asked again");
}

static void testClock(void)
{
    const double ticksPerFrame = 500.0;  /* 24 MHz host clock at 48 kHz */
    const double period = kRoomcut_ZeroTimeStampPeriod * ticksPerFrame;
    RoomcutZeroStamp stamp = {1000.0, 0.0};
    RoomcutClock_Advance(&stamp, 1000.0 + period * 0.99, ticksPerFrame, 1.0);
    CHECK(stamp.sampleTime == 0.0, "no whole period yet");
    RoomcutClock_Advance(&stamp, 1000.0 + period * 2.5, ticksPerFrame, 1.0);
    CHECK(stamp.sampleTime == 2.0 * kRoomcut_ZeroTimeStampPeriod && stamp.hostTicks == 1000.0 + 2.0 * period,
          "two periods");
    const RoomcutZeroStamp before = stamp;
    const double faster = RoomcutClock_Scale(100000);  /* +100 ppm */
    RoomcutClock_Advance(&stamp, stamp.hostTicks + period, ticksPerFrame, faster);
    CHECK(stamp.sampleTime == before.sampleTime + kRoomcut_ZeroTimeStampPeriod, "one more period");
    CHECK(fabs((stamp.hostTicks - before.hostTicks) - period / faster) < 1e-3, "a faster clock takes less time");
    CHECK(RoomcutClock_Scale(2000000000) == RoomcutClock_Scale(ROOMCUT_CLOCK_MAX_ADJUST_PPB), "bounded");

    gTiming(100000, 0);
    pthread_mutex_lock(&gRoomcut.stateMutex);
    CHECK(fabs(gRoomcut.rateScale - 1.0001) < 1e-9, "the engine's correction is applied");
    pthread_mutex_unlock(&gRoomcut.stateMutex);
    CHECK((*gDriver)->PerformDeviceConfigurationChange(gDriver, kObjectID_Device, 96000, NULL) == 0, "new rate");
    pthread_mutex_lock(&gRoomcut.stateMutex);
    CHECK(gRoomcut.rateScale == 1.0 && gRoomcut.sampleRate == 96000.0, "a new rate is measured afresh");
    pthread_mutex_unlock(&gRoomcut.stateMutex);
    CHECK(get32(kObjectID_Device, kAudioDevicePropertyLatency) > 0, "latency survives a rate change");

    CHECK((*gDriver)->StartIO(gDriver, kObjectID_Device, 1) == 0, "start");
    Float64 sample = -1;
    UInt64 host = 0, seed = 0;
    CHECK((*gDriver)->GetZeroTimeStamp(gDriver, kObjectID_Device, 1, &sample, &host, &seed) == 0
              && sample == 0.0 && host > 0, "the timeline starts at zero");
    CHECK((*gDriver)->StopIO(gDriver, kObjectID_Device, 1) == 0, "stop");
}

/* Per-app volume through the interface coreaudiod calls: a client is added,
 * its gain is set as the custom property, and its output is scaled before the
 * mix. */
static void testAppVolume(void)
{
    const AudioServerPlugInClientInfo client = { 7, 1234, true, CFSTR("com.example.player") };
    CHECK((*gDriver)->AddDeviceClient(gDriver, kObjectID_Device, &client) == 0, "add a client");

    AudioServerPlugInCustomPropertyInfo info[2];
    UInt32 used = 0;
    CHECK(get(kObjectID_Device, kAudioObjectPropertyCustomPropertyInfoList, sizeof(info), &used, info) == 0
              && used == sizeof(info) && info[0].mSelector == ROOMCUT_PROPERTY_APP_LIST
              && info[1].mSelector == ROOMCUT_PROPERTY_APP_GAINS
              && info[1].mPropertyDataType == kAudioServerPlugInCustomPropertyDataTypeCFPropertyList,
          "both custom properties are declared");

    CFPropertyListRef list = NULL;
    CHECK(get(kObjectID_Device, ROOMCUT_PROPERTY_APP_LIST, sizeof(list), &used, &list) == 0 && list != NULL
              && CFArrayGetCount((CFArrayRef)list) == 1, "the client is listed");
    if (list != NULL) CFRelease(list);

    const AudioObjectPropertyAddress gainsAddress = { ROOMCUT_PROPERTY_APP_GAINS, kAudioObjectPropertyScopeGlobal,
                                                      kAudioObjectPropertyElementMain };
    Boolean settable = false;
    CHECK((*gDriver)->IsPropertySettable(gDriver, kObjectID_Device, 0, &gainsAddress, &settable) == 0 && settable,
          "the gains can be set");
    const float half = 0.5f;
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberFloatType, &half);
    const void* keys[1] = { CFSTR("com.example.player") };
    const void* values[1] = { number };
    CFDictionaryRef gains = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    const CFPropertyListRef payload = gains;
    CHECK((*gDriver)->SetPropertyData(gDriver, kObjectID_Device, 0, &gainsAddress, 0, NULL,
                                      sizeof(payload), &payload) == 0, "set a gain");
    CFRelease(gains);
    CFRelease(number);

    Boolean willDo = false, inPlace = false;
    CHECK((*gDriver)->WillDoIOOperation(gDriver, kObjectID_Device, 7, kAudioServerPlugInIOOperationProcessOutput,
                                        &willDo, &inPlace) == 0 && willDo && inPlace, "per-client processing");
    CHECK((*gDriver)->StartIO(gDriver, kObjectID_Device, 7) == 0, "start");
    float block[64 * 2];
    for (int i = 0; i < 128; ++i) block[i] = 0.8f;
    AudioServerPlugInIOCycleInfo cycle;
    memset(&cycle, 0, sizeof(cycle));
    CHECK((*gDriver)->DoIOOperation(gDriver, kObjectID_Device, kObjectID_Stream_Output, 7,
                                    kAudioServerPlugInIOOperationProcessOutput, 64, &cycle, block, NULL) == 0, "process");
    CHECK(fabsf(block[0] - 0.4f) < 1e-6f && fabsf(block[127] - 0.4f) < 1e-6f, "scaled by the app's gain");
    CHECK((*gDriver)->StopIO(gDriver, kObjectID_Device, 7) == 0, "stop");
    CHECK((*gDriver)->RemoveDeviceClient(gDriver, kObjectID_Device, &client) == 0, "remove");
}

int main(void)
{
    gDriver = (AudioServerPlugInDriverRef)Roomcut_Create(NULL, kAudioServerPlugInTypeUUID);
    CHECK(gDriver != NULL, "factory");
    CHECK((*gDriver)->Initialize(gDriver, &gHost) == 0 && gTiming != NULL, "initialize registers for timing");
    testShortBuffers();
    testVolumeCurve();
    testLatencyReports();
    testClock();
    testAppVolume();
    if (failures) {
        fprintf(stderr, "driver_model test: %d FAILURE(S)\n", failures);
        return 1;
    }
    printf("driver_model test: ALL PASSED\n");
    return 0;
}
