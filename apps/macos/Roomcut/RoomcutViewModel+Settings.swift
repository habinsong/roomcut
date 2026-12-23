import Foundation
import Combine
import CRoomcutClient
import RoomcutPresentationCore

// The settings a listener picks rather than tunes: which device plays, at what
// format, how loud, and how the app looks. These talk to CoreAudio and to the
// preferences store, not to the DSP chain.
extension RoomcutViewModel {
    public var selectedDeviceUID: String { status.outputDeviceUID }

    public func selectDevice(_ uid: String) {
        sendDeviceCommand(.output(uid))
    }

    // The engine runs a picked device before routing to it. One that would not
    // run stays in the menu, marked, and picking it again checks it again (a
    // display that was asleep may play now).
    public func outputDeviceLabel(_ device: OutputDeviceChoice) -> String {
        if status.checkingOutputUID == device.uid {
            return device.name + " — " + L("확인 중…", "Checking…", "確認中…", "Vérification…", "Wird geprüft…")
        }
        if status.unusableOutputUIDs.contains(device.uid) {
            return device.name + " — " + L("재생 불가", "Can’t play", "再生できません", "Lecture impossible", "Keine Wiedergabe")
        }
        return device.name
    }

    // Available (sampleRate, bitDepth) pairs for the current real device, and the
    // distinct rates / depths the pickers offer.
    public var availableSampleRates: [Double] {
        Array(Set(deviceFormatOptions.map { $0.sampleRate })).sorted()
    }
    public var availableBitDepths: [Int] {
        Array(Set(deviceFormatOptions.map { $0.bitDepth })).sorted()
    }

    // Change only the rate (keep the current depth) or only the depth (keep the
    // current rate). The engine polls the nominal rate and re-opens its output.
    public func selectSampleRate(_ sr: Double) {
        guard let fmt = audioFormat else { return }
        applyDeviceFormat(sampleRate: sr, bitDepth: fmt.bitDepth)
    }
    public func selectBitDepth(_ bits: Int) {
        guard let fmt = audioFormat else { return }
        applyDeviceFormat(sampleRate: fmt.sampleRate, bitDepth: bits)
    }

    private func applyDeviceFormat(sampleRate: Double, bitDepth: Int) {
        let uid = selectedDeviceUID
        guard !uid.isEmpty else { return }
        sendDeviceCommand(.format(uid: uid, sampleRate: sampleRate, bitDepth: bitDepth))
    }

    // UI edits are immediate; DeviceCommandWriter owns asynchronous hardware
    // completion. Readback cannot snap the slider back during a pending write.
    public func beginVolumeEdit() { poller.invalidateDevices(); isEditingVolume = true }
    public func endVolumeEdit() { poller.invalidateDevices(); isEditingVolume = false }

    public func setVolume(_ v: Double) {
        volume = min(Self.maxVolume, max(0.0, v))
        sendDeviceCommand(.volume(volume))
    }

    // Balance uses the same optimistic UI and serialized write/readback guard.
    public func beginBalanceEdit() { poller.invalidateDevices(); isEditingBalance = true }
    public func endBalanceEdit() { poller.invalidateDevices(); isEditingBalance = false }

    public func setBalance(_ pan: Double) {
        balance = min(1.0, max(-1.0, pan))
        sendDeviceCommand(.balance(balance))
    }

    func applyDeviceReadback(_ readback: DeviceControlReadback) {
        if audioFormat != readback.audioFormat { audioFormat = readback.audioFormat }
        if deviceFormatOptions != readback.formatOptions { deviceFormatOptions = readback.formatOptions }

        guard !isEditingVolume else { return }
        if let v = readback.volume {
            if !hasVolumeControl { hasVolumeControl = true }
            if abs(volume - v) > Self.volumeEpsilon { volume = v }
        } else if hasVolumeControl {
            hasVolumeControl = false
        }

        // Balance mirrors the device's per-channel volume — poll it back so an
        // external change (Audio MIDI Setup / System Settings) is reflected.
        guard !isEditingBalance else { return }
        if let p = readback.balance {
            if !hasBalanceControl { hasBalanceControl = true }
            if abs(balance - p) > Self.volumeEpsilon { balance = p }
        } else if hasBalanceControl {
            hasBalanceControl = false
        }
    }

    public func setNowPlayingTheme(_ theme: RoomcutNowPlayingTheme) { preferences.setTheme(theme) }
    public func setNowPlayingLayout(_ layout: RoomcutNowPlayingLayout) { preferences.setLayout(layout) }
    public func setAppearance(_ appearance: RoomcutAppearance) { preferences.setAppearance(appearance) }
    public func setThemeSync(_ on: Bool) { preferences.setThemeSync(on) }
    public func setLanguage(_ language: AppLanguage) { preferences.setLanguage(language) }
    public func setHotkeysEnabled(_ on: Bool) { preferences.setHotkeysEnabled(on) }

    public func setSuspendsSpaceInCalls(_ on: Bool) {
        preferences.setSuspendsSpaceInCalls(on)
        if !on {
            callHold = CallHold()
            applyCallState(false, now: Date())
        }
    }

    // One reading of the call detector. The engine is told while the call lasts,
    // for a little longer each time, so it recovers by itself if the app dies.
    public func observeCall(detected: Bool, now: Date = Date()) {
        guard suspendsSpaceInCalls else { return }
        applyCallState(callHold.update(detected: detected, now: now), now: now)
    }

    static let suspensionSeconds = 15
    static let suspensionRenewal: TimeInterval = 3

    private func applyCallState(_ active: Bool, now: Date) {
        if callActive != active { callActive = active }
        guard status.reachable, status.supportsSpatialSuspension else {
            spatialSuspensionSentAt = nil
            return
        }
        let seconds: Int
        if active {
            if let sent = spatialSuspensionSentAt, now.timeIntervalSince(sent) < Self.suspensionRenewal { return }
            seconds = Self.suspensionSeconds
            spatialSuspensionSentAt = now
        } else {
            guard spatialSuspensionSentAt != nil else { return }
            seconds = 0
            spatialSuspensionSentAt = nil
        }
        // In order: a renewal overtaken by the release would hold the effects off
        // until it ran out.
        spatialSuspensionSend = Task { [client, previous = spatialSuspensionSend] in
            await previous?.value
            try? await client.suspendSpatial(seconds: seconds)
        }
    }

    public func setUpdateCheckEnabled(_ on: Bool) {
        preferences.setUpdateCheckEnabled(on)
        if !on { availableUpdate = nil }
    }

    // Asks once a day while turned on; a check that could not be made is tried
    // again at the next call. `now` and `fetch` are there for tests.
    public func checkForUpdate(appVersion: String, force: Bool = false, now: Date = Date(),
                               fetch: ReleaseFetch = UpdateCheck.urlSessionFetch) async {
        guard updateCheckEnabled, let current = AppVersion(appVersion) else { return }
        // A launch always asks: what an earlier run found is not kept.
        if !force, let last = updateCheckedAt, now.timeIntervalSince(last) < UpdateCheck.interval, last <= now {
            return
        }
        guard let release = await UpdateCheck.latest(appVersion: appVersion, fetch: fetch),
              updateCheckEnabled else { return }
        updateCheckedAt = now
        availableUpdate = release.version > current ? release : nil
    }
    public func setHotkey(_ binding: HotkeyBinding?, for action: HotkeyAction) {
        preferences.setHotkey(binding, for: action)
    }
}
