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
    public let played: Bool       // has played since it connected
    public let perProcess: Bool   // the driver can set this process alone

    public init(pid: pid_t, bundleID: String, playing: Bool, played: Bool = false, perProcess: Bool = false) {
        self.pid = pid
        self.bundleID = bundleID
        self.playing = playing
        self.played = played
        self.perProcess = perProcess
    }
}

// The app a client belongs to.
public struct AppIdentity: Equatable {
    public let key: String
    public let name: String
    public let pid: pid_t
    public let staysListed: Bool   // still listed when it pauses

    public init(key: String, name: String, pid: pid_t, staysListed: Bool = false) {
        self.key = key
        self.name = name
        self.pid = pid
        self.staysListed = staysListed
    }

    // A browser plays from a helper process: walk up to the app in the Dock that
    // started it. A service started by launchd (WebKit's, which plays for
    // Safari and every web view) has no such parent, so ask which app it works
    // for.
    public static func of(_ client: AudioAppClient) -> AppIdentity {
        if client.bundleID == soundServer {
            return AppIdentity(key: soundServer,
                               name: L("시스템 효과음", "System Sounds", "システム効果音",
                                       "Effets sonores", "Systemtöne"),
                               pid: client.pid, staysListed: true)
        }
        var pid = client.pid
        for _ in 0..<8 where pid > 1 {
            if let app = NSRunningApplication(processIdentifier: pid), app.activationPolicy == .regular,
               let found = identity(of: app, for: client) { return found }
            pid = parent(of: pid)
        }
        if let owner = responsibleProcess?(client.pid), owner > 1, owner != client.pid,
           let app = NSRunningApplication(processIdentifier: owner), app.activationPolicy != .prohibited,
           let found = identity(of: app, for: client) { return found }
        let own = NSRunningApplication(processIdentifier: client.pid)
        let fallback = client.bundleID.isEmpty ? (path(of: client.pid) as NSString).lastPathComponent
            : client.bundleID.split(separator: ".").last.map(String.init) ?? client.bundleID
        return AppIdentity(key: key(for: client), name: own?.localizedName ?? fallback, pid: client.pid,
                           staysListed: own.map(keepsListed) ?? false)
    }

    // Plays the alerts and interface sounds of every app.
    private static let soundServer = "systemsoundserverd"

    private static func identity(of app: NSRunningApplication, for client: AudioAppClient) -> AppIdentity? {
        app.localizedName.map {
            AppIdentity(key: app.bundleIdentifier ?? key(for: client), name: $0, pid: app.processIdentifier,
                        staysListed: keepsListed(app))
        }
    }

    // A program with no bundle (a command-line player, a Java game) is
    // remembered by its file.
    private static func key(for client: AudioAppClient) -> String {
        client.bundleID.isEmpty ? "exec:" + path(of: client.pid) : client.bundleID
    }

    // An app the listener opened or installed: one in the Dock, or a menu bar
    // app in an Applications folder. Not the system's background services.
    private static func keepsListed(_ app: NSRunningApplication) -> Bool {
        if app.activationPolicy == .regular { return true }
        guard let path = app.bundleURL?.path else { return false }
        return ["/Applications/", NSHomeDirectory() + "/Applications/"].contains { path.hasPrefix($0) }
    }

    private static func path(of pid: pid_t) -> String {
        var buffer = [CChar](repeating: 0, count: 4 * Int(MAXPATHLEN))
        guard proc_pidpath(pid, &buffer, UInt32(buffer.count)) > 0 else { return String(pid) }
        return String(cString: buffer)
    }

    // The system's own record of the app a process works for. It is in no public
    // header, so it is looked up at run time; without it a service keeps its own
    // name.
    private static let responsibleProcess: (@convention(c) (pid_t) -> pid_t)? =
        dlsym(UnsafeMutableRawPointer(bitPattern: -2), "responsibility_get_pid_responsible_for_pid")
            .map { unsafeBitCast($0, to: (@convention(c) (pid_t) -> pid_t).self) }

