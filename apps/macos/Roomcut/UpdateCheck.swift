//
// UpdateCheck.swift — whether a newer release is on GitHub. Off unless turned
// on; then once a day, one unauthenticated request for the latest release that
// sends nothing but the app's version. Nothing is downloaded or installed: the
// listener gets the release page.
//
// GitHub's REST API, "Get the latest release" (drafts and pre-releases are
// never "latest"); the API rejects requests without a User-Agent.
//
import Foundation

public struct AppVersion: Comparable, CustomStringConvertible {
    public let parts: [Int]

    // "1.1.3" or "v1.1.3"; nil for anything else.
    public init?(_ text: String) {
        var text = Substring(text)
        if text.hasPrefix("v") || text.hasPrefix("V") { text = text.dropFirst() }
        let fields = text.split(separator: ".", omittingEmptySubsequences: false)
        let numbers = fields.compactMap { Int($0) }
        guard !numbers.isEmpty, numbers.count == fields.count, numbers.allSatisfy({ $0 >= 0 }) else { return nil }
        parts = numbers
    }

    public static func < (a: AppVersion, b: AppVersion) -> Bool {
        for index in 0..<max(a.parts.count, b.parts.count) {
            let left = index < a.parts.count ? a.parts[index] : 0
            let right = index < b.parts.count ? b.parts[index] : 0
            if left != right { return left < right }
        }
        return false
    }

    public static func == (a: AppVersion, b: AppVersion) -> Bool { !(a < b) && !(b < a) }

    public var description: String { parts.map(String.init).joined(separator: ".") }
}

public struct ReleaseInfo: Equatable {
    public let version: AppVersion
    public let page: URL

    static let pagePrefix = "https://github.com/habinsong/roomcut/releases/"

    // The fields of the API reply this uses. Only a page of this project's
    // releases is ever offered to open.
    public static func parse(_ data: Data) -> ReleaseInfo? {
        struct Reply: Decodable { let tag_name: String; let html_url: String }
        guard let reply = try? JSONDecoder().decode(Reply.self, from: data),
              let version = AppVersion(reply.tag_name),
              reply.html_url.hasPrefix(pagePrefix), let page = URL(string: reply.html_url) else { return nil }
        return ReleaseInfo(version: version, page: page)
    }
}

public typealias ReleaseFetch = @Sendable (URLRequest) async throws -> (Data, URLResponse)

public enum UpdateCheck {
    public static let interval: TimeInterval = 24 * 60 * 60

    // nil outside a packaged app, where there is nothing to compare against.
    public static var runningVersion: String? {
        Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String
    }

    public static func request(appVersion: String) -> URLRequest {
        var request = URLRequest(url: URL(string: "https://api.github.com/repos/habinsong/roomcut/releases/latest")!,
                                 cachePolicy: .reloadIgnoringLocalCacheData, timeoutInterval: 15)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        request.setValue("2026-03-10", forHTTPHeaderField: "X-GitHub-Api-Version")
        request.setValue("Roomcut/\(appVersion)", forHTTPHeaderField: "User-Agent")
        return request
    }

    // The latest release, or nil when it could not be asked or understood.
    public static func latest(appVersion: String, fetch: ReleaseFetch) async -> ReleaseInfo? {
        guard let (data, response) = try? await fetch(request(appVersion: appVersion)),
              (response as? HTTPURLResponse)?.statusCode == 200 else { return nil }
        return ReleaseInfo.parse(data)
    }

    // No cookies and nothing kept: each check stands alone.
    public static let urlSessionFetch: ReleaseFetch = { request in
        try await URLSession(configuration: .ephemeral).data(for: request)
    }
}
