/*
 * roomcut_client.h — plain-C client API over the engine's Mach control plane.
 *
 * This is the surface the native SwiftUI app (apps/macos) imports; it wraps
 * the C++ transport (engine/src/Control.cpp) so non-C++ callers never touch
 * Mach or C++ directly. Every call connects per invocation (bootstrap lookup,
 * short timeout) and is safe to call from any non-realtime thread.
 *
 * Return convention: 0 = success; < 0 = transport failure (engine not
 * reachable / timeout); > 0 = engine-reported status (e.g. 1 = unknown
 * preset).
 */
#ifndef ROOMCUT_CLIENT_H
#define ROOMCUT_CLIENT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mirrors RoomcutEngineState (shared/protocol/roomcut_ipc.h). */
enum {
    ROOMCUT_CLIENT_STATE_STOPPED = 0,
    ROOMCUT_CLIENT_STATE_RUNNING = 1,
    ROOMCUT_CLIENT_STATE_BYPASS  = 2,
    ROOMCUT_CLIENT_STATE_RECOVER = 3
};

/* 10 == ROOMCUT_EQ_BANDS (GraphicEQ band count) — kept literal so this header
 * stays dependency-free for Swift import. */
#define ROOMCUT_CLIENT_EQ_BANDS 10
#define ROOMCUT_CLIENT_PARAM_BANDS 6
#define ROOMCUT_CLIENT_DEVICE_UID_MAX 128
#define ROOMCUT_CLIENT_UNUSABLE_OUTPUTS_MAX 4
#define ROOMCUT_CLIENT_CAP_SPATIAL_PARAMS 0x00000001u
#define ROOMCUT_CLIENT_CAP_PARAMETRIC     0x00000002u
#define ROOMCUT_CLIENT_CAP_ANALYZER       0x00000004u
#define ROOMCUT_CLIENT_CAP_VOLUME_BOOST   0x00000008u
#define ROOMCUT_CLIENT_CAP_DYNAMICS       0x00000010u
#define ROOMCUT_CLIENT_CAP_LEVEL_MATCH    0x00000020u
#define ROOMCUT_CLIENT_CAP_DYNAMIC_EQ     0x00000040u
#define ROOMCUT_CLIENT_CAP_VIRTUAL_ROOM   0x00000080u
#define ROOMCUT_CLIENT_CAP_HEAD_TRACKING  0x00000100u
#define ROOMCUT_CLIENT_CAP_UPMIX          0x00000200u
#define ROOMCUT_CLIENT_CAP_BED_RENDERER   0x00000400u
#define ROOMCUT_CLIENT_CAP_SUSPEND_SPATIAL 0x00000800u
#define ROOMCUT_CLIENT_CAP_SPEAKER_STAGE  0x00001000u
#define ROOMCUT_CLIENT_CAP_LOUDNESS       0x00002000u
#define ROOMCUT_CLIENT_CAP_LINEAR_PHASE   0x00004000u
#define ROOMCUT_CLIENT_CAP_TRACK_GAIN     0x00008000u
#define ROOMCUT_CLIENT_ANALYSIS_SPECTRUM_BINS 24

/* One parametric-EQ band (mirrors RoomcutParamBand on the wire). `type` indexes
 * BiquadType: 0 Bell, 1 LowShelf, 2 HighShelf, 3 HighPass, 4 LowPass, 5 Notch. */
typedef struct {
    uint32_t enabled;   /* 0/1 */
    uint32_t type;
    double   freqHz;
    double   gainDb;
    double   q;
} RoomcutClientParamBand;

/* Optional dynamic behaviour for the band at the same index (mirrors
 * RoomcutParamDynamics). enabled = 0 is the static band. */
typedef struct {
    uint32_t enabled;      /* 0/1 */
    uint32_t _pad0;
    double   thresholdDb;  /* band RMS where reduction starts */
    double   rangeDb;      /* most it may take off */
    double   attackMs;
    double   releaseMs;
} RoomcutClientParamDynamics;

