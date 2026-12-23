/*
 * roomcut_app_volume.h — the two custom properties of the "Roomcut Output"
 * device that carry per-app volume, shared by the driver and the app's client.
 * Both are CFPropertyLists on the device object, global scope, main element.
 */
#ifndef ROOMCUT_APP_VOLUME_H
#define ROOMCUT_APP_VOLUME_H

/* Read-only. A CFArray of the device's clients, each a CFDictionary with the
 * keys below. One process can appear more than once. */
#define ROOMCUT_PROPERTY_APP_LIST  'rcap'
#define ROOMCUT_APP_KEY_PID        "pid"      /* CFNumber */
#define ROOMCUT_APP_KEY_BUNDLE     "bundle"   /* CFString, "" without one */
#define ROOMCUT_APP_KEY_PLAYING    "playing"  /* CFBoolean: an output cycle in the last second */
#define ROOMCUT_APP_KEY_PLAYED     "played"   /* CFBoolean: one since it connected */
#define ROOMCUT_APP_KEY_PER_PROCESS "perProcess" /* CFBoolean true: this driver takes "pid:" gains */

/* Settable. A CFDictionary of bundle ID, or "pid:<n>" for one process, ->
 * CFNumber, the linear gain 0..1 those clients are mixed at. A process's own
 * entry wins over its bundle's: several apps can play through processes with
 * one bundle ID (WebKit's). It replaces the previous one; a client that neither
 * names plays at full. Held until coreaudiod restarts. */
#define ROOMCUT_PROPERTY_APP_GAINS 'rcag'

#define ROOMCUT_APP_GAIN_PID_FORMAT "pid:%d"

#define ROOMCUT_MAX_APP_GAINS 256

#endif /* ROOMCUT_APP_VOLUME_H */
