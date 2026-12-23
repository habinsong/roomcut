/*
 * RoomcutClients.c — see RoomcutClients.h.
 *
 * A fixed table: the IO thread scans it without locks, so a slot is published
 * by storing its client ID last (release) and retired by clearing it first.
 */
#include "RoomcutClients.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

#include "roomcut_app_volume.h"

typedef struct {
    _Atomic uint32_t clientID;   /* 0 = free */
    _Atomic uint32_t gainBits;   /* float bits: the gain asked for */
    _Atomic bool     running;
    float            applied;    /* where the IO thread's ramp stands */
    pid_t            pid;        /* pid and bundleID: under gMutex */
    CFStringRef      bundleID;
} RoomcutClientSlot;

static pthread_mutex_t   gMutex = PTHREAD_MUTEX_INITIALIZER;
static RoomcutClientSlot gSlots[kRoomcut_MaxClients];
static CFDictionaryRef   gGains;   /* bundle ID -> CFNumber, or NULL */

static uint32_t bits_of(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static float value_of(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

/* gMutex held. */
static float gain_for(CFStringRef bundleID)
{
    float gain = 1.0f;
    if (gGains != NULL && bundleID != NULL) {
        CFNumberRef number = (CFNumberRef)CFDictionaryGetValue(gGains, bundleID);
        if (number != NULL && !CFNumberGetValue(number, kCFNumberFloatType, &gain)) gain = 1.0f;
    }
    if (!(gain >= 0.0f)) return 0.0f;
    return gain > 1.0f ? 1.0f : gain;
}

static RoomcutClientSlot* slot_of(uint32_t clientID)
{
    if (clientID == 0) return NULL;
    for (int i = 0; i < kRoomcut_MaxClients; ++i)
        if (atomic_load_explicit(&gSlots[i].clientID, memory_order_acquire) == clientID) return &gSlots[i];
    return NULL;
}

void Roomcut_ClientsAdd(uint32_t clientID, pid_t pid, CFStringRef bundleID)
{
    if (clientID == 0) return;
    pthread_mutex_lock(&gMutex);
    RoomcutClientSlot* slot = slot_of(clientID);
    for (int i = 0; slot == NULL && i < kRoomcut_MaxClients; ++i)
        if (atomic_load_explicit(&gSlots[i].clientID, memory_order_relaxed) == 0) slot = &gSlots[i];
    if (slot != NULL) {
        atomic_store_explicit(&slot->clientID, 0, memory_order_release);
        if (slot->bundleID != NULL) CFRelease(slot->bundleID);
        slot->bundleID = bundleID != NULL ? CFStringCreateCopy(kCFAllocatorDefault, bundleID) : NULL;
        slot->pid = pid;
        const float gain = gain_for(slot->bundleID);
        slot->applied = gain;
        atomic_store_explicit(&slot->gainBits, bits_of(gain), memory_order_relaxed);
        atomic_store_explicit(&slot->running, false, memory_order_relaxed);
        atomic_store_explicit(&slot->clientID, clientID, memory_order_release);
    }
    pthread_mutex_unlock(&gMutex);
}

void Roomcut_ClientsRemove(uint32_t clientID)
{
    pthread_mutex_lock(&gMutex);
    RoomcutClientSlot* slot = slot_of(clientID);
    if (slot != NULL) {
        atomic_store_explicit(&slot->clientID, 0, memory_order_release);
        if (slot->bundleID != NULL) CFRelease(slot->bundleID);
        slot->bundleID = NULL;
    }
    pthread_mutex_unlock(&gMutex);
}

void Roomcut_ClientsSetRunning(uint32_t clientID, bool running)
{
    pthread_mutex_lock(&gMutex);
    RoomcutClientSlot* slot = slot_of(clientID);
    if (slot != NULL) {
        /* Before its first cycle: start at the gain asked for, not on the way
         * to it. */
        if (running) slot->applied = value_of(atomic_load_explicit(&slot->gainBits, memory_order_relaxed));
        atomic_store_explicit(&slot->running, running, memory_order_relaxed);
    }
    pthread_mutex_unlock(&gMutex);
}

void Roomcut_ClientsProcess(uint32_t clientID, float* samples, uint32_t frames, uint32_t channels)
{
    RoomcutClientSlot* slot = slot_of(clientID);
    if (slot == NULL || samples == NULL || frames == 0) return;
    const float target = value_of(atomic_load_explicit(&slot->gainBits, memory_order_relaxed));
    const float from = slot->applied;
    if (from == 1.0f && target == 1.0f) return;
    const float step = (target - from) / (float)frames;
    float gain = from;
    for (uint32_t frame = 0; frame < frames; ++frame) {
        gain += step;
        for (uint32_t channel = 0; channel < channels; ++channel)
            samples[frame * channels + channel] *= gain;
    }
    slot->applied = target;
}

CFArrayRef Roomcut_ClientsCopyList(void)
{
    CFMutableArrayRef list = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
    pthread_mutex_lock(&gMutex);
    for (int i = 0; i < kRoomcut_MaxClients; ++i) {
        RoomcutClientSlot* slot = &gSlots[i];
        if (atomic_load_explicit(&slot->clientID, memory_order_relaxed) == 0) continue;
        const int pid = (int)slot->pid;
        CFNumberRef number = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &pid);
        const void* keys[3] = { CFSTR(ROOMCUT_APP_KEY_PID), CFSTR(ROOMCUT_APP_KEY_BUNDLE),
                                CFSTR(ROOMCUT_APP_KEY_PLAYING) };
        const void* values[3] = {
            number,
            slot->bundleID != NULL ? slot->bundleID : CFSTR(""),
            atomic_load_explicit(&slot->running, memory_order_relaxed) ? kCFBooleanTrue : kCFBooleanFalse,
        };
        CFDictionaryRef entry = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 3,
                                                   &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks);
        CFArrayAppendValue(list, entry);
        CFRelease(entry);
        CFRelease(number);
    }
    pthread_mutex_unlock(&gMutex);
    return list;
}

