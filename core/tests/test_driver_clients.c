/* The driver's client table: who is listed, and how loud each app is mixed. */
#include <CoreFoundation/CoreFoundation.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "RoomcutClients.h"
#include "roomcut_app_volume.h"

static int failures;
#define CHECK(condition, message) do { if (!(condition)) { fprintf(stderr, "FAIL: %s\n", message); ++failures; } } while (0)

static bool set_gain(const char* bundle, float gain)
{
    CFStringRef key = CFStringCreateWithCString(NULL, bundle, kCFStringEncodingUTF8);
    CFNumberRef value = CFNumberCreate(NULL, kCFNumberFloatType, &gain);
    const void* keys[1] = { key };
    const void* values[1] = { value };
    CFDictionaryRef gains = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    const bool accepted = Roomcut_ClientsSetGains(gains);
    CFRelease(gains);
    CFRelease(value);
    CFRelease(key);
    return accepted;
}

static void block(float* samples, int frames)
{
    for (int i = 0; i < frames * 2; ++i) samples[i] = 1.0f;
}

static bool set_two_gains(const char* first, float firstGain, const char* second, float secondGain)
{
    CFStringRef keys[2] = { CFStringCreateWithCString(NULL, first, kCFStringEncodingUTF8),
                            CFStringCreateWithCString(NULL, second, kCFStringEncodingUTF8) };
    CFNumberRef values[2] = { CFNumberCreate(NULL, kCFNumberFloatType, &firstGain),
                              CFNumberCreate(NULL, kCFNumberFloatType, &secondGain) };
    CFDictionaryRef gains = CFDictionaryCreate(NULL, (const void**)keys, (const void**)values, 2,
                                               &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const bool accepted = Roomcut_ClientsSetGains(gains);
    CFRelease(gains);
    for (int i = 0; i < 2; ++i) { CFRelease(keys[i]); CFRelease(values[i]); }
    return accepted;
}

/* The level a client's block comes out at once any ramp has finished. */
static float level_of(uint32_t clientID)
{
    float samples[64];
    for (int pass = 0; pass < 2; ++pass) {
        block(samples, 32);
        Roomcut_ClientsProcess(clientID, samples, 32, 2);
    }
    return samples[63];
}

/* Longer than the driver waits before a client counts as stopped. */
static void fall_quiet(void) { usleep(1100000); }

static int count_true(CFStringRef key)
{
    int count = 0;
    CFArrayRef list = Roomcut_ClientsCopyList();
    for (CFIndex i = 0; i < CFArrayGetCount(list); ++i)
        if (CFDictionaryGetValue((CFDictionaryRef)CFArrayGetValueAtIndex(list, i), key) == kCFBooleanTrue) ++count;
    CFRelease(list);
    return count;
}

/* The largest step between neighbouring frames, and the level at the end. */
static float largest_step(const float* samples, int frames, float previous)
{
    float largest = 0.0f;
    for (int f = 0; f < frames; ++f) {
        const float step = fabsf(samples[f * 2] - previous);
        if (step > largest) largest = step;
        previous = samples[f * 2];
    }
    return largest;
}

int main(void)
{
    enum { kFrames = 512 };
    float samples[kFrames * 2];

    Roomcut_ClientsAdd(11, 500, CFSTR("com.example.music"));
    Roomcut_ClientsAdd(12, 501, CFSTR("com.example.call"));
    Roomcut_ClientsAdd(13, 502, NULL);
    CHECK(count_true(CFSTR(ROOMCUT_APP_KEY_PLAYED)) == 0, "connected is not yet played");

    block(samples, kFrames);
    Roomcut_ClientsProcess(11, samples, kFrames, 2);
    CHECK(samples[0] == 1.0f && samples[kFrames * 2 - 1] == 1.0f, "untouched at full volume");

    CHECK(set_gain("com.example.music", 0.25f), "a dictionary of numbers is accepted");
    block(samples, kFrames);
    Roomcut_ClientsProcess(11, samples, kFrames, 2);
    CHECK(largest_step(samples, kFrames, 1.0f) < 0.01f, "the change is ramped, not stepped");
    CHECK(fabsf(samples[kFrames * 2 - 1] - 0.25f) < 1e-4f, "and arrives by the end of the block");
    CHECK(samples[10] == samples[11], "both channels alike");
    block(samples, kFrames);
    Roomcut_ClientsProcess(11, samples, kFrames, 2);
    CHECK(samples[0] == 0.25f && samples[kFrames * 2 - 1] == 0.25f, "then stays there");

    block(samples, kFrames);
    Roomcut_ClientsProcess(12, samples, kFrames, 2);
    CHECK(samples[kFrames * 2 - 1] == 1.0f, "other apps are left alone");
    Roomcut_ClientsProcess(99, samples, kFrames, 2);
    CHECK(samples[0] == 1.0f, "an unknown client is left alone");

    /* A client that appears later, and one that starts again, begin at their
     * gain instead of ramping down from full. */
    Roomcut_ClientsAdd(14, 503, CFSTR("com.example.music"));
    block(samples, kFrames);
    Roomcut_ClientsProcess(14, samples, kFrames, 2);
    CHECK(samples[0] == 0.25f, "a new client of a turned-down app starts turned down");
    CHECK(count_true(CFSTR(ROOMCUT_APP_KEY_PLAYING)) == 3, "every client with output is playing, told or not");
    fall_quiet();
    CHECK(count_true(CFSTR(ROOMCUT_APP_KEY_PLAYING)) == 0, "one without output for a second is not");
    CHECK(count_true(CFSTR(ROOMCUT_APP_KEY_PLAYED)) == 3, "but is still known to have played");
    CHECK(set_gain("com.example.music", 0.0f), "mute");
    block(samples, kFrames);
    Roomcut_ClientsProcess(11, samples, kFrames, 2);
    CHECK(samples[0] == 0.0f, "restarted while muted: silent from the first frame");
    block(samples, kFrames);
    Roomcut_ClientsProcess(14, samples, kFrames, 2);
    CHECK(samples[0] == 0.0f, "and so is the other");

    CHECK(set_gain("com.example.music", 7.0f), "out of range is accepted");
    block(samples, kFrames);
    Roomcut_ClientsProcess(11, samples, kFrames, 2);
    block(samples, kFrames);
    Roomcut_ClientsProcess(11, samples, kFrames, 2);
    CHECK(samples[0] == 1.0f, "but never amplifies");

    CHECK(!Roomcut_ClientsSetGains(CFSTR("loud")), "not a dictionary");
    CHECK(!Roomcut_ClientsSetGains(NULL), "nothing");
    {
        const void* keys[1] = { CFSTR("com.example.music") };
        const void* values[1] = { CFSTR("0.5") };
        CFDictionaryRef wrong = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);
        CHECK(!Roomcut_ClientsSetGains(wrong), "a gain that is not a number");
        CFRelease(wrong);
    }

    CFArrayRef list = Roomcut_ClientsCopyList();
    CHECK(CFArrayGetCount(list) == 4, "every client is listed");
    int nameless = 0;
    for (CFIndex i = 0; i < CFArrayGetCount(list); ++i) {
        CFDictionaryRef entry = (CFDictionaryRef)CFArrayGetValueAtIndex(list, i);
        CFStringRef bundle = (CFStringRef)CFDictionaryGetValue(entry, CFSTR(ROOMCUT_APP_KEY_BUNDLE));
        if (CFStringGetLength(bundle) == 0) ++nameless;
    }
    CHECK(nameless == 1, "a client without a bundle ID is listed as such");
    CFRelease(list);

    Roomcut_ClientsRemove(11);
    Roomcut_ClientsRemove(14);
    list = Roomcut_ClientsCopyList();
    CHECK(CFArrayGetCount(list) == 2, "removed clients are gone");
    CFRelease(list);
    block(samples, kFrames);
    Roomcut_ClientsProcess(11, samples, kFrames, 2);
    CHECK(samples[0] == 1.0f, "a removed client is no longer scaled");

    /* Two apps playing through processes with one bundle ID (WebKit's). */
    Roomcut_ClientsAdd(20, 600, CFSTR("com.apple.WebKit.GPU"));
    Roomcut_ClientsAdd(21, 601, CFSTR("com.apple.WebKit.GPU"));
    CHECK(set_two_gains("pid:600", 0.5f, "com.example.music", 1.0f), "a process can be named");
    CHECK(level_of(20) == 0.5f && level_of(21) == 1.0f, "only that process is turned down");
    CHECK(set_two_gains("com.apple.WebKit.GPU", 0.25f, "pid:601", 1.0f), "a bundle and one process of it");
    CHECK(level_of(20) == 0.25f && level_of(21) == 1.0f, "the process's own entry wins");
    Roomcut_ClientsAdd(22, 601, CFSTR("com.apple.WebKit.GPU"));
    CHECK(level_of(22) == 1.0f, "a new client of that process starts at its level");

    list = Roomcut_ClientsCopyList();
    CFDictionaryRef first = (CFDictionaryRef)CFArrayGetValueAtIndex(list, 0);
    CHECK(CFDictionaryGetValue(first, CFSTR(ROOMCUT_APP_KEY_PER_PROCESS)) == kCFBooleanTrue,
          "the list says processes can be set alone");
    CFRelease(list);

    if (failures == 0) { printf("all driver-client checks passed\n"); return 0; }
    fprintf(stderr, "%d driver-client check(s) failed\n", failures);
    return 1;
}
