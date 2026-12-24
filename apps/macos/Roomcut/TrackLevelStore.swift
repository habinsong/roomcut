import CryptoKit
import Foundation

// What is playing, as the player names it.
public struct PlayingTrack: Equatable, Sendable {
    public var title: String
    public var artist: String
    public var album: String
    public var duration: Double   // s; 0 = not told

    public init(title: String, artist: String, album: String = "", duration: Double) {
        self.title = title
        self.artist = artist
        self.album = album
        self.duration = duration
    }

    // The first artist in the upper half, the names in the lower. Without the
    // duration, which players often send late. 0 = no title.
    var id: UInt64 {
        let names = Self.hash([title, artist])
        return names == 0 ? 0 : Self.hash([firstArtist]) & ~0xFFFF_FFFF | max(1, names & 0xFFFF_FFFF)
    }
    private var firstArtist: String {
        let guests = artist.range(of: #"\s*(,|;|&|\b(feat|ft|featuring|with|x)\b)"#, options: [.regularExpression, .caseInsensitive])
        return guests.map { $0.lowerBound > artist.startIndex ? String(artist[..<$0.lowerBound]) : artist } ?? artist
    }
    // Without the artist, which differs along a compilation. 0 = no album.
    var albumID: UInt64 { Self.hash([album]) }

    private static func hash(_ names: [String]) -> UInt64 {
        let names = names.map { $0.trimmingCharacters(in: .whitespacesAndNewlines).lowercased() }
        guard names.first?.isEmpty == false else { return 0 }
        let digest = SHA256.hash(data: Data(names.joined(separator: "|").utf8))
        return max(1, digest.prefix(8).reduce(0) { $0 << 8 | UInt64($1) })
    }
}

public struct TrackLevel: Equatable, Sendable {
    public var track: UInt64
    public var album: UInt64      // 0 = none, or not asked for
    public var loudness: Double   // LUFS, integrated
    public var peakDb: Double
    public var seconds: Double    // measured

    public init(track: UInt64, album: UInt64 = 0, loudness: Double, peakDb: Double, seconds: Double) {
        self.track = track
        self.album = album
        self.loudness = loudness
        self.peakDb = peakDb
        self.seconds = seconds
    }
}

// What each track measured, by the hash of its name.
@MainActor
final class TrackLevelStore {
    static let capacity = 2000
    static let minSeconds = 20.0, longSeconds = 90.0
    nonisolated static let usualLoudness = -12.0   // LUFS
    // With fewer tracks heard an album is taken to have one at most 6 dB below the usual.
    static let albumTracks = 3, albumFloor = 6.0
    // Tracks of an artist that say as much as the usual loudness.
    static let artistWeight = 0.5

    struct Record: Codable, Equatable {
        var loudness: Double
        var peakDb: Double
        var seconds: Double
        var album: UInt64?
        var savedAt: Date
    }
    struct Expectation: Equatable {
        var loudness: Double   // LUFS
        var peakDb = -120.0
        var basis = TrackGain.Basis.guess
    }

    static func defaultFileURL() -> URL {
        let base = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first
            ?? FileManager.default.temporaryDirectory
        return base.appendingPathComponent("com.habinsong.roomcut", isDirectory: true)
            .appendingPathComponent("track-levels.json")
    }

    private let fileURL: URL?
    private let queue = DispatchQueue(label: "com.roomcut.track-levels", qos: .utility)
    private lazy var records = load()

    // Without a file it lasts as long as the app.
    init(fileURL: URL? = nil) { self.fileURL = fileURL }

    func record(for track: UInt64) -> Record? { records[String(track)] }

    // Measured is half of it, or 90 s where the duration is not told. With an
    // album: of the loudest and the highest-peaking track heard of it.
    func expectation(track: UInt64, album: UInt64, duration: Double) -> Expectation {
        let own = record(for: track)
        let measured = own.map { $0.seconds >= (duration > 0 ? duration / 2 : Self.longSeconds) } ?? false
        guard album != 0 else {
            guard let own else { return guess(track) }
            return Expectation(loudness: own.loudness, peakDb: own.peakDb, basis: measured ? .track : .like)
        }
        var heard = records.values.filter { $0.album == album }
        if let own, own.album != album { heard.append(own) }
        guard let loudest = heard.map(\.loudness).max(), let peakDb = heard.map(\.peakDb).max() else { return guess(track) }
        let floor = heard.count < Self.albumTracks ? typicalLoudness - Self.albumFloor : -.infinity
        return Expectation(loudness: max(loudest, floor), peakDb: peakDb, basis: measured ? .track : .album)
    }

    private func guess(_ track: UInt64) -> Expectation {
        let usual = typicalLoudness, artist = track >> 32
        let heard = artist == 0 ? [] : records.filter { (UInt64($0.key) ?? 0) >> 32 == artist }.map(\.value.loudness)
        guard !heard.isEmpty else { return Expectation(loudness: usual) }
        return Expectation(loudness: (Self.artistWeight * usual + heard.reduce(0, +)) / (Self.artistWeight + Double(heard.count)), basis: .like)
    }

    // The middle one of the tracks measured so far.
    var typicalLoudness: Double {
        guard records.count >= 5 else { return Self.usualLoudness }
        return records.values.map(\.loudness).sorted()[records.count / 2]
    }

    // A short listen does not replace a long one.
    func remember(_ level: TrackLevel, at date: Date = Date()) {
        guard level.track != 0, level.loudness.isFinite, level.peakDb.isFinite, level.seconds >= Self.minSeconds,
              level.seconds >= 0.8 * (record(for: level.track)?.seconds ?? 0) else { return }
        records[String(level.track)] = Record(
            loudness: level.loudness, peakDb: level.peakDb, seconds: level.seconds,
            album: level.album != 0 ? level.album : record(for: level.track)?.album, savedAt: date)
        if records.count > Self.capacity, let oldest = records.min(by: { $0.value.savedAt < $1.value.savedAt }) {
            records[oldest.key] = nil
        }
        save()
    }

    func waitUntilSaved() { queue.sync {} }

    private func load() -> [String: Record] {
        guard let fileURL, let data = try? Data(contentsOf: fileURL) else { return [:] }
        return (try? JSONDecoder().decode([String: Record].self, from: data)) ?? [:]
    }

    private func save() {
        guard let fileURL else { return }
        queue.async { [records] in
            guard let data = try? JSONEncoder().encode(records) else { return }
            try? FileManager.default.createDirectory(at: fileURL.deletingLastPathComponent(), withIntermediateDirectories: true)
            try? data.write(to: fileURL, options: .atomic)
        }
    }
}
