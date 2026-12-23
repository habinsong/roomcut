//
// AppVolumes.swift — per-app volume: turning the driver's client list into the
// apps a listener would recognise, and what is remembered for each.
//
import AppKit
import Darwin

// One client of Roomcut Output, as the driver lists it.
public struct AudioAppClient: Equatable {
    public let pid: pid_t
    public let bundleID: String
    public let playing: Bool

    public init(pid: pid_t, bundleID: String, playing: Bool) {
        self.pid = pid
        self.bundleID = bundleID
        self.playing = playing
    }
}

// The app a client belongs to.
public struct AppIdentity: Equatable {
    public let key: String
    public let name: String
    public let pid: pid_t

    public init(key: String, name: String, pid: pid_t) {
        self.key = key
        self.name = name
        self.pid = pid
    }

    // A browser plays from a helper process: walk up to the app in the Dock that
    // started it. Services started by launchd have no such parent and keep
    // their own name.
    public static func of(_ client: AudioAppClient) -> AppIdentity {
        var pid = client.pid
        for _ in 0..<8 where pid > 1 {
            if let app = NSRunningApplication(processIdentifier: pid), app.activationPolicy == .regular,
               let name = app.localizedName {
                return AppIdentity(key: app.bundleIdentifier ?? client.bundleID, name: name, pid: pid)
            }
            pid = parent(of: pid)
        }
        let own = NSRunningApplication(processIdentifier: client.pid)?.localizedName
        let fallback = client.bundleID.split(separator: ".").last.map(String.init) ?? client.bundleID
        return AppIdentity(key: client.bundleID, name: own ?? fallback, pid: client.pid)
    }

    private static func parent(of pid: pid_t) -> pid_t {
        var info = kinfo_proc()
        var size = MemoryLayout<kinfo_proc>.stride
        var name: [Int32] = [CTL_KERN, KERN_PROC, KERN_PROC_PID, pid]
        guard sysctl(&name, u_int(name.count), &info, &size, nil, 0) == 0, size > 0 else { return 0 }
        return info.kp_eproc.e_ppid
    }
}

public struct AppVolumeEntry: Identifiable, Equatable {
    public let id: String          // the owning app
    public let name: String
    public let pid: pid_t
    public let bundleIDs: [String] // what the driver matches
    public var volume: Double      // 0..1, the slider
    public var muted: Bool
    public let playing: Bool

    // Apps that are playing now, and apps that have been turned down (so that
    // can be undone). Clients without a bundle ID cannot be remembered or
    // matched and are not offered.
    public static func list(clients: [AudioAppClient], volumes: [String: Double], muted: Set<String>,
                            excluding: Set<String>, identify: (AudioAppClient) -> AppIdentity) -> [AppVolumeEntry] {
        var order: [String] = []
        var groups: [String: (identity: AppIdentity, names: [String], bundles: Set<String>, playing: Bool)] = [:]
        for client in clients where !client.bundleID.isEmpty && !excluding.contains(client.bundleID) {
            let identity = identify(client)
            if excluding.contains(identity.key) { continue }
            if groups[identity.key] == nil {
                order.append(identity.key)
                groups[identity.key] = (identity, [], [], false)
            }
            // Apps can share the process that plays for them (WebKit's), and
            // with it one setting: name all of them.
            if groups[identity.key]?.names.contains(identity.name) == false {
                groups[identity.key]?.names.append(identity.name)
            }
            groups[identity.key]?.bundles.insert(client.bundleID)
            if client.playing { groups[identity.key]?.playing = true }
        }
        return order.compactMap { key -> AppVolumeEntry? in
            guard let group = groups[key] else { return nil }
            let bundles = group.bundles.sorted()
            let volume = bundles.compactMap { volumes[$0] }.first ?? 1
            let silenced = bundles.contains { muted.contains($0) }
            guard group.playing || volume < 1 || silenced else { return nil }
            return AppVolumeEntry(id: key, name: group.names.sorted().joined(separator: " · "), pid: group.identity.pid,
                                  bundleIDs: bundles, volume: volume, muted: silenced, playing: group.playing)
        }.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
    }
}

public enum AppVolumeSupport: Equatable {
    case unknown      // not read yet, or no Roomcut device
    case ready
    case oldDriver    // installed before per-app volume
}
