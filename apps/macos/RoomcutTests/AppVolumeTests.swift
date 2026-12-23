import XCTest
@testable import RoomcutCore

// Per-app volume in the app: which clients become which row, what is kept and
// what the driver is told.
@MainActor
final class AppVolumeTests: XCTestCase {
    private func client(_ pid: pid_t, _ bundle: String, playing: Bool = true) -> AudioAppClient {
        AudioAppClient(pid: pid, bundleID: bundle, playing: playing)
    }

    // Helpers belong to the app whose name their bundle ID starts with.
    private func identify(_ client: AudioAppClient) -> AppIdentity {
        let owner = client.bundleID.hasPrefix("com.example.browser") ? "com.example.browser" : client.bundleID
        return AppIdentity(key: owner, name: owner.split(separator: ".").last!.capitalized, pid: client.pid)
    }

    func testClientsAreGroupedByAppAndIdleOnesLeftOut() {
        let list = AppVolumeEntry.list(
            clients: [client(10, "com.example.browser.helper", playing: false),
                      client(11, "com.example.browser.helper.audio"),
                      client(12, "com.example.music"),
                      client(13, "com.example.idle", playing: false),
                      client(14, "com.example.turneddown", playing: false),
                      client(15, ""),
                      client(16, "com.roomcut.app")],
            volumes: ["com.example.turneddown": 0.3], muted: [], excluding: ["com.roomcut.app"],
            identify: identify)
        XCTAssertEqual(list.map(\.name), ["Browser", "Music", "Turneddown"])
        XCTAssertEqual(list[0].bundleIDs, ["com.example.browser.helper", "com.example.browser.helper.audio"])
        XCTAssertTrue(list[0].playing)
        XCTAssertEqual(list[0].volume, 1)
        XCTAssertFalse(list[2].playing, "turned down stays listed so it can be turned back up")
        XCTAssertEqual(list[2].volume, 0.3)
    }

    func testAppsSharingOnePlayingProcessShareARowThatNamesBoth() {
        let shared = "com.apple.WebKit.GPU"
        let list = AppVolumeEntry.list(
            clients: [client(20, shared), client(21, shared)], volumes: [:], muted: [], excluding: [],
            identify: { AppIdentity(key: $0.bundleID, name: $0.pid == 20 ? "Safari Media" : "Lumen Media", pid: $0.pid) })
        XCTAssertEqual(list.map(\.name), ["Lumen Media · Safari Media"])
        XCTAssertEqual(list[0].bundleIDs, [shared])
    }

