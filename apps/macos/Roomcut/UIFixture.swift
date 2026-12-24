//
// UIFixture.swift — deterministic UI states for GUI verification.
//
// `Roomcut --ui-fixture <state>` launches the real menu/window surfaces backed
// by an in-memory client instead of the live engine, so each visual state
// (offline, limiting, recover, …) can be screenshotted without driving real
// audio. The fixture never sends commands to the production daemon: writes are
// accepted locally and reflected back, reads always return the seeded state.
//
import Foundation
import RoomcutCore
import RoomcutPresentationCore

public enum UIFixtureKind: String, CaseIterable, Sendable {
    case running
    case bypass
    case recover
    case offline
    case limiting
    case underrun
    case custom
    // Main-shell surfaces (additive; the engine seed stays "running"-like).
    case uiHome = "ui-home"
    case uiBasic = "ui-basic"
    case uiAdvanced = "ui-advanced"
    case uiSidebar = "ui-sidebar"
    case uiInspector = "ui-inspector"
    case uiMetadata = "ui-metadata"
    case uiAnalyzer = "ui-analyzer"
    case uiRoomTune = "ui-roomtune"
    case uiSpace = "ui-space"

    // Sample Now Playing metadata, shown ONLY in the main-shell QA fixtures
    // (ui-*). The engine-state fixtures and production both use the signal
    // fallback so nothing fake leaks into the real app.
    var nowPlayingFixture: NowPlayingDisplayState? {
        switch self {
        case .uiHome, .uiBasic, .uiAdvanced, .uiSidebar, .uiInspector, .uiMetadata, .uiAnalyzer, .uiRoomTune, .uiSpace:
            return .fixture(title: "Midnight Drive",
                            artist: "M83",
                            source: "Apple Music",
                            progress: 0.38)
        default:
            return nil
        }
    }

    // Which sound-controls surface the shell should open to for this fixture.
    var initialSheet: SoundSheetState {
        switch self {
        case .uiBasic:    return .basic
        case .uiAdvanced, .uiAnalyzer: return .advanced
        default:          return RoomcutMainPresentation.launchSheet
        }
    }

    var initialSidebarExpanded: Bool { self == .uiSidebar }
    var initialInspectorExpanded: Bool { self == .uiInspector }
}

// Optional appearance override from `--ui-appearance light|dark`. Drives the
// preferred colour scheme so Light/Dark QA doesn't depend on System Settings.
public enum UIAppearance: String, Sendable {
    case light
    case dark
}


@MainActor
public final class FixtureEngineClient: @preconcurrency EngineClientProtocol {
    private let kind: UIFixtureKind
    private var liveBypass: Bool
    private var editedParameters: EngineParameters?
    private var editedPresetID: String?
    private var revision: UInt32 = 1
    private var comparisonEnabled = false
    private var loudness = (on: false, reference: 1.0)
    private var linearPhase = false
    private var trackGain = TrackGain(on: false, target: -16)
    private var comparisonReference: EngineParameters?

    public let presets: [EnginePreset] = [
        EnginePreset(id: "flat", name: "Flat"),
        EnginePreset(id: "clean", name: "Clean"),
        EnginePreset(id: "dialogue", name: "Dialogue"),
        EnginePreset(id: "night", name: "Night"),
        EnginePreset(id: "soft", name: "Soft"),
        EnginePreset(id: "laptop-speaker", name: "Laptop Speaker"),
        EnginePreset(id: "airpods", name: "AirPods"),
    ]

    public init(kind: UIFixtureKind) {
        self.kind = kind
        self.liveBypass = (kind == .bypass)
    }

    public func audioApps() async throws -> [AudioAppClient] {
        guard kind != .offline else { throw EngineClientError.transport(-1) }
        return [AudioAppClient(pid: 0, bundleID: "com.apple.Safari", playing: true),
                AudioAppClient(pid: 0, bundleID: "com.apple.Music", playing: true),
                AudioAppClient(pid: 0, bundleID: "com.example.A-Conference-App-With-A-Long-Name", playing: true)]
    }

    public func setAppVolumes(_ volumes: [String: Double]) async throws {}