typedef struct {
    uint32_t state;                  /* ROOMCUT_CLIENT_STATE_* */
    uint32_t manualBypass;           /* 0/1 */
    uint32_t safeBypass;             /* 0/1 (latched NaN guard) */
    char     presetId[32];           /* NUL-terminated */
    float    limiterGainReductionDb; /* > 0 → clipping indicator */
    float    renderPeak;
    uint32_t paramsRevision;
    uint64_t framesRendered;
    uint64_t ringUnderruns;
    char     outputDeviceUID[ROOMCUT_CLIENT_DEVICE_UID_MAX]; /* current real output; "" if none */
    uint32_t keepDefault;            /* 0/1 — reclaim-Roomcut-as-default toggle */
    uint32_t capabilities;
    double   volumeBoost;
    double   engineLatencyMs;   /* limiter look-ahead + resampler; 0 = not reported */
    uint32_t bedRenderer;          /* 0 = built-in only, 1 = AUSpatialMixer attached */
    uint32_t bedPersonalizedHrtf;  /* 1 = the unit reports a personalized HRTF in use */
    float    bedExternalGain;      /* 0..1 of the headphone bed the system renderer renders now */
    float    bedUnitRate;          /* Hz the system renderer's units run at; 0 without one */
    /* Outputs the engine found would not run, and the pick it is checking now
     * ("" when none). An older engine reports neither. */
    uint32_t unusableOutputCount;
    char     unusableOutputUIDs[ROOMCUT_CLIENT_UNUSABLE_OUTPUTS_MAX][ROOMCUT_CLIENT_DEVICE_UID_MAX];
    char     checkingOutputUID[ROOMCUT_CLIENT_DEVICE_UID_MAX];
    double   speakerAngle;         /* degrees between the speakers; 0 = older engine */
    double   loudnessReference;    /* volume scalar; 0 = older engine */
    uint32_t loudnessOn;
    float    loudnessDepthDb;      /* below the reference right now */
    double   trackGainTarget;      /* LUFS; 0 = older engine */
    uint64_t trackGainTrack;       /* as last sent */
    uint32_t trackGainOn;
    float    trackGainDb;          /* applied right now */
    uint32_t linearPhase;
} RoomcutClientState;

typedef struct {
    double preampDb;
    double eqGainsDb[ROOMCUT_CLIENT_EQ_BANDS];
    double limiterReleaseMs;
    double outputGainDb;
    double spatialWidth;
    double centerFocus;
    double crossfeed;
    double roomReduce;
    double spatialMode;   /* 0 = speaker, 1 = headphone, 2 / 3 = with Ambience */
    double highpassHz;    /* dynamics: 0 = off */
    double compAmount;    /* dynamics: 0..100 leveling amount, 0 = off */
    double roomType;      /* virtual room: 0 = off, 1 = Studio, 2 = Living Room, 3 = Hall */
    double roomAmount;    /* virtual room: 0..100, 50 = reference level */
    double surroundType;      /* 0 = off; headphones 2 = 5.1, 3 = 7.1; speakers 2 = Wide, 3 = 3D; both 4 = Auto */
    double centerWidth;     /* upmix centre steering, 0..100 */
    double surroundDepth;   /* upmix surround steering, 0..100 */
    double bedRenderer;     /* headphone bed: 0 = system renderer where attached, 1 = built-in */
    RoomcutClientParamBand parametric[ROOMCUT_CLIENT_PARAM_BANDS];
    RoomcutClientParamDynamics dynamics[ROOMCUT_CLIENT_PARAM_BANDS];
} RoomcutClientParams;

typedef struct {
    uint32_t enabled;
    uint32_t state;
    /* Payload version the engine replied with. Below 3 it carries no virtual
     * room, below 4 no upmix and below 5 no bed renderer; in each case the
     * caller must keep whatever it already had rather than reading the zeros. */
    uint32_t payloadVersion;
    uint64_t revision;
    uint64_t renderedRevision;
    float currentReductionDb;
    float referenceReductionDb;
    char presetId[32];
    RoomcutClientParams current;
    RoomcutClientParams reference;
} RoomcutClientComparison;

typedef struct {
    uint32_t valid;
    uint32_t sampleRate;
    uint32_t channels;
    uint64_t framesAnalyzed;
    float peakDb;
    float rmsDb;
    float crestFactor;
    float lowEnergy;
    float lowMidEnergy;
    float midEnergy;
    float highEnergy;
    float spectralCentroid;
    float stereoWidth;
    float midSideRatio;
    float correlation;
    float muddiness;
    float harshness;
    float sibilance;
    float voicePresence;
    float reverbEstimate;
    float dynamicRange;
    float spectrum[ROOMCUT_CLIENT_ANALYSIS_SPECTRUM_BINS];
} RoomcutClientAnalysis;

