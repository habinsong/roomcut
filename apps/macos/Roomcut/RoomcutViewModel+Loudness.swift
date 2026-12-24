import Foundation

// Low-volume loudness compensation. The engine renders and keeps it; the
// reference volume is remembered here for each output device.
extension RoomcutViewModel {
    struct Loudness: Equatable { var on: Bool; var reference: Double }

    public static let loudnessReferenceRange = 0.1...1.0

    public var loudnessAvailable: Bool { status.reachable && status.supportsLoudness }
    public var loudnessOn: Bool { loudness.on }
    public var loudnessReference: Double { loudness.reference }

    private var loudness: Loudness {
        pendingLoudness ?? Loudness(on: status.loudnessOn, reference: status.loudnessReference)
    }

    public func setLoudness(_ on: Bool) {
        guard loudnessAvailable else { return }
        send(Loudness(on: on, reference: loudnessReference))
    }

    public func setLoudnessReference(_ volume: Double) {
        guard loudnessAvailable else { return }
        let range = Self.loudnessReferenceRange
        let reference = (Self.clamp(volume, range.lowerBound, range.upperBound) * 100).rounded() / 100
        if !status.outputDeviceUID.isEmpty {
            preferences.setLoudnessReference(reference, uid: status.outputDeviceUID)
        }
        send(Loudness(on: loudnessOn, reference: reference))
    }

    // As last set for the device; else full volume for speakers and half for
    // headphones and line outputs, which reach the same level lower down.
    func followLoudness(uid: String, kind: OutputKind) {
        guard loudnessAvailable, !uid.isEmpty, uid != loudnessOutputUID else { return }
        loudnessOutputUID = uid
        let reference = preferences.loudnessReference(uid: uid) ?? (kind == .speaker ? 1.0 : 0.5)
        send(Loudness(on: loudnessOn, reference: reference))
    }

    private func send(_ value: Loudness) {
        guard value != loudness else { return }
        pendingLoudness = value
        loudnessTask?.cancel()
        loudnessTask = Task { [weak self, client] in
            try? await Task.sleep(nanoseconds: 60_000_000)
            guard !Task.isCancelled else { return }
            let sent = (try? await client.setLoudness(value.on, reference: value.reference)) != nil
            guard let self, !Task.isCancelled else { return }
            if sent {
                self.status.loudnessOn = value.on
                self.status.loudnessReference = value.reference
            }
            self.pendingLoudness = nil
        }
    }
}
