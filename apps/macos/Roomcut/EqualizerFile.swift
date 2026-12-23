//
// EqualizerFile.swift — an equalizer somebody else made, as the text files
// headphone users pass around: Equalizer APO configuration lines, which is
// also what AutoEq's ParametricEQ.txt is made of.
//
//   Preamp: -6.5 dB
//   Filter 1: ON PK Fc 105 Hz Gain -2.1 dB Q 0.70
//   Filter 2: ON LSC Fc 105 Hz Gain 5.3 dB Q 0.70
//
// Only forms whose meaning is written down are read
// (https://sourceforge.net/p/equalizerapo/wiki/Configuration%20reference/):
// peaking (with Q or "BW Oct"), shelves given by Q at their centre frequency,
// and pass/notch filters with Q. Slope forms ("LS 6dB", "LSC 12 dB"), filters
// with no Q where the reference gives no default, band/all-pass and IIR are
// left out and counted, never guessed at.
//
import Foundation
import CRoomcutClient

public struct EqualizerFile: Equatable {
    public var preampDb: Double?
    public var filters: [ParametricBand]
    public var skippedLines: Int
    public var selectsChannels: Bool   // "Channel: L" and the like
    public var isGraphicEq: Bool

    // Whether this is a filter file at all (and not a measured curve).
    public static func looksLikeFilterFile(_ text: String) -> Bool {
        lines(text).contains { line in
            let lower = line.lowercased()
            return lower.hasPrefix("filter") && lower.contains(":") || lower.hasPrefix("graphiceq:")
        }
    }

    public static func parse(_ text: String) -> EqualizerFile {
        var file = EqualizerFile(preampDb: nil, filters: [], skippedLines: 0,
                                 selectsChannels: false, isGraphicEq: false)
        for line in lines(text) {
            guard let colon = line.firstIndex(of: ":") else { continue }
            let command = line[..<colon].trimmingCharacters(in: .whitespaces).lowercased()
            let words = line[line.index(after: colon)...]
                .split(whereSeparator: { $0 == " " || $0 == "\t" }).map(String.init)
            if command == "preamp" {
                if let value = words.first.flatMap(Double.init), value.isFinite {
                    file.preampDb = (file.preampDb ?? 0) + value
                }
            } else if command == "graphiceq" {
                file.isGraphicEq = true
            } else if command == "channel" {
                if words.map({ $0.lowercased() }) != ["all"] { file.selectsChannels = true }
            } else if command == "filter" || command.hasPrefix("filter ") {
                switch filter(words) {
                case .band(let band): file.filters.append(band)
                case .nothing: break
                case .unsupported: file.skippedLines += 1
                }
            }
        }
        return file
    }

    private static func lines(_ text: String) -> [String] {
        text.split(whereSeparator: \.isNewline)
            .map { $0.trimmingCharacters(in: CharacterSet.whitespaces.union(CharacterSet(charactersIn: "\u{FEFF}"))) }
            .filter { !$0.isEmpty && !$0.hasPrefix("#") }
    }

    private enum Line { case band(ParametricBand), nothing, unsupported }

    // `words` is what follows "Filter n:": ON/OFF, the type, then name/value pairs.
    private static func filter(_ words: [String]) -> Line {
        guard words.count >= 2 else { return .unsupported }
        let state = words[0].lowercased()
        if state == "off" { return .nothing }
        let type = words[1].lowercased()
        if type == "none" { return .nothing }
        guard state == "on", words.count >= 3, words[2].lowercased() == "fc" else { return .unsupported }
        let kind: Int
        switch type {
        case "pk", "peq", "modal": kind = 0
        case "ls", "lsc": kind = 1
        case "hs", "hsc": kind = 2
        case "hp", "hpq": kind = 3
        case "lp", "lpq": kind = 4
        case "no": kind = 5
        default: return .unsupported
        }
        guard let freq = value(after: "fc", in: words), freq > 0 else { return .unsupported }
        var q = value(after: "q", in: words)
        if q == nil, kind == 0, let octaves = value(after: "oct", in: words), octaves > 0 {
            // The width in octaves as the Q of the same bandwidth.
            q = sqrt(pow(2, octaves)) / (pow(2, octaves) - 1)
        }
        guard let q, q > 0 else { return .unsupported }
        let tonal = kind <= 2
        let gain = value(after: "gain", in: words)
        if tonal && gain == nil { return .unsupported }
        if tonal && gain == 0 { return .nothing }
        return .band(ParametricBand(enabled: true, type: kind, freqHz: freq,
                                    gainDb: tonal ? gain ?? 0 : 0, q: q))
    }

    private static func value(after name: String, in words: [String]) -> Double? {
        guard let at = words.firstIndex(where: { $0.lowercased() == name }),
              words.indices.contains(at + 1),
              let value = Double(words[at + 1]), value.isFinite else { return nil }
        return value
    }
}

// A file's filters as the six bands this equalizer has.
public struct EqualizerImport: Equatable {
    public let bands: [ParametricBand]   // EngineParameters.paramBandCount; the unused ones disabled
    public let bandsUsed: Int
    public let filterCount: Int
    public let preampDb: Double?         // already lowered by what the reduction added
    public let rmsErrorDb: Double        // 0 when nothing had to be reduced
    public let skippedLines: Int

    public enum Failure: Error, Equatable {
        case graphicEq
        case perChannel
        case noFilters(skipped: Int)
    }

    public static func make(_ file: EqualizerFile, sampleRate: Double,
                            frequency: ClosedRange<Double>, gain: ClosedRange<Double>,
                            q: ClosedRange<Double>) throws -> EqualizerImport {
        if file.selectsChannels { throw Failure.perChannel }
        if file.filters.isEmpty {
            if file.isGraphicEq { throw Failure.graphicEq }
            throw Failure.noFilters(skipped: file.skippedLines)
        }
        var given = file.filters.map { band in
            RoomcutClientParamBand.make(band.type,
                                        min(max(band.freqHz, frequency.lowerBound), frequency.upperBound),
                                        min(max(band.gainDb, gain.lowerBound), gain.upperBound),
                                        min(max(band.q, q.lowerBound), q.upperBound))
        }
        var native = [RoomcutClientParamBand](repeating: RoomcutClientParamBand(), count: EngineParameters.paramBandCount)
        var rms = 0.0, overshoot = 0.0
        let used = roomcutClientFitFilters(&given, Int32(given.count), sampleRate, &native, &rms, &overshoot)
        guard used >= 0 else { throw Failure.noFilters(skipped: file.skippedLines) }
        let reduced = given.count > EngineParameters.paramBandCount
        let bands = native.map {
            ParametricBand(enabled: $0.enabled != 0, type: Int($0.type), freqHz: $0.freqHz, gainDb: $0.gainDb, q: $0.q)
        }
        return EqualizerImport(bands: bands, bandsUsed: Int(used), filterCount: given.count,
                               preampDb: file.preampDb.map { $0 - (reduced ? overshoot : 0) },
                               rmsErrorDb: reduced ? rms : 0, skippedLines: file.skippedLines)
    }
}

private extension RoomcutClientParamBand {
    static func make(_ type: Int, _ freq: Double, _ gain: Double, _ q: Double) -> RoomcutClientParamBand {
        var band = RoomcutClientParamBand()
        band.enabled = 1
        band.type = UInt32(type)
        band.freqHz = freq
        band.gainDb = gain
        band.q = q
        return band
    }
}