typedef struct {
    uint32_t bitDepth;
    double sampleRate;
    double latencyMs;
} RoomcutClientAudioFormat;

/* Fetch the engine status snapshot. */
int roomcutClientGetState(RoomcutClientState* out);

int roomcutClientGetParams(RoomcutClientParams* out);
int roomcutClientGetComparison(RoomcutClientComparison* out);
/* A nonempty builtinPresetId resolves current parameters atomically in the
 * engine. Otherwise current supplies them. Reference is always required. */
/* `peerComparisonVersion`: what the running engine understands — derive it
 * from the capability bits in RoomcutClientState (UPMIX -> 4, VIRTUAL_ROOM
 * -> 3, otherwise 2). Pass 0 to mean "unknown", which sends the floor. */
int roomcutClientSetComparison(const RoomcutClientParams* current,
                                const RoomcutClientParams* reference,
                                int enabled, const char* builtinPresetId,
                                uint32_t peerComparisonVersion);

int roomcutClientGetAnalysis(RoomcutClientAnalysis* out);

/* Apply a builtin preset by id (live, crossfaded). */
int roomcutClientSetPreset(const char* presetId);

/* Manual bypass on/off (live, crossfaded). */
int roomcutClientSetBypass(int on);

/* Keep Roomcut as the system default output: when on, the engine reclaims the
 * default if macOS switches it away (e.g. AirPods connect). */
int roomcutClientSetKeepDefault(int on);

/* Pin the real output device the engine renders to (empty/NULL uid = automatic
 * policy). Routed to the engine over the Mach control plane. */
int roomcutClientSetOutputDevice(const char* uid);

/* Per-app volume. These talk to the Roomcut Output device itself, not the
 * engine. Negative results: -1 = no Roomcut device, -3 = bad argument,
 * -4 = the installed driver predates it, -5 = CoreAudio refused. */
#define ROOMCUT_CLIENT_BUNDLE_ID_MAX 256
typedef struct {
    int32_t pid;
    int32_t playing;                             /* 1 while it is doing IO */
    int32_t played;                              /* 1 once it has, since it connected */
    int32_t perProcess;                          /* 1: "pid:<n>" sets it alone */
    char    bundleID[ROOMCUT_CLIENT_BUNDLE_ID_MAX]; /* "" without one */
} RoomcutClientAudioApp;
/* Fills up to `cap` entries with the apps using Roomcut Output; returns how
 * many were written. */
int roomcutClientAudioApps(RoomcutClientAudioApp* out, int cap);
/* Mix each listed bundle ID, or "pid:<n>" process, at its volume (0..1 on the
 * system's volume curve); a process's own entry wins over its bundle's, and
 * everything else plays at full. Replaces the previous list; kept until coreaudiod
 * restarts. */
int roomcutClientSetAppVolumes(const char* const* bundleIDs, const float* volumes, int count);

/* Enumerate the real output devices the user can pick (Roomcut's own virtual
 * device excluded; output-capable only). Resolved in-process via CoreAudio. */
int roomcutClientOutputDeviceCount(void);
int roomcutClientOutputDeviceInfo(int index, char* uidOut, int uidCap,
                                  char* nameOut, int nameCap);
int roomcutClientAudioFormat(const char* uid, RoomcutClientAudioFormat* out);
/* 0 = the device does not say, 1 = speakers, 2 = headphones. */
int roomcutClientOutputKind(const char* uid);

/* One physical format the real output device can run at. */
typedef struct {
    double   sampleRate;   /* Hz */
    uint32_t bitDepth;     /* mBitsPerChannel (16/24/32) */
} RoomcutClientDeviceFormat;

/* Enumerate the distinct (sampleRate, bitDepth) physical formats the real device
 * supports. Writes up to cap entries into out, returns the total count (>=0), or
 * -1 if the device/stream can't be resolved. Resolved in-process via CoreAudio. */
int roomcutClientDeviceFormatOptions(const char* uid,
                                     RoomcutClientDeviceFormat* out, int cap);

/* Set the real device's physical format (bit depth) and nominal sample rate to
 * the requested pair, which must be one of the available formats. The engine
 * polls the nominal rate and re-opens its output to match; it never touches the
 * physical format. Returns 0 when required writes are accepted, negative on
 * error (-3 physical format, -4 real nominal rate, -5 virtual nominal rate).
 * Earlier writes may remain applied after an error; no atomic rollback is
 * promised. HAL completion and the engine's rate transition are asynchronous. */
