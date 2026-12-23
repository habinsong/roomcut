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
#define ROOMCUT_APP_KEY_PLAYING    "playing"  /* CFBoolean: IO is running */

/* Settable. A CFDictionary of bundle ID -> CFNumber, the linear gain 0..1 its
 * clients are mixed at. It replaces the previous one; a bundle that is not in
 * it plays at full. Held until coreaudiod restarts. */
#define ROOMCUT_PROPERTY_APP_GAINS 'rcag'

#define ROOMCUT_MAX_APP_GAINS 256

#endif /* ROOMCUT_APP_VOLUME_H */
