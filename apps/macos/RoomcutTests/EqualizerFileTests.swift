import XCTest
@testable import RoomcutCore

// An imported equalizer (Equalizer APO lines, AutoEq's ParametricEQ.txt): what
// is read, what is left out, and what reaches the engine.
@MainActor
final class EqualizerFileTests: XCTestCase {
    private let autoEq = """
    Preamp: -6.4 dB
    Filter 1: ON LSC Fc 105 Hz Gain 6.3 dB Q 0.70
    Filter 2: ON PK Fc 220 Hz Gain -2.0 dB Q 0.50
    Filter 3: ON PK Fc 850 Hz Gain 1.5 dB Q 1.50
    Filter 4: ON PK Fc 1900 Hz Gain -1.8 dB Q 2.00
    Filter 5: ON PK Fc 3200 Hz Gain -3.5 dB Q 3.00
    Filter 6: ON PK Fc 5200 Hz Gain 4.0 dB Q 4.00
    Filter 7: ON PK Fc 6800 Hz Gain -2.5 dB Q 5.00
    Filter 8: ON PK Fc 8700 Hz Gain 1.2 dB Q 3.00
    Filter 9: ON PK Fc 12000 Hz Gain -1.0 dB Q 2.00
    Filter 10: ON HSC Fc 10000 Hz Gain 2.5 dB Q 0.70
    """

    private func status() -> EngineStatus {
        var value = EngineStatus()
        value.reachable = true
        value.presetId = "flat"
        value.state = EngineStatus.running
        value.capabilities = EngineStatus.spatialParamsCapability | EngineStatus.parametricCapability
        return value
    }

    func testFilterLinesAreReadAsTheReferenceWritesThem() {
        let file = EqualizerFile.parse("""
        \u{FEFF}# a comment
        Preamp: -6 db
        Preamp: -0.5 dB
        Filter: ON PK Fc 50.0 Hz Gain -10.0 dB Q 2.50
        Filter 2: ON PEQ Fc 100 Hz Gain 1.0 dB BW Oct 1
        Filter 3: ON Modal Fc 100 Hz Gain 3.0 dB Q 5.41 T60 target 100 ms
        Filter 4: ON LS Fc 300 Hz Gain 5.0 dB Q 0.7
        Filter 5: ON HPQ Fc 20.0 Hz Q 0.500
        Filter 6: OFF PK Fc 400 Hz Gain 3 dB Q 1
        Filter 7: ON None
        Filter 8: ON PK Fc 900 Hz Gain 0 dB Q 1
        """)
        XCTAssertEqual(file.preampDb, -6.5)
        XCTAssertEqual(file.skippedLines, 0, "off, empty and 0 dB filters are nothing, not failures")
        XCTAssertEqual(file.filters.map { $0.type }, [0, 0, 0, 1, 3])
        XCTAssertEqual(file.filters.map { $0.freqHz }, [50, 100, 100, 300, 20])
        XCTAssertEqual(file.filters[1].q, 2.0.squareRoot(), accuracy: 1e-9, "one octave wide is Q = sqrt(2)")
        XCTAssertEqual(file.filters[4].gainDb, 0)
    }

    func testFormsWithoutAStatedMeaningAreLeftOutAndCounted() {
        let file = EqualizerFile.parse("""
        Filter 1: ON LS 6dB Fc 50 Hz Gain 7.2 dB
        Filter 2: ON LSC 10.8 dB Fc 300 Hz Gain 5.0 dB
        Filter 3: ON HS Fc 1000 Hz Gain -3.0 dB
        Filter 4: ON AP Fc 900 Hz Q 0.707
        Filter 5: ON BP Fc 1000 Hz Q 0.100
        Filter 6: ON IIR Order 1 Coefficients 1 0 1 0
        Filter 7: ON LP Fc 8000 Hz
        Filter 8: ON PK Fc 100 Hz Gain abc dB Q 1
        Filter 9: ON PK Fc 100 Hz Gain 2 dB Q 1
        """)
        XCTAssertEqual(file.filters.count, 1)
        XCTAssertEqual(file.skippedLines, 8)
    }

