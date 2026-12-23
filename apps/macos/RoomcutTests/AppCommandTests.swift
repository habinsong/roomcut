import XCTest
@testable import RoomcutCore

// Global shortcuts and roomcut:// URLs: what parses, what each command does, and
// which combinations are kept.
@MainActor
final class AppCommandTests: XCTestCase {
    private func command(_ text: String) -> AppCommand? {
        URL(string: text).flatMap(AppCommand.init(url:))
    }

    func testURLsAreReadAsWritten() {
        XCTAssertEqual(command("roomcut://bypass/toggle"), .bypass(.toggle))
        XCTAssertEqual(command("roomcut://bypass/on"), .bypass(.on))
        XCTAssertEqual(command("ROOMCUT://Bypass/off"), .bypass(.off))
        XCTAssertEqual(command("roomcut://preset/next"), .nextPreset)
        XCTAssertEqual(command("roomcut://preset/previous"), .previousPreset)
        XCTAssertEqual(command("roomcut://preset?name=Bass%20Boost"), .preset(named: "Bass Boost"))
        XCTAssertEqual(command("roomcut://output/next"), .nextOutput)
        XCTAssertEqual(command("roomcut://output?name=DAC"), .output(named: "DAC"))
        for rejected in ["http://bypass/toggle", "roomcut://bypass", "roomcut://bypass/maybe",
                         "roomcut://preset", "roomcut://preset?name=", "roomcut://volume/100",
                         "roomcut://preset/next?name=x", "roomcut://output/previous"] {
            XCTAssertNil(command(rejected), rejected)
        }
    }

    private func model(_ client: FakeEngineClient, _ test: String = #function) async -> RoomcutViewModel {
        var status = EngineStatus()
        status.reachable = true
        status.state = EngineStatus.running
        status.presetId = "flat"
        status.capabilities = EngineStatus.spatialParamsCapability | EngineStatus.parametricCapability
        client.states = [status]
        client.params = .flat
        let model = RoomcutViewModel(client: client, debounceNanoseconds: 1_000_000,
                                     defaults: makeTestDefaults(test).defaults)
        await model.refreshNow()
        return model
    }

    private func waitFor(_ condition: () -> Bool) async throws {
        for _ in 0..<200 where !condition() { try await Task.sleep(nanoseconds: 5_000_000) }
    }

    func testBypassCommandsWriteTheBypass() async throws {
        let client = FakeEngineClient()
        let model = await model(client)
        XCTAssertNotNil(model.perform(.bypass(.on)))
        try await waitFor { client.bypassValues == [true] }
        XCTAssertEqual(client.bypassValues, [true])
    }

    func testPresetStepsStayInTheCurrentFolderAndWrapAround() async {
        let client = FakeEngineClient()
        let model = await model(client)
        let signature = PresetLibrary.all.filter { $0.folder == "Signature" }
        XCTAssertGreaterThan(signature.count, 2)
        XCTAssertEqual(model.perform(.nextPreset), signature[0].name, "with nothing chosen, start at the first")
        XCTAssertEqual(model.perform(.nextPreset), signature[1].name)
        XCTAssertEqual(model.perform(.previousPreset), signature[0].name)
        XCTAssertEqual(model.perform(.previousPreset), signature[signature.count - 1].name, "wraps around")

        let headphones = PresetLibrary.all.filter { $0.folder == "Headphones" }
        model.applySavedPreset(headphones[0])
        XCTAssertEqual(model.perform(.nextPreset), headphones[1].name, "the folder the current one is in")

        model.saveCurrentAsPreset(name: "Mine A")
        model.saveCurrentAsPreset(name: "Mine B")
        XCTAssertEqual(model.perform(.nextPreset), "Mine A", "the user's own presets are their own ring")
        XCTAssertEqual(model.perform(.preset(named: "mine b")), "Mine B")
        XCTAssertEqual(model.perform(.preset(named: headphones[0].name.uppercased())), headphones[0].name)
        XCTAssertNil(model.perform(.preset(named: "no such preset")))
    }

    func testOutputCommandsSkipDevicesThatCannotPlay() async throws {
        let client = FakeEngineClient()
        client.devices = [OutputDeviceChoice(uid: "a", name: "Speakers"),
                          OutputDeviceChoice(uid: "b", name: "Sink"),
                          OutputDeviceChoice(uid: "c", name: "DAC")]
        let model = await model(client)
        model.outputDevices = client.devices
        model.status.outputDeviceUID = "a"
        model.status.unusableOutputUIDs = ["b"]
        XCTAssertEqual(model.perform(.nextOutput), "DAC")
        try await waitFor { client.setDeviceUIDs == ["c"] }
        XCTAssertEqual(client.setDeviceUIDs, ["c"])
        XCTAssertEqual(model.perform(.output(named: "speakers")), "Speakers")
        XCTAssertNil(model.perform(.output(named: "Headphones")))
    }

    func testNothingHappensWhileTheEngineIsUnreachable() {
        let model = RoomcutViewModel(client: FakeEngineClient(), defaults: makeTestDefaults(#function).defaults)
        XCTAssertNil(model.perform(.bypass(.toggle)))
        XCTAssertNil(model.perform(.nextPreset))
    }

    func testShortcutsNeedCommandOrControlAndOneActionEach() {
        let (suite, defaults) = makeTestDefaults(#function)
        let model = RoomcutViewModel(client: FakeEngineClient(), defaults: defaults)
        XCTAssertTrue(model.hotkeysEnabled, "on until switched off")
        XCTAssertEqual(model.hotkeys, HotkeyBinding.defaults)

        model.setHotkey(HotkeyBinding(keyCode: 0, modifiers: [.option, .shift], keyName: "A"), for: .bypass)
        XCTAssertEqual(model.hotkeys[.bypass], HotkeyBinding.defaults[.bypass], "Option and Shift only is refused")

        let taken = HotkeyBinding.defaults[.nextPreset]!
        model.setHotkey(taken, for: .bypass)
        XCTAssertEqual(model.hotkeys[.bypass], taken)
        XCTAssertNil(model.hotkeys[.nextPreset], "the combination moves, it is not shared")
        XCTAssertEqual(taken.display, "⌃⌥⌘]")

        model.setHotkey(nil, for: .nextOutput)
        model.setHotkeysEnabled(false)
        let again = RoomcutViewModel(client: FakeEngineClient(), defaults: UserDefaults(suiteName: suite)!)
        XCTAssertFalse(again.hotkeysEnabled, "switched off stays off")
        XCTAssertEqual(again.hotkeys[.bypass], taken)
        XCTAssertNil(again.hotkeys[.nextOutput], "a cleared shortcut stays cleared")
    }
}
