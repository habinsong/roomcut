//
// RoomTuneInputScanner.swift — Phase 1 of iPhone Room Tune.
//
// Finds an iPhone Continuity microphone among the Mac's audio INPUT devices.
// Roomcut never controls the iPhone: the phone is exposed to macOS as an input
// device (Continuity Camera / Microphone), and we just enumerate and match it.
// Enumeration needs no microphone permission — only capture (Phase 2) does.
//
import AVFoundation
import Combine
import CoreAudio

enum RoomTuneInputState: Equatable {
    case notFound
    case detected(name: String)
}

@MainActor
final class RoomTuneInputScanner: ObservableObject {
    @Published private(set) var state: RoomTuneInputState = .notFound
    private(set) var device: AVCaptureDevice?
    private var observers: [NSObjectProtocol] = []
    /// Keep the display identity here; resolve it again on the media queue before capture.
    var deviceID: String? {
        AppLaunch.fixtureKind == .uiRoomTune ? "fixture-roomtune-mic" : device?.uniqueID
    }

    // The phone can join or leave while the tab is open.
    init() {
        for name in [AVCaptureDevice.wasConnectedNotification, AVCaptureDevice.wasDisconnectedNotification] {
            observers.append(NotificationCenter.default.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                Task { @MainActor in self?.refresh() }
            })
        }
    }

    deinit {
        observers.forEach(NotificationCenter.default.removeObserver)
    }

    /// Re-scan the Mac's audio input devices and match an iPhone Continuity mic.
    func refresh() {
        if AppLaunch.fixtureKind == .uiRoomTune {
            device = nil
            state = .detected(name: "iPhone Mic · QA")
            return
        }
        let session = AVCaptureDevice.DiscoverySession(
            deviceTypes: [.microphone, .external],   // Continuity mic shows as .external
            mediaType: .audio,
            position: .unspecified
        )
        let match = session.devices.first { Self.isContinuityMic(transportType: $0.transportType) }
            ?? session.devices.first { Self.looksLikeIPhoneMic($0.localizedName) }
        device = match
        state = match.map { .detected(name: $0.localizedName) } ?? .notFound
    }

    /// Continuity Capture says so in its transport type, whatever the phone is named.
    static func isContinuityMic(transportType: Int32) -> Bool {
        transportType == Int32(bitPattern: kAudioDeviceTransportTypeContinuityCaptureWired)
            || transportType == Int32(bitPattern: kAudioDeviceTransportTypeContinuityCaptureWireless)
    }

    /// Fallback on the name — "iPhone", "Continuity", or the Korean "연속성".
    static func looksLikeIPhoneMic(_ localizedName: String) -> Bool {
        let n = localizedName.lowercased()
        return n.contains("iphone") || n.contains("continuity") || n.contains("연속성")
    }
}