    func testAMeasurementIsNotTakenForAFilterFile() {
        XCTAssertFalse(EqualizerFile.looksLikeFilterFile("Frequency,SPL\n20,1\n1000,2\n"))
        XCTAssertFalse(EqualizerFile.looksLikeFilterFile("* Filter Settings file\n20 1.5\n"))
        XCTAssertTrue(EqualizerFile.looksLikeFilterFile(autoEq))
        XCTAssertTrue(EqualizerFile.looksLikeFilterFile("GraphicEQ: 20 -1.0; 21 -1.2"))
    }

    func testImportingAnAutoEqFileFillsTheBankAndThePreampInOneUndoStep() async throws {
        let client = FakeEngineClient()
        client.states = [status()]
        client.params = .flat
        let model = RoomcutViewModel(client: client, debounceNanoseconds: 1_000_000)
        await model.refreshNow()
        let before = model.parametric

        guard case .filters(let imported)? = model.importEqFile(Data(autoEq.utf8)) else {
            return XCTFail("the file was not read as filters")
        }
        XCTAssertEqual(imported.filterCount, 10)
        XCTAssertEqual(imported.bandsUsed, EngineParameters.paramBandCount)
        XCTAssertEqual(imported.skippedLines, 0)
        XCTAssertLessThan(imported.rmsErrorDb, 0.5)
        XCTAssertEqual(model.parametric, imported.bands)
        XCTAssertEqual(model.parametric[0].type, 1, "the low shelf stays a shelf")
        XCTAssertLessThanOrEqual(model.preampDb, -6.4, "the reduction never takes headroom back")
        XCTAssertEqual(model.preampDb, try XCTUnwrap(imported.preampDb))

        model.undoSound()
        XCTAssertEqual(model.parametric, before, "one undo brings everything back")
        XCTAssertEqual(model.preampDb, 0)
    }

    func testFiltersThatFitAreKeptExactlyAndOutOfRangeValuesAreClamped() async {
        let client = FakeEngineClient()
        client.states = [status()]
        client.params = .flat
        let model = RoomcutViewModel(client: client, debounceNanoseconds: 1_000_000)
        await model.refreshNow()

        let text = "Preamp: -40 dB\nFilter 1: ON PK Fc 30000 Hz Gain 30 dB Q 20\nFilter 2: ON NO Fc 60 Hz Q 8\n"
        guard case .filters(let imported)? = model.importEqFile(Data(text.utf8)) else {
            return XCTFail("the file was not read as filters")
        }
        XCTAssertEqual(imported.bandsUsed, 2)
        XCTAssertEqual(imported.rmsErrorDb, 0)
        XCTAssertEqual(model.parametric[0], ParametricBand(enabled: true, type: 0, freqHz: 20000, gainDb: 24, q: 12))
        XCTAssertEqual(model.parametric[1], ParametricBand(enabled: true, type: 5, freqHz: 60, gainDb: 0, q: 8))
        XCTAssertFalse(model.parametric[2].enabled)
        XCTAssertEqual(model.preampDb, -24)
    }

    func testFilesThatCannotBeHonouredAreRefusedAndChangeNothing() async {
        let client = FakeEngineClient()
        client.states = [status()]
        client.params = .flat
        let model = RoomcutViewModel(client: client, debounceNanoseconds: 1_000_000)
        await model.refreshNow()
        let before = model.parametric
        for text in ["GraphicEQ: 20 -1.0; 21 -1.2\n",
                     "Channel: L\nFilter 1: ON PK Fc 100 Hz Gain 2 dB Q 1\n",
                     "Filter 1: ON AP Fc 900 Hz Q 0.707\n"] {
            model.errorBanner = nil
            XCTAssertNil(model.importEqFile(Data(text.utf8)), text)
            XCTAssertEqual(model.parametric, before, text)
            XCTAssertNotNil(model.errorBanner, text)
        }
    }
}