    public func getState() async throws -> EngineStatus {
        if kind == .offline { throw EngineClientError.transport(-1) }

        var s = EngineStatus()
        s.reachable = true
        s.paramsRevision = revision
        s.frames = 4_000_000
        s.outputDeviceUID = "iFiUSB"
        switch kind {
        case .running:
            s.state = EngineStatus.running
            s.presetId = "soft"
            s.peak = 0.42
        case .bypass:
            s.state = liveBypass ? EngineStatus.bypass : EngineStatus.running
            s.presetId = "soft"
            s.manualBypass = liveBypass
            s.peak = 0.38
        case .recover:
            s.state = EngineStatus.recover
            s.presetId = "soft"
            s.peak = 0
        case .limiting:
            s.state = EngineStatus.running
            s.presetId = "night"
            s.peak = 0.97
            s.limiterGRDb = 3.4
        case .underrun:
            s.state = EngineStatus.running
            s.presetId = "clean"
            s.peak = 0.21
            s.underruns = 128
        case .custom:
            s.state = EngineStatus.running
            s.presetId = "custom"
            s.peak = 0.55
        case .uiHome, .uiSidebar, .uiInspector, .uiMetadata, .uiSpace:
            s.state = EngineStatus.running
            s.presetId = "soft"
            s.peak = 0.42
        case .uiBasic:
            s.state = EngineStatus.running
            s.presetId = "clean"
            s.peak = 0.36
        case .uiAdvanced, .uiAnalyzer:
            s.state = EngineStatus.running
            s.presetId = "night"
            s.peak = 0.58
        case .uiRoomTune:
            s.state = liveBypass ? EngineStatus.bypass : EngineStatus.running
            s.manualBypass = liveBypass
            s.presetId = "soft"
            s.peak = 0.42
        case .offline:
            break // handled above
        }
        s.capabilities = EngineStatus.spatialParamsCapability
            | EngineStatus.parametricCapability
            | EngineStatus.analyzerCapability
            | EngineStatus.dynamicsCapability
            | EngineStatus.levelMatchCapability
            | EngineStatus.loudnessCapability | EngineStatus.linearPhaseCapability | EngineStatus.trackGainCapability
        // The Space tab's full set of rows: room, upmix and head tracking.
        if kind == .uiSpace {
            s.capabilities |= EngineStatus.virtualRoomCapability | EngineStatus.upmixCapability
                | EngineStatus.headTrackingCapability | EngineStatus.speakerStageCapability
        }
        s.loudnessOn = loudness.on
        s.loudnessReference = loudness.reference
        s.linearPhase = linearPhase
        s.trackGainOn = trackGain.on
        s.trackGainTarget = trackGain.target
        if let editedPresetID { s.presetId = editedPresetID }
        return s
    }

    public func getParams() async throws -> EngineParameters {
        if let editedParameters { return editedParameters }
        if kind == .uiSpace {
            // Headphones on a 7.1 layout: the Space tab with every row it can show.
            var parameters = EngineParameters.flat
            parameters.spatialMode = 1
            parameters.surroundType = 3
            return parameters
        }
        if kind == .custom || kind == .uiAdvanced || kind == .uiAnalyzer {
            return EngineParameters(
                preampDb: -3,
                eqGainsDb: [4, 3, 1, 0, -2, -1, 2, 5, 6, 3],
                outputGainDb: -1
            )
        }
        return .flat
    }

    public func getComparison() async throws -> EngineComparisonState {
        let status = try await getState()
        let current = try await getParams()
        // This fixture has no audio renderer; it never claims a measured match.
        return EngineComparisonState(current: current, reference: comparisonReference ?? current,
            presetID: status.presetId, enabled: comparisonEnabled,
            state: comparisonEnabled ? (liveBypass ? .bypassed : .noSignal) : .disabled,
            revision: UInt64(revision), renderedRevision: UInt64(revision))
    }

    public func setComparison(_ target: EngineComparisonTarget, reference: EngineParameters, enabled: Bool) async throws {
        switch target {
        case .parameters(let parameters):
            let previous = try await getParams()
            let presetID = try await getState().presetId
            try await setParams(parameters)
            if parameters == previous { editedPresetID = presetID }
        case .preset(let id): try await setPreset(id)
        }
        comparisonReference = reference
        comparisonEnabled = enabled
    }