    private func model(_ fake: FakeEngineClient, suite: String? = nil, _ test: String = #function)
        -> (RoomcutViewModel, String) {
        let made = suite.map { (suite: $0, defaults: UserDefaults(suiteName: $0)!) } ?? makeTestDefaults(test)
        let model = RoomcutViewModel(client: fake, defaults: made.defaults)
        model.appIdentity = identify
        return (model, made.suite)
    }

    private func waitFor(_ condition: () -> Bool) async throws {
        for _ in 0..<200 where !condition() { try await Task.sleep(nanoseconds: 5_000_000) }
    }

    func testChangesAreSentKeptAndSentAgain() async throws {
        let fake = FakeEngineClient()
        fake.audioAppClients = [client(10, "com.example.browser.helper"), client(12, "com.example.music")]
        let (first, suite) = model(fake)
        await first.refreshAppVolumes()
        XCTAssertEqual(first.appVolumeSupport, .ready)
        let browser = first.appVolumeEntries[0], music = first.appVolumeEntries[1]

        first.setAppVolume(0.5, for: music)
        first.setAppMuted(true, for: browser)
        XCTAssertEqual(first.appVolumeEntries[1].volume, 0.5)
        XCTAssertTrue(first.appVolumeEntries[0].muted)
        try await waitFor { fake.appVolumeWrites.last?.count == 3 }
        let kept = ["com.example.browser": 0, "com.example.browser.helper": 0, "com.example.music": 0.5]
        XCTAssertEqual(fake.appVolumeWrites.last, kept)

        // A later run remembers, and tells a fresh audio server.
        let again = FakeEngineClient()
        again.audioAppClients = fake.audioAppClients
        let (second, _) = model(again, suite: suite)
        second.deviceListDidChange()
        try await waitFor { !again.appVolumeWrites.isEmpty }
        XCTAssertEqual(again.appVolumeWrites.last, kept)
        await second.refreshAppVolumes()
        XCTAssertTrue(second.appVolumeEntries[0].muted)

        second.setAppMuted(false, for: second.appVolumeEntries[0])
        second.setAppVolume(1, for: second.appVolumeEntries[1])
        try await waitFor { again.appVolumeWrites.last == [:] }
        XCTAssertEqual(again.appVolumeWrites.last, [:], "back to full: nothing left to hold")
    }

    // Safari and another app play through processes with WebKit's bundle ID.
    private func webKit(_ client: AudioAppClient) -> AppIdentity {
        let safari = client.pid % 2 == 0
        return AppIdentity(key: safari ? "com.apple.Safari" : "com.example.reader",
                           name: safari ? "Safari" : "Reader", pid: client.pid, staysListed: true)
    }

    private func webProcess(_ pid: pid_t, perProcess: Bool = true) -> AudioAppClient {
        AudioAppClient(pid: pid, bundleID: "com.apple.WebKit.GPU", playing: false, played: true,
                       perProcess: perProcess)
    }

    func testAppsSharingABundleIDAreSetOneProcessAtATime() async throws {
        let fake = FakeEngineClient()
        fake.audioAppClients = [webProcess(30), webProcess(31)]
        let (model, _) = model(fake)
        model.appIdentity = webKit
        await model.refreshAppVolumes()
        XCTAssertEqual(model.appVolumeEntries.map(\.name), ["Reader", "Safari"], "opened and has played: stays listed")

        model.setAppVolume(0.5, for: model.appVolumeEntries[1])
        try await waitFor { !fake.appVolumeWrites.isEmpty }
        XCTAssertEqual(fake.appVolumeWrites.last, ["com.apple.Safari": 0.5, "pid:30": 0.5])

        // Safari is relaunched: the status poll finds its new process by itself.
        fake.audioAppClients = [webProcess(31), webProcess(32)]
        let moved = ["com.apple.Safari": 0.5, "pid:32": 0.5]
        await model.refreshNow()
        try await waitFor { fake.appVolumeWrites.last == moved }
        XCTAssertEqual(fake.appVolumeWrites.last, moved)
    }

    func testAConnectedAppThatNeverPlayedIsNotListed() {
        let silent = AudioAppClient(pid: 30, bundleID: "com.apple.WebKit.GPU", playing: false, perProcess: true)
        XCTAssertTrue(AppVolumeEntry.list(clients: [silent], volumes: [:], muted: [], excluding: [],
                                          identify: webKit).isEmpty)
    }

    func testAnOlderDriverKeepsAppsSharingABundleIDOnOneRow() {
        let list = AppVolumeEntry.list(clients: [webProcess(30, perProcess: false), webProcess(31, perProcess: false)],
                                       volumes: [:], muted: [], excluding: [], identify: webKit)
        XCTAssertEqual(list.map(\.name), ["Reader · Safari"])
        XCTAssertEqual(list[0].savedKeys, ["com.apple.WebKit.GPU"])
        XCTAssertTrue(list[0].processes.isEmpty)
    }

    func testAHelperNamedUnderItsAppNeedsNoProcessEntry() async throws {
        let fake = FakeEngineClient()
        fake.audioAppClients = [AudioAppClient(pid: 40, bundleID: "com.example.browser.helper", playing: true,
                                               perProcess: true)]
        let (model, _) = model(fake)
        await model.refreshAppVolumes()
        model.setAppVolume(0.25, for: model.appVolumeEntries[0])
        try await waitFor { !fake.appVolumeWrites.isEmpty }
        XCTAssertEqual(fake.appVolumeWrites.last, ["com.example.browser": 0.25, "com.example.browser.helper": 0.25])
    }

    func testAnOlderDriverIsReportedAsSuch() async {
        let fake = FakeEngineClient()
        fake.audioAppsError = EngineClientError.transport(-4)
        let (model, _) = model(fake)
        await model.refreshAppVolumes()
        XCTAssertEqual(model.appVolumeSupport, .oldDriver)
        XCTAssertTrue(model.appVolumeEntries.isEmpty)
        fake.audioAppsError = EngineClientError.transport(-1)
        await model.refreshAppVolumes()
        XCTAssertEqual(model.appVolumeSupport, .unknown)
    }

    func testAProgramWithoutABundleIDIsSetByItsProcess() async throws {
        let fake = FakeEngineClient()
        fake.audioAppClients = [AudioAppClient(pid: 50, bundleID: "", playing: true, perProcess: true)]
        let (model, _) = model(fake)
        model.appIdentity = { AppIdentity(key: "exec:/opt/player", name: "player", pid: $0.pid) }
        await model.refreshAppVolumes()
        XCTAssertEqual(model.appVolumeEntries.map(\.name), ["player"])
        model.setAppVolume(0.5, for: model.appVolumeEntries[0])
        try await waitFor { !fake.appVolumeWrites.isEmpty }
        XCTAssertEqual(fake.appVolumeWrites.last, ["exec:/opt/player": 0.5, "pid:50": 0.5])
    }

    func testTheSoundServerIsListedAsSystemSoundsAndStays() {
        let identity = AppIdentity.of(client(60, "systemsoundserverd"))
        XCTAssertEqual(identity.key, "systemsoundserverd")
        XCTAssertNotEqual(identity.name, "systemsoundserverd")
        XCTAssertTrue(identity.staysListed)
    }

    // The real resolver, on this test process: it must answer with something.
    func testAProcessResolvesToAName() {
        let identity = AppIdentity.of(client(ProcessInfo.processInfo.processIdentifier, "com.example.tool"))
        XCTAssertFalse(identity.name.isEmpty)
        XCTAssertFalse(identity.key.isEmpty)
        let bare = AppIdentity.of(client(ProcessInfo.processInfo.processIdentifier, ""))
        XCTAssertFalse(bare.name.isEmpty)
        XCTAssertFalse(bare.key.isEmpty)
    }
}
