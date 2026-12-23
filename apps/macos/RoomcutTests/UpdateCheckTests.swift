import XCTest
@testable import RoomcutCore

// The release check: version order, what is accepted from the reply, and
// when a request is made at all. No network: the fetch is a stand-in.
@MainActor
final class UpdateCheckTests: XCTestCase {
    private final class Server: @unchecked Sendable {
        var requests: [URLRequest] = []
        var status = 200
        var tag = "v1.2.0"

        var fetch: ReleaseFetch {
            { [self] request in
                requests.append(request)
                let page = "https://github.com/habinsong/roomcut/releases/tag/\(tag)"
                let body = Data(#"{"tag_name":"\#(tag)","html_url":"\#(page)","draft":false}"#.utf8)
                let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!
                return (body, response)
            }
        }
    }

    func testVersionsCompareByNumberNotByText() {
        XCTAssertLessThan(AppVersion("1.1.9")!, AppVersion("v1.1.10")!)
        XCTAssertLessThan(AppVersion("1.1")!, AppVersion("1.1.1")!)
        XCTAssertEqual(AppVersion("1.1")!, AppVersion("1.1.0")!)
        for text in ["", "v", "1.x", "1..2", "1.2-beta"] { XCTAssertNil(AppVersion(text), text) }
    }

    func testOnlyThisProjectsReleasePageIsAccepted() {
        let reply = { (page: String) in Data(#"{"tag_name":"v9.0.0","html_url":"\#(page)"}"#.utf8) }
        XCTAssertNotNil(ReleaseInfo.parse(reply("https://github.com/habinsong/roomcut/releases/tag/v9.0.0")))
        XCTAssertNil(ReleaseInfo.parse(reply("https://example.com/roomcut.pkg")))
        XCTAssertNil(ReleaseInfo.parse(Data("rate limited".utf8)))
    }

    func testTheRequestCarriesTheAppVersionAndNothingPersonal() {
        let request = UpdateCheck.request(appVersion: "1.1.3")
        XCTAssertEqual(request.url?.absoluteString, "https://api.github.com/repos/habinsong/roomcut/releases/latest")
        XCTAssertEqual(request.value(forHTTPHeaderField: "User-Agent"), "Roomcut/1.1.3")
        XCTAssertEqual(request.allHTTPHeaderFields?.keys.sorted(), ["Accept", "User-Agent", "X-GitHub-Api-Version"])
    }

    func testOnByDefaultOnceADayAndNothingWhenOff() async {
        let server = Server()
        let model = RoomcutViewModel(client: FakeEngineClient(), defaults: makeTestDefaults(#function).defaults)
        let start = Date(timeIntervalSince1970: 2_000_000)
        XCTAssertTrue(model.updateCheckEnabled, "on until switched off")
        model.setUpdateCheckEnabled(false)
        await model.checkForUpdate(appVersion: "1.1.3", force: true, now: start, fetch: server.fetch)
        XCTAssertTrue(server.requests.isEmpty, "nothing is asked while off")

        model.setUpdateCheckEnabled(true)
        server.status = 403
        await model.checkForUpdate(appVersion: "1.1.3", now: start, fetch: server.fetch)
        XCTAssertNil(model.availableUpdate)
        server.status = 200
        await model.checkForUpdate(appVersion: "1.1.3", now: start.addingTimeInterval(60), fetch: server.fetch)
        XCTAssertEqual(model.availableUpdate?.version, AppVersion("1.2.0"), "a failed check is retried")
        XCTAssertEqual(server.requests.count, 2)

        await model.checkForUpdate(appVersion: "1.1.3", now: start.addingTimeInterval(3600), fetch: server.fetch)
        XCTAssertEqual(server.requests.count, 2, "not again the same day")
        server.tag = "v1.1.3"
        await model.checkForUpdate(appVersion: "1.1.3", now: start.addingTimeInterval(90_000), fetch: server.fetch)
        XCTAssertEqual(server.requests.count, 3)
        XCTAssertNil(model.availableUpdate, "the running version is not an update")

        server.tag = "v1.2.0"
        await model.checkForUpdate(appVersion: "1.1.3", force: true, now: start, fetch: server.fetch)
        model.setUpdateCheckEnabled(false)
        XCTAssertNil(model.availableUpdate, "turning it off withdraws the notice")
    }
}
