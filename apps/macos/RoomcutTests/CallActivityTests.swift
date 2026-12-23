import XCTest
@testable import RoomcutCore

// Call detection and what the app does with it: only capture-and-playback
// counts, the verdict is held steady, and the engine gets a renewed lease.
@MainActor
final class CallActivityTests: XCTestCase {
    private func process(_ pid: pid_t, input: Bool = true, output: Bool = true,
                         stream: Bool = true) -> AudioProcessState {
        AudioProcessState(pid: pid, runningInput: input, runningOutput: output, hasInputStream: stream)
    }

    func testOnlyCapturingAndPlayingTogetherIsACall() {
        XCTAssertTrue(CallDetector.isCall([process(7)], ownPID: 1))
        XCTAssertFalse(CallDetector.isCall([process(7, output: false)], ownPID: 1), "dictation and recorders")
        XCTAssertFalse(CallDetector.isCall([process(7, input: false)], ownPID: 1), "players")
        XCTAssertFalse(CallDetector.isCall([process(7, stream: false)], ownPID: 1), "an echo reference")
        XCTAssertFalse(CallDetector.isCall([process(7)], ownPID: 7), "the app's own measurement")
        XCTAssertFalse(CallDetector.isCall([process(7, output: false), process(8, input: false)], ownPID: 1),
                       "not across two processes")
    }

    func testTheVerdictIsHeldSteady() {
        var hold = CallHold()
        let start = Date(timeIntervalSince1970: 1_000)
        func at(_ seconds: TimeInterval, _ detected: Bool) -> Bool {
            hold.update(detected: detected, now: start.addingTimeInterval(seconds))
        }
        XCTAssertFalse(at(0, true), "a moment of capture is not a call")
        XCTAssertFalse(at(0.5, false))
        XCTAssertFalse(at(0.8, true), "the count starts over")
        XCTAssertTrue(at(1.8, true))
        XCTAssertTrue(at(10, false))
        XCTAssertTrue(at(12, false), "a short gap is the same call")
        XCTAssertTrue(at(12.5, true))
        XCTAssertTrue(at(13, false))
        XCTAssertFalse(at(16, false))
    }

    private func model(_ client: FakeEngineClient, supported: Bool = true, _ test: String = #function) async
        -> RoomcutViewModel {
        var status = EngineStatus()
        status.reachable = true
        status.state = EngineStatus.running
        status.capabilities = EngineStatus.spatialParamsCapability
            | (supported ? EngineStatus.spatialSuspensionCapability : 0)
        client.states = [status]
        let model = RoomcutViewModel(client: client, defaults: makeTestDefaults(test).defaults)
        await model.refreshNow()
        return model
    }

    private func waitFor(_ condition: () -> Bool) async throws {
        for _ in 0..<200 where !condition() { try await Task.sleep(nanoseconds: 5_000_000) }
    }

    func testTheSuspensionIsRenewedDuringACallAndEndedAfterIt() async throws {
        let client = FakeEngineClient()
        let model = await model(client)
        let start = Date(timeIntervalSince1970: 1_000)
        func observe(_ seconds: TimeInterval, _ detected: Bool) {
            model.observeCall(detected: detected, now: start.addingTimeInterval(seconds))
        }
        XCTAssertTrue(model.suspendsSpaceInCalls, "on until switched off")
        model.setSuspendsSpaceInCalls(false)
        observe(0, true)
        observe(2, true)
        XCTAssertFalse(model.callActive, "nothing while switched off")

        model.setSuspendsSpaceInCalls(true)
        for second in 0...8 { observe(Double(second), true) }
        XCTAssertTrue(model.callActive)
        try await waitFor { client.suspensions.count >= 3 }
        XCTAssertEqual(client.suspensions, [15, 15, 15], "at 1 s, then every 3 s")

        for second in 9...12 { observe(Double(second), false) }
        XCTAssertFalse(model.callActive)
        try await waitFor { client.suspensions.last == 0 }
        XCTAssertEqual(client.suspensions, [15, 15, 15, 15, 0], "renewed through the grace period, then ended")
        observe(13, false)
        XCTAssertEqual(client.suspensions.count, 5, "ended once")
    }

    func testTurningItOffDuringACallEndsTheSuspension() async throws {
        let client = FakeEngineClient()
        let model = await model(client)
        model.setSuspendsSpaceInCalls(true)
        let start = Date(timeIntervalSince1970: 1_000)
        model.observeCall(detected: true, now: start)
        model.observeCall(detected: true, now: start.addingTimeInterval(1))
        model.setSuspendsSpaceInCalls(false)
        try await waitFor { client.suspensions.count >= 2 }
        XCTAssertEqual(client.suspensions, [15, 0])
        XCTAssertFalse(model.callActive)
    }

    func testAnOlderEngineIsNotAsked() async {
        let client = FakeEngineClient()
        let model = await model(client, supported: false)
        model.setSuspendsSpaceInCalls(true)
        let start = Date(timeIntervalSince1970: 1_000)
        model.observeCall(detected: true, now: start)
        model.observeCall(detected: true, now: start.addingTimeInterval(1))
        await Task.yield()
        XCTAssertTrue(client.suspensions.isEmpty)
    }

    // The real reading, on whatever this machine is doing: it must not fail.
    func testReadingTheSystemsProcessesWorks() {
        _ = CallDetector.currentProcesses()
    }
}