    public func getAnalysis() async throws -> RoomcutAnalysisSnapshot {
        RoomcutAnalysisSnapshot(
            valid: true,
            sampleRate: 48000,
            channels: 2,
            framesAnalyzed: 256_000,
            peakDb: -2.4,
            rmsDb: -17.8,
            crestFactor: 7.1,
            lowEnergy: 0.14,
            lowMidEnergy: 0.38,
            midEnergy: 0.31,
            highEnergy: 0.17,
            spectralCentroid: 2850,
            stereoWidth: 0.68,
            midSideRatio: 0.32,
            muddiness: 0.42,
            harshness: 0.18,
            sibilance: 0.22,
            voicePresence: 0.48,
            reverbEstimate: 0.62,
            dynamicRange: 15.4,
            spectrum: [0.18, 0.22, 0.30, 0.41, 0.54, 0.63,
                       0.71, 0.67, 0.58, 0.52, 0.48, 0.55,
                       0.69, 0.82, 0.78, 0.64, 0.50, 0.43,
                       0.38, 0.31, 0.24, 0.18, 0.12, 0.08])
    }

    public func setPreset(_ presetId: String) async throws {
        comparisonEnabled = false
        editedPresetID = presetId
        editedParameters = presetId == "night"
            ? EngineParameters(preampDb: -3, eqGainsDb: [4, 3, 1, 0, -2, -1, 2, 5, 6, 3], outputGainDb: -1)
            : .flat
        revision &+= 1
    }
    public func setLoudness(_ on: Bool, reference: Double) async throws { loudness = (on, reference) }
    public func setLinearPhase(_ on: Bool) async throws { linearPhase = on }
    public func setTrackGain(_ gain: TrackGain) async throws -> TrackLevel {
        trackGain = gain
        return TrackLevel(track: 0, loudness: -70, peakDb: -120, seconds: 0)
    }

    public func setBypass(_ on: Bool) async throws {
        if kind == .uiRoomTune {
            AppLaunch.traceRoomTune("engine request bypass=\(on)")
            await withCheckedContinuation { continuation in
                DispatchQueue.main.asyncAfter(deadline: .now() + 5) {
                    self.liveBypass = on
                    AppLaunch.traceRoomTune("engine applied bypass=\(on)")
                    continuation.resume()
                }
            }
        } else { liveBypass = on }
    }
    public func setKeepDefault(_ on: Bool) async throws {}
    public func setParams(_ params: EngineParameters) async throws {
        comparisonEnabled = false
        editedParameters = params
        editedPresetID = "custom"
        revision &+= 1
    }

    private var liveVolume = 0.6
    private var liveBalance = 0.0
    public func outputDevices() -> [OutputDeviceChoice] {
        [OutputDeviceChoice(uid: "BuiltInSpeakerDevice", name: "Mac mini 스피커"),
         OutputDeviceChoice(uid: "iFiUSB", name: "iFi USB Audio SE")]
    }
    public func setOutputDevice(_ uid: String) async throws {}
    public func audioFormat(for uid: String) -> AudioFormatInfo? {
        AudioFormatInfo(bitDepth: 32, sampleRate: 48_000, latencyMs: 12)
    }
    public func volumeGet() -> Double? { kind == .offline ? nil : liveVolume }
    public func volumeSet(_ scalar: Double) { liveVolume = scalar }
    public func balanceGet() -> Double? { kind == .offline ? nil : liveBalance }
    public func balanceSet(_ pan: Double) { liveBalance = pan }

    private var roomcutDefault = true
    public func makeRoomcutDefaultOutput() { roomcutDefault = true }
    public func restoreRealDefaultOutput() { roomcutDefault = false }
    public func roomcutIsDefaultOutput() -> Bool { kind != .offline && roomcutDefault }
}

// Opt-in calibration UI fixture: no permission request, microphone, playback or file IO.
@MainActor
final class FixtureRoomTuneAudio: RoomTuneAudio {
    var inputPeak: Float { 0.15 }
    func requestPermission() async -> Bool { true }
    func measure(deviceID: String) async throws -> [(freq: Double, db: Double)] {
        try await Task.sleep(nanoseconds: 2_000_000_000)
        return (0..<40).map { index in
            (50 * pow(2, Double(index) / 6), index == 18 ? 8 : 0)
        }
    }
}
