/*
 * RoomcutClients.h — who is playing into Roomcut Output, and how loud each app
 * is mixed. The list and the gains are changed on the control path; the IO
 * thread only reads atomics (see Roomcut_ClientsProcess).
 */
#ifndef ROOMCUT_CLIENTS_H
#define ROOMCUT_CLIENTS_H

#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#define kRoomcut_MaxClients 128

/* Client 0 is the host itself and is never tracked. A client that does not fit
 * is not listed and plays at full.
 *
 * Whether a client is playing is read off its own output cycles. StartIO and
 * StopIO cannot tell: the host calls them when the device's IO starts and ends,
 * not for each client, so an app that joins while another plays gets neither. */
void Roomcut_ClientsAdd(uint32_t clientID, pid_t pid, CFStringRef bundleID);
void Roomcut_ClientsRemove(uint32_t clientID);

/* Real-time safe: scales one client's interleaved float block by its gain,
 * ramping across the block when the gain has changed. */
void Roomcut_ClientsProcess(uint32_t clientID, float* samples, uint32_t frames, uint32_t channels);

/* See roomcut_app_volume.h. The copies are owned by the caller. */
CFArrayRef Roomcut_ClientsCopyList(void);
CFDictionaryRef Roomcut_ClientsCopyGains(void);
/* false (and nothing changes) unless it is a dictionary of strings to numbers. */
bool Roomcut_ClientsSetGains(CFPropertyListRef value);

#endif /* ROOMCUT_CLIENTS_H */