CFDictionaryRef Roomcut_ClientsCopyGains(void)
{
    pthread_mutex_lock(&gMutex);
    CFDictionaryRef copy = gGains != NULL
        ? CFDictionaryCreateCopy(kCFAllocatorDefault, gGains)
        : CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                             &kCFTypeDictionaryValueCallBacks);
    pthread_mutex_unlock(&gMutex);
    return copy;
}

bool Roomcut_ClientsSetGains(CFPropertyListRef value)
{
    if (value == NULL || CFGetTypeID(value) != CFDictionaryGetTypeID()) return false;
    CFDictionaryRef gains = (CFDictionaryRef)value;
    const CFIndex count = CFDictionaryGetCount(gains);
    if (count > ROOMCUT_MAX_APP_GAINS) return false;
    const void* keys[ROOMCUT_MAX_APP_GAINS];
    const void* values[ROOMCUT_MAX_APP_GAINS];
    CFDictionaryGetKeysAndValues(gains, keys, values);
    for (CFIndex i = 0; i < count; ++i)
        if (CFGetTypeID(keys[i]) != CFStringGetTypeID() || CFGetTypeID(values[i]) != CFNumberGetTypeID())
            return false;

    CFDictionaryRef copy = CFDictionaryCreateCopy(kCFAllocatorDefault, gains);
    pthread_mutex_lock(&gMutex);
    if (gGains != NULL) CFRelease(gGains);
    gGains = copy;
    for (int i = 0; i < kRoomcut_MaxClients; ++i) {
        if (atomic_load_explicit(&gSlots[i].clientID, memory_order_relaxed) == 0) continue;
        atomic_store_explicit(&gSlots[i].gainBits, bits_of(gain_for(gSlots[i].bundleID)), memory_order_relaxed);
    }
    pthread_mutex_unlock(&gMutex);
    return true;
}
