import Foundation


public struct LRCLIBTrackRequest: Hashable, Sendable {
    public let title: String
    public let artist: String
    public let album: String
    public let duration: Double

    public init(title: String, artist: String, album: String, duration: Double) {
        self.title = title
        self.artist = artist
        self.album = album
        self.duration = duration
    }
}

actor LRCLIBLookupCoordinator {
    private var tasks: [String: Task<String?, Never>] = [:]

    func value(
        for key: String,
        operation: @escaping @Sendable () async -> String?
    ) async -> String? {
        if let task = tasks[key] {
            return await task.value
        }

        let task = Task { await operation() }
        tasks[key] = task
        let result = await task.value
        tasks[key] = nil
        return result
    }
}

// What one HTTP exchange came back with.
enum LRCLIBReply: Sendable {
    case ok(Data)
    case missing                  // LRCLIB answered: it has nothing for this request
    case rateLimited
    case failed                   // network or server trouble; worth trying again
}

// What one lookup came to.
enum LRCLIBOutcome: Equatable, Sendable {
    case found(String)
    case missing
    case limited
    case failed

    // Two requests race for the same track (exact and search). Words from either
    // win; "there is nothing" is only true when both of them said so.
    static func combined(_ a: LRCLIBOutcome, _ b: LRCLIBOutcome) -> LRCLIBOutcome {
        if case .found = a { return a }
        if case .found = b { return b }
        if a == .limited || b == .limited { return .limited }
        if a == .failed || b == .failed { return .failed }
        return .missing
    }
}

// LRCLIB asks clients to honour Retry-After on 429: nothing is sent until then.
actor LRCLIBRateGate {
    private var blockedUntil = Date.distantPast

    func isBlocked(now: Date = Date()) -> Bool { now < blockedUntil }

    func block(for seconds: TimeInterval, now: Date = Date()) {
        blockedUntil = max(blockedUntil, now.addingTimeInterval(seconds))
    }
}

// Tracks LRCLIB had no synced lyrics for, so replaying them does not ask again.
// Kept in memory and for a while only: LRCLIB fetches missing lyrics in the
// background, so a miss today can be a hit later.
actor LRCLIBMissCache {
    static let lifetime: TimeInterval = 6 * 60 * 60
    static let capacity = 500
    private var misses: [String: Date] = [:]

    func contains(_ key: String, now: Date = Date()) -> Bool {
        guard let at = misses[key] else { return false }
        if now.timeIntervalSince(at) < Self.lifetime { return true }
        misses[key] = nil
        return false
    }

    func record(_ key: String, now: Date = Date()) {
        misses[key] = now
        if misses.count > Self.capacity,
           let oldest = misses.min(by: { $0.value < $1.value })?.key {
            misses[oldest] = nil
        }
    }

    func clear() { misses = [:] }
}

public enum LRCLIBClient {
    private struct Record: Decodable {
        let trackName: String?
        let artistName: String?
        let duration: Double?
        let syncedLyrics: String?
    }

    private static let persistentCache = LRCLIBLyricsCache()
    private static let lookupCoordinator = LRCLIBLookupCoordinator()
    private static let rateGate = LRCLIBRateGate()
    private static let misses = LRCLIBMissCache()
    // Synced lines are timed to one edit of a song; a search hit whose length is
    // further off than this would scroll out of step.
    static let searchDurationTolerance = 5.0
    static let maximumAttempts = 3
    static let retryDelayNanoseconds: UInt64 = 2_000_000_000
    static let requestTimeout: TimeInterval = 20
    static let maximumConnectionsPerHost = 18
    static let searchHedgeDelayNanoseconds: UInt64 = 0

    private static let session: URLSession = {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.urlCache = nil
        configuration.requestCachePolicy = .reloadIgnoringLocalCacheData
        configuration.timeoutIntervalForRequest = requestTimeout
        configuration.timeoutIntervalForResource = requestTimeout + 2
        configuration.waitsForConnectivity = false
        configuration.httpMaximumConnectionsPerHost = maximumConnectionsPerHost
        return URLSession(configuration: configuration)
    }()

    public static func prewarm() async {
        guard let url = URL(string: "https://lrclib.net/") else { return }
        var request = URLRequest(url: url)
        request.httpMethod = "HEAD"
        request.timeoutInterval = 3
        addHeaders(to: &request)
        _ = try? await session.data(for: request)
    }

    /// Number of tracks currently in the on-disk lyrics cache.
    public static func cachedTrackCount() async -> Int {
        await persistentCache.count()
    }