int roomcutClientSetDeviceFormat(const char* uid, double sampleRate, unsigned bitDepth);

/* Effective output volume (0..2): hardware/virtual scalar (0..1) times engine
 * boost (1..2). get returns 0 and writes *outScalar, 1 if no volume control,
 * <0 on error. set requires engine state, rejects non-finite input (-3), and
 * clamps finite input to 0..2. Unsupported boost/control returns 1; engine
 * rejection or IO failure returns nonzero. Fixed-volume hardware may use the
 * virtual control; a missing virtual device keeps the real-only fallback.
 * set returns 0 only when all required writes are accepted, not when HAL has
 * completed them. Partial changes are not rolled back; callers must read back.
 * CoreAudio handles device IO; boost uses the existing Mach control plane. */
int roomcutClientVolumeGet(double* outScalar);
int roomcutClientVolumeSet(double scalar);

/* Output left/right balance (pan), shared with Audio MIDI Setup / System
 * Settings: implemented as the device's per-channel output volume scalars
 * (element 1 = front-left, element 2 = front-right), so reads/writes stay in
 * sync with the macOS sliders. pan is -1 (full left) .. 0 (centre) .. +1 (full
 * right): the "near" channel keeps the current maximum level and the opposite
 * channel is attenuated by |pan|. Silent channels remain silent. get returns 0
 * and writes *outPan; 1 if the device has no
 * per-channel volume control; < 0 on error. set returns 0 on success, 1 if not
 * settable, < 0 on error. Non-finite pan returns -3. Both channels must be
 * readable and settable before writing, and engine output state must be known.
 * A missing selected device is an error, not a virtual-device fallback.
 * A later failure can leave a partial
 * change, so callers must read back. Resolved in-process via CoreAudio. */
int roomcutClientBalanceGet(double* outPan);
int roomcutClientBalanceSet(double pan);

/* Make the Roomcut virtual device the system default output so app audio is
 * routed through the engine (where EQ / limiter are applied). The app calls
 * this on launch so processing is live without the user changing the macOS
 * output manually. Returns 0 if it set the default, 1 if Roomcut was already
 * default, < 0 on error. In-process CoreAudio (no engine round-trip). */
int roomcutClientMakeDefaultOutput(void);

/* Master switch OFF: route the system default output away from Roomcut, back to
 * the real device the engine renders to (or any real output device), so audio
 * bypasses Roomcut entirely. Pair with roomcutClientSetKeepDefault(0) so the
 * engine doesn't immediately reclaim the default. Returns 0 if it set the
 * default, 1 if a real device was already default, < 0 on error. In-process
 * CoreAudio (no engine round-trip). */
int roomcutClientRestoreRealDefault(void);

/* Is the Roomcut virtual device the current system default output? 1 = yes
 * (app audio routes through the engine), 0 = a real device is default, < 0 on
 * error. In-process CoreAudio. */
int roomcutClientRoomcutIsDefault(void);

/* Push a full custom parameter set (engine clamps via PresetValidator). */
int roomcutClientSetParams(double preampDb,
                           const double eqGainsDb[ROOMCUT_CLIENT_EQ_BANDS],
                           double limiterReleaseMs,
                           double outputGainDb, double spatialWidth,
                           double centerFocus, double crossfeed,
                           double roomReduce, double spatialMode,
                           double highpassHz, double compAmount,
                           double roomType, double roomAmount,
                           double surroundType, double centerWidth, double surroundDepth,
                           double bedRenderer,
                           const RoomcutClientParamBand parametric[ROOMCUT_CLIENT_PARAM_BANDS],
                           const RoomcutClientParamDynamics dynamics[ROOMCUT_CLIENT_PARAM_BANDS]);

/* How far apart the speakers stand, in degrees as the listener sees them (the
 * engine clamps and keeps it). Needs CAP_SPEAKER_STAGE. */
int roomcutClientSetSpeakerAngle(double degrees);

/* Loudness compensation below `reference`, a volume scalar in 0.1..1 (the engine
 * clamps and keeps both). Needs CAP_LOUDNESS. */
int roomcutClientSetLoudness(int on, double reference);

