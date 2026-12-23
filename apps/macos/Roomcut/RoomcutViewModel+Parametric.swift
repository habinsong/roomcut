import Foundation
import Combine
import CRoomcutClient
import RoomcutPresentationCore

// The N-band parametric EQ. Each setter validates one field and leaves the rest
// of the band alone, so a view can bind straight to it.
extension RoomcutViewModel {
    public func setParametricBand(_ index: Int, _ band: ParametricBand) {
        guard ensureParametricAvailable() else { return }
        guard parametric.indices.contains(index) else { return }
        var b = band
        b.type = max(0, min(ParametricBand.Kind.allCases.count - 1, b.type))
        b.freqHz = Self.clamp(b.freqHz, Self.parametricFreqRange.lowerBound, Self.parametricFreqRange.upperBound)
        b.gainDb = Self.clamp(b.gainDb, Self.parametricGainRange.lowerBound, Self.parametricGainRange.upperBound)
        b.q = Self.clamp(b.q, Self.parametricQRange.lowerBound, Self.parametricQRange.upperBound)
        parametric[index] = b
        schedulePushParams()
    }

    // Convenience mutators used by the editor controls.
    public func setParametricEnabled(_ index: Int, _ on: Bool) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.enabled = on; setParametricBand(index, b)
    }
    public func setParametricType(_ index: Int, _ type: Int) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.type = type; setParametricBand(index, b)
    }
    public func setParametricFreq(_ index: Int, _ hz: Double) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.freqHz = hz; setParametricBand(index, b)
    }
    public func setParametricGain(_ index: Int, _ db: Double) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.gainDb = db; setParametricBand(index, b)
    }
    public func setParametricQ(_ index: Int, _ q: Double) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.q = q; setParametricBand(index, b)
    }
    public func setParametricDynamic(_ index: Int, _ on: Bool) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]
        b.dynamic = on
        // Turning it on with nothing to give away would look broken, so start it
        // where a resonance actually gets caught.
        if on && b.rangeDb <= 0 { b.rangeDb = 6 }
        setParametricBand(index, b)
    }
    public func setParametricThreshold(_ index: Int, _ db: Double) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.thresholdDb = db; setParametricBand(index, b)
    }
    public func setParametricRange(_ index: Int, _ db: Double) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.rangeDb = db; setParametricBand(index, b)
    }
    public func setParametricAttack(_ index: Int, _ ms: Double) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.attackMs = ms; setParametricBand(index, b)
    }
    public func setParametricRelease(_ index: Int, _ ms: Double) {
        guard parametric.indices.contains(index) else { return }
        var b = parametric[index]; b.releaseMs = ms; setParametricBand(index, b)
    }
    public var dynamicEqAvailable: Bool { status.reachable && status.supportsDynamicEq }

    public enum FileImport: Equatable {
        case measurement(MeasurementCorrection)
        case filters(EqualizerImport)
    }

    // A file from the listener: either an equalizer somebody made (APO/AutoEq
    // filter lines) or a measured response to flatten. Either way all six bands
    // are replaced, the unused ones off, as one undo step.
    public func importEqFile(_ data: Data) -> FileImport? {
        let text = String(data: data, encoding: .utf8) ?? String(data: data, encoding: .isoLatin1)
        if let text, EqualizerFile.looksLikeFilterFile(text) {
            return importFilters(EqualizerFile.parse(text)).map(FileImport.filters)
        }
        return importMeasurement(data).map(FileImport.measurement)
    }

    private func importFilters(_ file: EqualizerFile) -> EqualizerImport? {
        guard ensureParametricAvailable() else { return nil }
        do {
            let imported = try EqualizerImport.make(file, sampleRate: audioFormat?.sampleRate ?? 48000,
                                                    frequency: Self.parametricFreqRange,
                                                    gain: Self.parametricGainRange,
                                                    q: Self.parametricQRange)
            beginParameterEdit()
            for (index, band) in imported.bands.enumerated() { setParametricBand(index, band) }
            if let preamp = imported.preampDb {
                preampDb = Self.clamp(preamp, Self.preampRange.lowerBound, Self.preampRange.upperBound)
            }
            endParameterEdit()
            return imported
        } catch EqualizerImport.Failure.graphicEq {
            errorBanner = L("GraphicEQ 형식은 지원하지 않습니다. ParametricEQ 파일을 골라 주세요",
                            "GraphicEQ files are not supported. Choose the ParametricEQ file",
                            "GraphicEQ 形式には対応していません。ParametricEQ ファイルを選んでください",
                            "Le format GraphicEQ n’est pas pris en charge. Choisissez le fichier ParametricEQ",
                            "GraphicEQ-Dateien werden nicht unterstützt. Wählen Sie die ParametricEQ-Datei")
        } catch EqualizerImport.Failure.perChannel {
            errorBanner = L("채널별 필터가 있는 파일은 지원하지 않습니다",
                            "Files with per-channel filters are not supported",
                            "チャンネル別フィルターを含むファイルには対応していません",
                            "Les fichiers avec des filtres par canal ne sont pas pris en charge",
                            "Dateien mit kanalweisen Filtern werden nicht unterstützt")
        } catch {
            errorBanner = L("읽을 수 있는 필터가 없는 파일입니다",
                            "The file has no filters that can be read",
                            "読み取れるフィルターがないファイルです",
                            "Aucun filtre lisible dans ce fichier",
                            "Die Datei enthält keine lesbaren Filter")
        }
        return nil
    }

    // A measured response from a file becomes the parametric bands that flatten
    // it. Nil, with the banner saying why, when the file gives nothing to fit.
    public func importMeasurement(_ data: Data) -> MeasurementCorrection? {
        guard ensureParametricAvailable() else { return nil }
        do {
            let correction = try MeasurementCorrection.fit(data, sampleRate: audioFormat?.sampleRate ?? 48000)
            beginParameterEdit()
            for (index, band) in correction.bands.enumerated() { setParametricBand(index, band) }
            endParameterEdit()
            return correction
        } catch MeasurementCorrection.Failure.outOfRange {
            errorBanner = L("측정 곡선이 20 Hz – 16 kHz를 충분히 덮지 않습니다",
                            "The measurement does not cover enough of 20 Hz – 16 kHz",
                            "測定カーブが 20 Hz – 16 kHz を十分にカバーしていません",
                            "La mesure ne couvre pas assez la plage 20 Hz – 16 kHz",
                            "Die Messung deckt 20 Hz – 16 kHz nicht ausreichend ab")
        } catch {
            errorBanner = L("주파수·dB 두 열을 읽을 수 없는 파일입니다",
                            "No frequency and dB columns could be read from the file",
                            "周波数と dB の列を読み取れないファイルです",
                            "Impossible de lire des colonnes fréquence et dB dans ce fichier",
                            "Aus der Datei ließen sich keine Frequenz- und dB-Spalten lesen")
        }
        return nil
    }

    private func ensureParametricAvailable() -> Bool {
        guard parametricAvailable else {
            errorBanner = status.reachable
                ? L("현재 엔진이 Parametric EQ를 지원하지 않습니다", "This engine does not support Parametric EQ", "現在のエンジンはパラメトリック EQ に対応していません", "Ce moteur ne prend pas en charge l'EQ paramétrique", "Diese Engine unterstützt keinen parametrischen EQ")
                : L("연결 끊김", "Disconnected", "接続が切れています", "Déconnecté", "Getrennt")
            return false
        }
        return true
    }
}