    /// Erase the on-disk lyrics cache (Settings → Lyrics).
    public static func clearCache() async {
        await persistentCache.clear()
        await misses.clear()
    }

    public static func fetchSyncedLyrics(
        title: String,
        artist: String,
        album: String,
        duration: Double
    ) async -> String? {
        let key = cacheKey(
            title: title,
            artist: artist,
            duration: duration
        )
        if let cached = await cachedLyrics(
            key: key,
            title: title,
            artist: artist,
            duration: duration
        ) {
            return cached
        }

        if await misses.contains(key) { return nil }

        return await lookupCoordinator.value(for: key) {
            if let cached = await cachedLyrics(
                key: key,
                title: title,
                artist: artist,
                duration: duration
            ) {
                return cached
            }
            return await fetchAndCache(
                key: key,
                title: title,
                artist: artist,
                album: album,
                duration: duration
            )
        }
    }

    private static func cachedLyrics(
        key: String,
        title: String,
        artist: String,
        duration: Double
    ) async -> String? {
        let match = await persistentCache.value(
            for: key,
            identityPrefix: cacheIdentityPrefix(title: title, artist: artist),
            duration: duration > 0 ? Int(duration.rounded()) : nil
        )
        guard let match else { return nil }
        if match.key != key {
            await persistentCache.insert(match.lyrics, for: key)
        }
        return match.lyrics
    }

    public static func prefetchSyncedLyrics(
        _ requests: [LRCLIBTrackRequest]
    ) async -> [LRCLIBTrackRequest] {
        await withTaskGroup(of: LRCLIBTrackRequest?.self) { group in
            for request in requests {
                group.addTask {
                    let lyrics = await fetchSyncedLyrics(
                        title: request.title,
                        artist: request.artist,
                        album: request.album,
                        duration: request.duration
                    )
                    return lyrics == nil ? request : nil
                }
            }

            var failed: [LRCLIBTrackRequest] = []
            for await request in group {
                if let request {
                    failed.append(request)
                }
            }
            return failed
        }
    }

    static func forEachConcurrently(
        _ requests: [LRCLIBTrackRequest],
        operation: @escaping @Sendable (LRCLIBTrackRequest) async -> Void
    ) async {
        await withTaskGroup(of: Void.self) { group in
            for request in requests {
                group.addTask {
                    await operation(request)
                }
            }
            await group.waitForAll()
        }
    }

    // Attempts are staggered rather than serial, so a slow first request does not
    // hold up the next one. Only a failure is worth another attempt: an answer,
    // including "nothing here" or "slow down", ends it.
    static func retrying(
        maxAttempts: Int,
        retryDelayNanoseconds: UInt64,
        operation: @escaping @Sendable () async -> LRCLIBOutcome
    ) async -> LRCLIBOutcome {
        guard maxAttempts > 0 else { return .failed }

        return await withTaskGroup(of: LRCLIBOutcome?.self) { group in
            for attempt in 0..<maxAttempts {
                group.addTask {
                    if attempt > 0 {
                        do {
                            try await Task.sleep(
                                nanoseconds: retryDelayNanoseconds * UInt64(attempt)
                            )
                        } catch {
                            return nil
                        }
                    }
                    guard !Task.isCancelled else { return nil }
                    return await operation()
                }
            }

            while let result = await group.next() {
                if let result, result != .failed {
                    group.cancelAll()
                    return result
                }
            }
            return .failed
        }
    }

    private static func fetchAndCache(
        key: String,
        title: String,
        artist: String,
        album: String,
        duration: Double
    ) async -> String? {
        var outcome = await fetchAttempt(
            title: title, artist: artist, album: album, duration: duration
        )

        // Broadened fallback. Apple Music (and other stores) tag titles like
        // "Song (feat. X)" / "Song (Remastered 2011)" / "Song - Single Version",
        // credit multiple artists, and file albums differently from LRCLIB, all of
        // which sink the exact lookup. Retry once with a cleaned title, the primary
        // artist, and no album so the search can still land a synced match. This
        // only runs after the normal lookup found nothing, so it can't change an
        // existing good match.
        let relaxedTitle = cleanedTitle(title)
        let relaxedArtist = primaryArtist(artist)
        if outcome == .missing,
           relaxedTitle != title || relaxedArtist != artist || !album.isEmpty {
            outcome = await fetchAttempt(
                title: relaxedTitle, artist: relaxedArtist, album: "", duration: duration
            )
        }

        switch outcome {
        case .found(let lyrics):
            await persistentCache.insert(lyrics, for: key)
            return lyrics
        case .missing:
            await misses.record(key)
            return nil
        case .limited, .failed:
            return nil
        }
    }