    private static func parent(of pid: pid_t) -> pid_t {
        var info = kinfo_proc()
        var size = MemoryLayout<kinfo_proc>.stride
        var name: [Int32] = [CTL_KERN, KERN_PROC, KERN_PROC_PID, pid]
        guard sysctl(&name, u_int(name.count), &info, &size, nil, 0) == 0, size > 0 else { return 0 }
        return info.kp_eproc.e_ppid
    }
}

public struct AppVolumeEntry: Identifiable, Equatable {
    public struct Process: Equatable {
        public let pid: pid_t
        public let bundleID: String
    }

    public let id: String             // the owning app
    public let name: String
    public let pid: pid_t
    public let bundleIDs: [String]    // the bundle IDs it plays under
    public let processes: [Process]   // and those of them that can be set alone
    public var volume: Double         // 0..1, the slider
    public var muted: Bool
    public let playing: Bool

    // A bundle ID that is this app's alone: its own, or a helper named under it.
    // WebKit's is every web view's, whoever opened it.
    static func owns(_ app: String, _ bundle: String) -> Bool { bundle == app || bundle.hasPrefix(app + ".") }

    // What a choice is saved under. The app's own bundle IDs as well, so the
    // driver matches a new helper before the list has been read again.
    var savedKeys: [String] { [id] + bundleIDs.filter { $0 != id && Self.owns(id, $0) } }

    // Apps that are playing, apps the listener opened that have played and are
    // still connected, and apps that have been turned down (so that can be
    // undone). A client without a bundle ID can only be set by its process.
    public static func list(clients: [AudioAppClient], volumes: [String: Double], muted: Set<String>,
                            excluding: Set<String>, identify: (AudioAppClient) -> AppIdentity) -> [AppVolumeEntry] {
        struct Group {
            var identity: AppIdentity
            var names: [String] = []
            var bundles: Set<String> = []
            var processes: [Process] = []
            var playing = false
            var played = false
        }
        var groups: [String: Group] = [:]
        for client in clients
        where (client.perProcess || !client.bundleID.isEmpty) && !excluding.contains(client.bundleID) {
            let identity = identify(client)
            if excluding.contains(identity.key) { continue }
            // An older driver knows bundle IDs only: apps that share one then
            // share a row and its setting.
            let key = client.perProcess || owns(identity.key, client.bundleID) ? identity.key : client.bundleID
            var group = groups[key] ?? Group(identity: identity)
            if !group.names.contains(identity.name) { group.names.append(identity.name) }
            group.bundles.insert(client.bundleID)
            let process = Process(pid: client.pid, bundleID: client.bundleID)
            if client.perProcess && !group.processes.contains(process) { group.processes.append(process) }
            if client.playing { group.playing = true }
            if client.played { group.played = true }
            groups[key] = group
        }
        return groups.compactMap { key, group -> AppVolumeEntry? in
            let saved = [key] + group.bundles.sorted().filter { $0 != key && owns(key, $0) }
            let volume = saved.compactMap { volumes[$0] }.first ?? 1
            let silenced = saved.contains { muted.contains($0) }
            guard group.playing || group.played && group.identity.staysListed || volume < 1 || silenced else {
                return nil
            }
            return AppVolumeEntry(id: key, name: group.names.sorted().joined(separator: " · "), pid: group.identity.pid,
                                  bundleIDs: group.bundles.sorted(),
                                  processes: group.processes.sorted { $0.pid < $1.pid },
                                  volume: volume, muted: silenced, playing: group.playing)
        }.sorted {
            let order = $0.name.localizedCaseInsensitiveCompare($1.name)
            return order == .orderedSame ? $0.id < $1.id : order == .orderedAscending
        }
    }
}

public enum AppVolumeSupport: Equatable {
    case unknown      // not read yet, or no Roomcut device
    case ready
    case oldDriver    // installed before per-app volume
}
