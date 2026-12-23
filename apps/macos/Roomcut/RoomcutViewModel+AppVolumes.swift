import Foundation

// Per-app volume. The driver does the mixing and forgets on a coreaudiod
// restart, so what was chosen is kept here and sent again when the device comes
// back.
extension RoomcutViewModel {
    public func refreshAppVolumes() async {
        do {
            let clients = try await client.audioApps()
            let entries = AppVolumeEntry.list(
                clients: clients, volumes: preferences.appVolumes, muted: preferences.mutedApps,
                excluding: [Bundle.main.bundleIdentifier ?? "com.roomcut.app"], identify: appIdentity)
            if appVolumeSupport != .ready { appVolumeSupport = .ready }
            if appVolumeEntries != entries { appVolumeEntries = entries }
        } catch {
            let support: AppVolumeSupport
            if case EngineClientError.transport(-4) = error { support = .oldDriver } else { support = .unknown }
            if appVolumeSupport != support { appVolumeSupport = support }
            if !appVolumeEntries.isEmpty { appVolumeEntries = [] }
        }
    }

    // While a list is on screen, apps come and go; cancelled with the view.
    public func followAppVolumes() async {
        while !Task.isCancelled {
            await refreshAppVolumes()
            try? await Task.sleep(nanoseconds: 1_500_000_000)
        }
    }

    public func setAppVolume(_ volume: Double, for entry: AppVolumeEntry) {
        let value = Self.clamp(volume, 0, 1)
        preferences.setAppVolume(value, muted: false, for: entry.bundleIDs)
        update(entry) { $0.volume = value; $0.muted = false }
        sendAppVolumes()
    }

    public func setAppMuted(_ muted: Bool, for entry: AppVolumeEntry) {
        preferences.setAppVolume(entry.volume, muted: muted, for: entry.bundleIDs)
        update(entry) { $0.muted = muted }
        sendAppVolumes()
    }

    private func update(_ entry: AppVolumeEntry, _ change: (inout AppVolumeEntry) -> Void) {
        guard let index = appVolumeEntries.firstIndex(where: { $0.id == entry.id }) else { return }
        change(&appVolumeEntries[index])
    }

    // What the driver is told: only what differs from full.
    var chosenAppVolumes: [String: Double] {
        var result = preferences.appVolumes.filter { $0.value < 1 }
        for bundle in preferences.mutedApps { result[bundle] = 0 }
        return result
    }

    // After a connection or a device change: nothing to say unless something was
    // turned down.
    func restoreAppVolumes() {
        if !chosenAppVolumes.isEmpty { sendAppVolumes() }
    }

    // One write at a time, always the latest: a dragged slider changes faster
    // than the audio server answers.
    func sendAppVolumes() {
        appVolumesDirty = true
        guard appVolumeWriter == nil else { return }
        appVolumeWriter = Task { [weak self] in
            while let self, self.appVolumesDirty {
                self.appVolumesDirty = false
                try? await self.client.setAppVolumes(self.chosenAppVolumes)
            }
            self?.appVolumeWriter = nil
        }
    }
}
