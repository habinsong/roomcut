import Foundation

// One loudness for every track, and the EQ's phase. The engine keeps the
// switches and the target; what each track measured is remembered here.
public struct TrackGain: Equatable, Sendable {
    // Where `expected` comes from: a usual loudness, this track, other tracks of
    // its album, or its artist's.
    public enum Basis: UInt32, Sendable { case guess, track, album, like }

    public var on: Bool
    public var target: Double          // LUFS
    public var track: UInt64 = 0       // 0 = none known
    public var album: UInt64 = 0       // 0 = on its own
    public var expected = TrackLevelStore.usualLoudness   // LUFS
    public var expectedPeakDb = -120.0
    public var basis = Basis.guess

    public init(on: Bool, target: Double, track: UInt64 = 0, album: UInt64 = 0) {
        self.on = on
        self.target = target
        self.track = track
        self.album = album
    }
}

extension RoomcutViewModel {
    public static let trackGainTargetRange = -24.0 ... -10.0

    public var trackGainAvailable: Bool { status.reachable && status.supportsTrackGain }
    public var trackGainOn: Bool { pendingTrackGain?.on ?? status.trackGainOn }
    public var trackGainTarget: Double { pendingTrackGain?.target ?? status.trackGainTarget }

    // From here on also after a restart of the app.
    public func keepTrackLevels() { trackLevels = TrackLevelStore(fileURL: TrackLevelStore.defaultFileURL()) }

    public func setTrackGain(_ on: Bool) {
        guard trackGainAvailable, on != trackGainOn else { return }
        sendTrackGain(on: on, target: trackGainTarget)
    }

    public func setTrackGainTarget(_ lufs: Double) {
        let range = Self.trackGainTargetRange
        let target = Self.clamp(lufs, range.lowerBound, range.upperBound).rounded()
        guard trackGainAvailable, target != trackGainTarget else { return }
        sendTrackGain(on: trackGainOn, target: target)
    }

    // Tracks of an album keep their differences: one gain, from its loudest track.
    public var keepsAlbumLoudness: Bool { preferences.keepsAlbumLoudness }

    public func setKeepsAlbumLoudness(_ on: Bool) {
        preferences.setKeepsAlbumLoudness(on)
        updatePlaying()
    }

    public func trackChanged(_ track: PlayingTrack?) {
        playingTrack = track
        updatePlaying()
    }

    private func updatePlaying() {
        let track = playingTrack?.id ?? 0
        let album = keepsAlbumLoudness ? playingTrack?.albumID ?? 0 : 0
        guard track != playing.track || album != playing.album else { return }
        playing = TrackGain(on: false, target: 0, track: track, album: album)
        if trackGainAvailable, trackGainOn { sendTrackGain(on: true, target: trackGainTarget) }
    }

    // An engine that has just started knows no track.
    func followTrackGain() {
        guard trackGainAvailable, status.trackGainOn, pendingTrackGain == nil, status.trackGainTrack != playing.track else { return }
        sendTrackGain(on: true, target: status.trackGainTarget)
    }

    private func sendTrackGain(on: Bool, target: Double) {
        pendingTrackGain = TrackGain(on: on, target: target)
        trackGainTask?.cancel()
        trackGainTask = Task { [weak self, client] in
            try? await Task.sleep(nanoseconds: 60_000_000)
            guard !Task.isCancelled, let value = self?.trackGainToSend(on: on, target: target) else { return }
            let last = try? await client.setTrackGain(value)
            guard let self else { return }
            if let last { self.trackLevels.remember(last) }
            guard !Task.isCancelled else { return }
            if last != nil {
                self.status.trackGainOn = on
                self.status.trackGainTarget = target
                self.status.trackGainTrack = value.track
            }
            self.pendingTrackGain = nil
            if let last, last.track != value.track { self.expectAgain(after: value) }
        }
    }

    // What the track before measured comes with the reply, after this one was sent.
    private func expectAgain(after sent: TrackGain) {
        guard sent.on, sent == playing, expectation != TrackLevelStore.Expectation(
            loudness: sent.expected, peakDb: sent.expectedPeakDb, basis: sent.basis) else { return }
        playing.target = 0
        sendTrackGain(on: true, target: sent.target)
    }

    private var expectation: TrackLevelStore.Expectation {
        trackLevels.expectation(track: playing.track, album: playing.album, duration: playingTrack?.duration ?? 0)
    }

    // What is expected of a track is settled when it is first sent (no target yet).
    private func trackGainToSend(on: Bool, target: Double) -> TrackGain {
        if playing.track != 0, playing.target == 0 {
            let expected = expectation
            (playing.expected, playing.expectedPeakDb, playing.basis) = (expected.loudness, expected.peakDb, expected.basis)
        }
        playing.on = on
        playing.target = target
        return playing
    }

    // MARK: Phase

    public var linearPhaseAvailable: Bool { status.reachable && status.supportsLinearPhase }
    public var linearPhaseOn: Bool { pendingLinearPhase ?? status.linearPhase }

    public func setLinearPhase(_ on: Bool) {
        guard linearPhaseAvailable, on != linearPhaseOn else { return }
        pendingLinearPhase = on
        linearPhaseTask?.cancel()
        linearPhaseTask = Task { [weak self, client] in
            guard !Task.isCancelled else { return }
            let sent = (try? await client.setLinearPhase(on)) != nil
            guard let self, !Task.isCancelled else { return }
            if sent { self.status.linearPhase = on }
            self.pendingLinearPhase = nil
        }
    }
}