/* EQ bands above the lowest bass without phase shift, about 25 ms later. Needs CAP_LINEAR_PHASE. */
int roomcutClientSetLinearPhase(int on);

/* One loudness for every track. Needs CAP_TRACK_GAIN. Send it on every change
 * of track (0 = none known) with what the track, or the loudest one of its
 * album, measured before, or a usual loudness; `outLevel` gets what the track
 * before it measured. */
enum { ROOMCUT_CLIENT_TRACK_GUESS = 0, ROOMCUT_CLIENT_TRACK_MEASURED = 1, ROOMCUT_CLIENT_TRACK_ALBUM = 2,
       ROOMCUT_CLIENT_TRACK_LIKE = 3 };
typedef struct {
    int      on;
    double   target;         /* LUFS, -24..-10 */
    uint64_t track;
    uint64_t album;          /* 0 = the track is on its own */
    double   expected;       /* LUFS */
    double   expectedPeakDb;
    uint32_t basis;          /* MEASURED: this track was; ALBUM: others of its album were;
                                LIKE: a guess from its artist's tracks */
} RoomcutClientTrackGain;
typedef struct {
    uint64_t track;
    uint64_t album;
    double   loudness;       /* LUFS, integrated */
    double   peakDb;
    double   seconds;        /* 0 = nothing measured */
} RoomcutClientTrackLevel;
int roomcutClientSetTrackGain(const RoomcutClientTrackGain* gain, RoomcutClientTrackLevel* outLevel);

/* Push the listener's live head orientation (degrees, + = turned right).
 * active = 0 means the tracker stopped delivering and the renderer fades out.
 * Cheap enough to call at the tracker's own rate (AirPods deliver ~50 Hz). */
int roomcutClientSetHeadPose(double yawDeg, int active);

/* Render without the Space effects for `seconds` (0..60, 0 = now render them
 * again); the stored parameters are untouched. Needs CAP_SUSPEND_SPATIAL. */
int roomcutClientSuspendSpatial(int seconds);

/* Parametric bands that flatten a measured response: `count` points of
 * frequency (Hz) and level (dB), bands judged at `sampleRate`. Computed in this
 * process (no engine connection) and it allocates, so not on a realtime thread.
 * Fills all ROOMCUT_CLIENT_PARAM_BANDS entries of `out` (unused ones disabled)
 * and returns how many bands it used (0 = already flat); -1 for a null pointer,
 * a negative count or a sample rate that is not positive; -2 when the points do
 * not span enough of 20 Hz - 16 kHz to fit. rmsBeforeDb / rmsAfterDb may be NULL. */
int roomcutClientFitCorrection(const double* freqHz, const double* db, int count, double sampleRate,
                               RoomcutClientParamBand* out,
                               double* rmsBeforeDb, double* rmsAfterDb);

/* An imported equalizer's `count` filters in the parametric bank. Up to
 * ROOMCUT_CLIENT_PARAM_BANDS they are returned as given; more are reduced to
 * that many, judged at `sampleRate` (ParametricFit.hpp). `type`, `freqHz`,
 * `gainDb` and `q` are read from `filters`; enabled is ignored. Fills all
 * entries of `out` and returns how many are in use; -1 for a null pointer, no
 * filters or a sample rate that is not positive. rmsErrorDb is what separates
 * the two curves; overshootDb is how much higher the bands boost than the
 * filters did (the headroom a preamp has to give back). Both may be NULL.
 * No engine connection; allocates, so not on a realtime thread. */
int roomcutClientFitFilters(const RoomcutClientParamBand* filters, int count, double sampleRate,
                            RoomcutClientParamBand* out,
                            double* rmsErrorDb, double* overshootDb);

/* Response of one band in dB at `count` frequencies, as the engine renders it
 * at `sampleRate`. `enabled` is ignored. 0 = ok, -1 = null pointer or bad rate. */
int roomcutClientFilterResponse(const RoomcutClientParamBand* band, double sampleRate,
                                const double* freqHz, double* outDb, int count);

/* Builtin preset enumeration (no engine connection needed). */
int roomcutClientPresetCount(void);
/* Fills id/name for preset `index` (0-based). Returns 0 on success. */
int roomcutClientPresetInfo(int index, char* idOut, int idCap,
                            char* nameOut, int nameCap);

#ifdef __cplusplus
}
#endif

#endif /* ROOMCUT_CLIENT_H */
