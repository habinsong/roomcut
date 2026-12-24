import Foundation

// Where the speakers stand. The engine keeps one angle; the distance and the
// spacing it can come from are remembered here for each output device.
public struct SpeakerPlacement: Equatable {
    public static let distanceRange = 0.3...5.0   // m
    public static let spacingRange = 0.2...4.0    // m
    static let step = 0.05

    public var on = false
    public var distance = 1.0
    public var spacing: Double

    init(on: Bool = false, distance: Double = 1.0, spacing: Double) {
        self.on = on
        self.distance = Self.snap(distance, Self.distanceRange)
        self.spacing = Self.snap(spacing, Self.spacingRange)
    }

    // The spacing that gives `angle` at `distance`.
    init(on: Bool = false, distance: Double = 1.0, angle: Double) {
        self.init(on: on, distance: distance, spacing: 2 * distance * tan(angle * .pi / 360))
    }

    init?(stored: [Double]?) {
        guard let stored, stored.count == 3, stored.allSatisfy(\.isFinite) else { return nil }
        self.init(on: stored[0] != 0, distance: stored[1], spacing: stored[2])
    }
    var stored: [Double] { [on ? 1 : 0, distance, spacing] }

    // Between the speakers, seen from the listener, degrees.
    var angle: Double { 2 * atan(spacing / (2 * distance)) * 180 / .pi }

    private static func snap(_ value: Double, _ range: ClosedRange<Double>) -> Double {
        let stepped = (value / step).rounded() * step
        return (min(range.upperBound, max(range.lowerBound, stepped)) * 100).rounded() / 100
    }
}

extension RoomcutViewModel {
    public static let speakerAngleRange = 16.0...80.0
    public var speakerAngle: Double { pendingSpeakerAngle ?? status.speakerAngle }

    // The engine keeps it; it is no part of the sound, its history or presets.
    public func setSpeakerAngle(_ degrees: Double) {
        guard speakerStageAvailable else { return }
        let angle = Self.clamp(degrees, Self.speakerAngleRange.lowerBound, Self.speakerAngleRange.upperBound).rounded()
        guard angle != speakerAngle else { return }
        pendingSpeakerAngle = angle
        speakerAngleTask?.cancel()
        speakerAngleTask = Task { [weak self, client] in
            try? await Task.sleep(nanoseconds: 60_000_000)
            guard !Task.isCancelled else { return }
            let sent = (try? await client.setSpeakerAngle(angle)) != nil
            guard let self, !Task.isCancelled else { return }
            if sent { self.status.speakerAngle = angle }
            self.pendingSpeakerAngle = nil
        }
    }

    // MARK: Distance

    public var speakerDistanceOn: Bool { speakerPlacement?.on ?? false }

    public func setSpeakerDistanceOn(_ on: Bool) {
        guard speakerStageAvailable, on != speakerDistanceOn else { return }
        var placement = speakerPlacement ?? SpeakerPlacement(angle: speakerAngle)
        placement.on = on
        place(placement)
    }

    public func setSpeakerDistance(_ metres: Double) {
        guard let placement = speakerPlacement else { return }
        place(SpeakerPlacement(on: placement.on, distance: metres, spacing: placement.spacing))
    }

    public func setSpeakerSpacing(_ metres: Double) {
        guard let placement = speakerPlacement else { return }
        place(SpeakerPlacement(on: placement.on, distance: placement.distance, spacing: metres))
    }

    func followSpeakerPlacement(uid: String) {
        guard speakerStageAvailable, !uid.isEmpty, uid != placedOutputUID else { return }
        placedOutputUID = uid
        speakerPlacement = preferences.speakerPlacement(uid: uid)
        applySpeakerPlacement()
    }

    private func place(_ placement: SpeakerPlacement) {
        guard placement != speakerPlacement else { return }
        speakerPlacement = placement
        if !status.outputDeviceUID.isEmpty { preferences.setSpeakerPlacement(placement, uid: status.outputDeviceUID) }
        applySpeakerPlacement()
    }

    // The angle set by hand comes back where no distance is set.
    private func applySpeakerPlacement() {
        if let placement = speakerPlacement, placement.on {
            if preferences.manualSpeakerAngle == nil { preferences.manualSpeakerAngle = speakerAngle }
            setSpeakerAngle(placement.angle)
        } else if let angle = preferences.manualSpeakerAngle {
            preferences.manualSpeakerAngle = nil
            setSpeakerAngle(angle)
        }
    }
}