    private static func fetchAttempt(
        title: String,
        artist: String,
        album: String,
        duration: Double
    ) async -> LRCLIBOutcome {
        guard let exactURL = lookupURL(
            title: title,
            artist: artist,
            album: album,
            duration: duration
        ),
        let searchURL = searchURL(title: title, artist: artist, album: album) else {
            return .failed
        }
        return await retrying(
            maxAttempts: maximumAttempts,
            retryDelayNanoseconds: retryDelayNanoseconds
        ) {
            await fetchOnce(
                exactURL: exactURL,
                searchURL: searchURL,
                title: title,
                artist: artist,
                duration: duration
            )
        }
    }

    // Strip store-added qualifiers LRCLIB usually omits: a trailing "(…)" / "[…]"
    // (feat., Remastered, Live, Deluxe…) and a trailing " - …" suffix.
    static func cleanedTitle(_ title: String) -> String {
        var s = title.replacingOccurrences(
            of: #"\s*[\(\[][^\)\]]*[\)\]]\s*$"#, with: "", options: .regularExpression)
        s = s.replacingOccurrences(of: #"\s+-\s+.*$"#, with: "", options: .regularExpression)
        let trimmed = s.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? title : trimmed
    }

    // Take the lead artist before a "feat./ft./featuring" credit. Conservative on
    // purpose: it does NOT split on "&" or "," since duos are often filed in full.
    static func primaryArtist(_ artist: String) -> String {
        let s = artist.replacingOccurrences(
            of: #"(?i)\s*(feat\.?|ft\.?|featuring)\s+.*$"#, with: "", options: .regularExpression)
        let trimmed = s.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? artist : trimmed
    }

    private static func fetchOnce(
        exactURL: URL,
        searchURL: URL,
        title: String,
        artist: String,
        duration: Double
    ) async -> LRCLIBOutcome {
        await withTaskGroup(of: LRCLIBOutcome.self) { group -> LRCLIBOutcome in
            group.addTask {
                outcome(of: await request(exactURL, timeout: requestTimeout)) { data in
                    (try? JSONDecoder().decode(Record.self, from: data))?
                        .syncedLyrics?
                        .nonEmpty
                }
            }
            group.addTask {
                if searchHedgeDelayNanoseconds > 0 {
                    try? await Task.sleep(
                        nanoseconds: searchHedgeDelayNanoseconds
                    )
                }
                guard !Task.isCancelled else { return .failed }
                return outcome(of: await request(searchURL, timeout: requestTimeout)) { data in
                    syncedLyrics(
                        fromSearchResponse: data,
                        title: title,
                        artist: artist,
                        duration: duration
                    )
                }
            }

            var combined = LRCLIBOutcome.missing
            while let result = await group.next() {
                combined = LRCLIBOutcome.combined(combined, result)
                if case .found = combined {
                    group.cancelAll()
                    break
                }
            }
            return combined
        }
    }

    private static func outcome(of reply: LRCLIBReply, lyrics: (Data) -> String?) -> LRCLIBOutcome {
        switch reply {
        case .ok(let data): return lyrics(data).map(LRCLIBOutcome.found) ?? .missing
        case .missing:      return .missing
        case .rateLimited:  return .limited
        case .failed:       return .failed
        }
    }

    static func lookupURL(
        title: String,
        artist: String,
        album: String,
        duration: Double
    ) -> URL? {
        var components = URLComponents(string: "https://lrclib.net/api/get")
        var items = [
            URLQueryItem(name: "track_name", value: title),
            URLQueryItem(name: "artist_name", value: artist),
        ]
        if !album.isEmpty {
            items.append(URLQueryItem(name: "album_name", value: album))
        }
        if duration > 0 {
            items.append(
                URLQueryItem(name: "duration", value: String(Int(duration.rounded())))
            )
        }
        components?.queryItems = items
        return components?.url
    }

    static func syncedLyrics(
        fromSearchResponse data: Data,
        title: String,
        artist: String,
        duration: Double
    ) -> String? {
        guard let records = try? JSONDecoder().decode([Record].self, from: data) else {
            return nil
        }
        return records
            .filter { $0.syncedLyrics?.nonEmpty != nil
                && accepts($0, title: title, artist: artist, duration: duration) }
            .max {
                score($0, title: title, artist: artist, duration: duration)
                    < score($1, title: title, artist: artist, duration: duration)
            }?
            .syncedLyrics?
            .nonEmpty
    }

    public static func cacheKey(
        title: String,
        artist: String,
        duration: Double
    ) -> String {
        cacheIdentityPrefix(title: title, artist: artist)
            + (duration > 0 ? String(Int(duration.rounded())) : "")
    }

    static func cacheIdentityPrefix(title: String, artist: String) -> String {
        [normalized(title), normalized(artist), ""].joined(separator: "|")
    }

    private static func normalized(_ value: String) -> String {
        value
            .folding(
                options: [.caseInsensitive, .diacriticInsensitive, .widthInsensitive],
                locale: Locale(identifier: "en_US_POSIX")
            )
            .trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private static func searchURL(
        title: String,
        artist: String,
        album: String
    ) -> URL? {
        var components = URLComponents(string: "https://lrclib.net/api/search")
        var items = [
            URLQueryItem(name: "track_name", value: title),
            URLQueryItem(name: "artist_name", value: artist),
        ]
        if !album.isEmpty {
            items.append(URLQueryItem(name: "album_name", value: album))
        }
        components?.queryItems = items
        return components?.url
    }

    // Search ranks loosely, so the best-scoring hit can still be another song. It
    // has to be the same title, and either about the same length or — when a
    // length is unknown — by the same artist.
    private static func accepts(
        _ record: Record,
        title: String,
        artist: String,
        duration: Double
    ) -> Bool {
        guard matchKey(cleanedTitle(record.trackName ?? "")) == matchKey(cleanedTitle(title)) else {
            return false
        }
        if duration > 0, let candidate = record.duration {
            return abs(candidate - duration) <= searchDurationTolerance
        }
        let wanted = matchKey(primaryArtist(artist))
        let offered = matchKey(primaryArtist(record.artistName ?? ""))
        return !wanted.isEmpty && !offered.isEmpty
            && (offered.contains(wanted) || wanted.contains(offered))
    }

    // Letters and digits only, so "Don't" matches "Don’t" and spacing is moot.
    private static func matchKey(_ value: String) -> String {
        let folded = normalized(value)
        let kept = String(String.UnicodeScalarView(
            folded.unicodeScalars.filter { CharacterSet.alphanumerics.contains($0) }))
        return kept.isEmpty ? folded : kept
    }

    private static func score(
        _ record: Record,
        title: String,
        artist: String,
        duration: Double
    ) -> Int {
        var value = 0
        if normalized(record.trackName ?? "") == normalized(title) { value += 100 }
        if normalized(record.artistName ?? "") == normalized(artist) { value += 100 }
        if duration > 0, let candidateDuration = record.duration {
            value += max(0, 50 - Int(abs(candidateDuration - duration).rounded()))
        }
        return value
    }

    private static func request(_ url: URL, timeout: TimeInterval) async -> LRCLIBReply {
        if await rateGate.isBlocked() { return .rateLimited }
        var request = URLRequest(url: url)
        request.timeoutInterval = timeout
        addHeaders(to: &request)

        guard let (data, response) = try? await session.data(for: request),
              let http = response as? HTTPURLResponse else {
            return .failed
        }
        switch http.statusCode {
        case 200:
            return .ok(data)
        case 429:
            await rateGate.block(for: retryAfter(http.value(forHTTPHeaderField: "Retry-After")))
            return .rateLimited
        case 400..<500:
            return .missing   // 404 TrackNotFound, or a request that will not get better
        default:
            return .failed
        }
    }

    // Seconds to stay quiet after a 429. LRCLIB sends a number; anything else
    // gets a minute, and no header can silence lyrics for more than an hour.
    static func retryAfter(_ header: String?) -> TimeInterval {
        guard let header, let seconds = Double(header.trimmingCharacters(in: .whitespaces)),
              seconds.isFinite, seconds > 0 else { return 60 }
        return min(seconds, 3600)
    }

    static let userAgent: String = {
        let version = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "dev"
        return "Roomcut v\(version) (https://github.com/habinsong/roomcut)"
    }()

    private static func addHeaders(to request: inout URLRequest) {
        request.setValue(userAgent, forHTTPHeaderField: "User-Agent")
        request.setValue(userAgent, forHTTPHeaderField: "Lrclib-Client")
        request.setValue("application/json", forHTTPHeaderField: "Accept")
    }
}
