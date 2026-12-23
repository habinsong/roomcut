//
// RoomTuneAnalysis.swift — Phase 3: multi-measurement room analysis → safe EQ cuts.
//
// iPhone mics are noisy/AGC'd, and any single point is position-dependent (room
// research: "never measure at one mic location" — 10 cm moves the 1–2 kHz region by
// up to 16 dB). So we take SEVERAL measurements and keep only what's consistent: the
// per-band MEDIAN across runs (rejects outliers / one-off spikes), then flag bands
// that stick UP beyond a broad trend (room modes) and emit conservative CUTs. We
// never boost and never chase deep, position-specific dips (those smooth out in the
// median anyway). Correction strength is user-selectable (Low/Medium/High).
//
import Foundation

public enum RoomTuneStrength: String, CaseIterable, Identifiable {
    case low, medium, high
    public var id: String { rawValue }
    public var title: String {
        switch self {
        case .low:    return L("약하게", "Low", "弱め", "Faible", "Niedrig")
        case .medium: return L("표준", "Medium", "標準", "Standard", "Standard")
        case .high:   return L("강하게", "High", "強め", "Élevé", "Hoch")
        }
    }
    var maxCutDb: Double {
        switch self { case .low: return 3.0; case .medium: return 5.0; case .high: return 6.5 }
    }
    var thresholdDb: Double {   // how far above the trend a band must stick to be cut
        switch self { case .low: return 3.5; case .medium: return 2.5; case .high: return 2.0 }
    }
}

public struct RoomTuneResult {
    public let bands: [ParametricBand]
    public let response: [(freq: Double, db: Double)]   // the median curve (Before)
    public let summary: String
}

public enum RoomTuneAnalysis {
    static let lowLimitHz = 60.0       // below: unreliable (mic + speaker)
    static let highLimitHz = 4000.0    // above: position/mic variance too high
    static let maxBands = 5

    public static func bandResponse(samples: [Float], sampleRate: Double) throws -> [(freq: Double, db: Double)] {
        try RoomTuneResponse.measure(samples: samples, sampleRate: sampleRate)
    }

    // Several band responses → median curve → trend → consistent peaks → safe cuts.
    public static func analyze(responses: [[(freq: Double, db: Double)]],
                        strength: RoomTuneStrength) -> RoomTuneResult {
        guard let first = responses.first(where: { !$0.isEmpty }) else {
            return RoomTuneResult(bands: [], response: [], summary: L("측정 데이터가 없습니다", "No measurement data", "測定データがありません", "Aucune donnée de mesure", "Keine Messdaten"))
        }
        // Per-band median across runs — rejects a single noisy/AGC'd measurement.
        var median: [(freq: Double, db: Double)] = []
        for j in first.indices {
            let dbs = responses.compactMap { j < $0.count ? $0[j].db : nil }.sorted()
            guard !dbs.isEmpty else { continue }
            median.append((first[j].freq, dbs[dbs.count / 2]))
        }
        // Broad 1-octave trend.
        var trend: [Double] = []
        for i in median.indices {
            let lo = max(0, i - 3), hi = min(median.count, i + 4)
            trend.append(median[lo..<hi].map { $0.db }.reduce(0, +) / Double(hi - lo))
        }
        // Peaks above the trend, inside the trustworthy band, gated by strength.
        var peaks: [(freq: Double, dev: Double)] = []
        for i in median.indices {
            let dev = median[i].db - trend[i]
            if dev > strength.thresholdDb, median[i].freq >= lowLimitHz, median[i].freq <= highLimitHz {
                peaks.append((median[i].freq, dev))
            }
        }
        // Merge neighbours within a half-octave (largest deviation wins).
        peaks.sort { $0.freq < $1.freq }
        var groups: [[(freq: Double, dev: Double)]] = []
        for p in peaks {
            if let last = groups.last?.last, p.freq / last.freq < sqrt(2.0) {
                groups[groups.count - 1].append(p)
            } else {
                groups.append([p])
            }
        }
        var merged = groups.compactMap { $0.max { $0.dev < $1.dev } }
        merged.sort { $0.dev > $1.dev }

        let bands = merged.prefix(maxBands).map { peak in
            ParametricBand(enabled: true, type: 0 /* Bell */,
                           freqHz: peak.freq, gainDb: -min(peak.dev, strength.maxCutDb), q: 2.0)
        }
        let summary = bands.isEmpty
            ? L("\(responses.count)회 측정에서 공통으로 줄일 피크를 찾지 못했습니다.", "No peak common to the \(responses.count) runs needs cutting.", "\(responses.count)回の測定に共通する下げるべきピークはありません。", "Aucun pic commun aux \(responses.count) mesures à atténuer.", "Keine gemeinsame Spitze aus \(responses.count) Messungen zum Absenken.")
            : L("\(responses.count)회 공통: ", "Common to \(responses.count) runs: ", "\(responses.count)回共通: ", "Commun aux \(responses.count) mesures : ", "Gemeinsam in \(responses.count) Messungen: ") + bands.map {
                "\(Int($0.freqHz.rounded()))Hz \(String(format: "%.1f", $0.gainDb))dB"
              }.joined(separator: " · ")
        return RoomTuneResult(bands: Array(bands), response: median, summary: summary)
    }

}
