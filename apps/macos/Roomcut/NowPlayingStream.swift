import Foundation

// The helper process writes newline-delimited JSON on a pipe, and a read can end
// anywhere — mid-line, on the newline, or across several lines at once. This
// keeps the leftovers so the decoder only ever sees whole lines.
public struct NowPlayingLineReader {
    // A line this long is not something the helper writes; it means the pipe is
    // carrying junk. Drop what is buffered and pick up at the next newline rather
    // than growing until the app runs out of memory.
    public static let lineLimit = 1 << 20   // 1 MiB

    private var buffer = Data()
    private var discarding = false

    public init() {}

    public var pendingBytes: Int { buffer.count }
    public var isResynchronising: Bool { discarding }

    public mutating func take(_ data: Data) -> [Data] {
        var lines: [Data] = []
        buffer.append(data)
        while let newline = buffer.firstIndex(of: 0x0A) {
            let line = buffer.subdata(in: buffer.startIndex..<newline)
            buffer.removeSubrange(buffer.startIndex...newline)
            if discarding {
                discarding = false   // that newline ends the junk
                continue
            }
            if !line.isEmpty { lines.append(line) }
        }
        if buffer.count > Self.lineLimit {
            buffer.removeAll(keepingCapacity: false)
            discarding = true
        }
        return lines
    }

    public mutating func reset() {
        buffer.removeAll(keepingCapacity: false)
        discarding = false
    }
}

// Reads a helper's pipe until it closes. At end of file `availableData` returns
// nothing, and a handler left in place is called again at once, over and over:
// a whole core spent on a helper that has already exited.
public enum NowPlayingPipe {
    public static func read(_ handle: FileHandle, onData: @escaping @Sendable (Data) -> Void) {
        handle.readabilityHandler = { handle in
            let data = handle.availableData
            guard !data.isEmpty else {
                handle.readabilityHandler = nil
                return
            }
            onData(data)
        }
    }
}

// Whether to start the helper again after it exits on its own. A helper that
// dies again right after being restarted is given up on; one that has run for a
// while earns its next restart back.
public struct NowPlayingRestartPolicy {
    public static let stableAfter: TimeInterval = 60
    private var retried = false
    private var startedAt: Date?

    public init() {}

    public mutating func started(at moment: Date) { startedAt = moment }

    public mutating func shouldRestart(at moment: Date) -> Bool {
        if let startedAt, moment.timeIntervalSince(startedAt) >= Self.stableAfter { retried = false }
        guard !retried else { return false }
        retried = true
        return true
    }
}

// Where playback has got to between helper updates. The helper reports elapsed
// time as of its own timestamp; this carries it forward so the position moves
// once a second without asking the helper again.
public struct NowPlayingClock {
    private var elapsed: Double = 0
    private var at = Date()

    public init() {}

    public mutating func rebaseline(elapsed: Double, at moment: Date) {
        self.elapsed = elapsed
        self.at = moment
    }

    // Paused holds where it is. Playing advances by the wall clock times the
    // playback rate, never backwards (a helper timestamp can arrive from the
    // future), and never past a known duration.
    public func position(playing: Bool, rate: Double, duration: Double, now: Date = Date()) -> Double {
        guard playing else { return elapsed }
        let advanced = elapsed + max(0, now.timeIntervalSince(at) * rate)
        return duration > 0 ? min(advanced, duration) : advanced
    }
}
