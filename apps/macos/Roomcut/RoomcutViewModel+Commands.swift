import Foundation
import CRoomcutClient
import RoomcutPresentationCore

// What a shortcut or a URL does. Each returns the words to show in the menu bar
// afterwards, or nil when nothing was done.
extension RoomcutViewModel {
    @discardableResult
    public func perform(_ command: AppCommand) -> String? {
        guard status.reachable else { return nil }
        switch command {
        case .bypass(let toggle):
            let bypass: Bool
            switch toggle {
            case .toggle: bypass = !status.manualBypass
            case .on: bypass = true
            case .off: bypass = false
            }
            setBypass(bypass)
            return bypass ? L("처리 끔", "Processing off", "処理オフ", "Traitement désactivé", "Verarbeitung aus")
                          : L("처리 켬", "Processing on", "処理オン", "Traitement activé", "Verarbeitung an")
        case .nextPreset: return stepPreset(1)
        case .previousPreset: return stepPreset(-1)
        case .preset(let name): return applyPreset(named: name)
        case .nextOutput: return selectNextOutput()
        case .output(let name):
            guard let device = outputDevices.first(where: {
                $0.uid == name || $0.name.caseInsensitiveCompare(name) == .orderedSame
            }) else { return nil }
            selectDevice(device.uid)
            return device.name
        }
    }

    // The presets listed together with the current one: the user's own, or the
    // library folder it came from. With none selected, the user's own if there
    // are any, else the Signature folder.
    var presetRing: [SavedPreset] {
        if let token = activeBuiltinPresetId, let preset = PresetLibrary.preset(for: token) {
            return PresetLibrary.all.filter { $0.folder == preset.folder }
        }
        if activeSavedPreset != nil || !savedPresets.isEmpty { return savedPresets }
        return PresetLibrary.all.filter { $0.folder == "Signature" }
    }

    private func stepPreset(_ delta: Int) -> String? {
        let ring = presetRing
        guard !ring.isEmpty else { return nil }
        let current = ring.firstIndex { preset in
            if preset.builtin { return PresetLibrary.token(for: preset) == activeBuiltinPresetId }
            return preset.name == activeSavedPreset
        }
        let next = current.map { ($0 + delta + ring.count) % ring.count } ?? (delta > 0 ? 0 : ring.count - 1)
        applySavedPreset(ring[next])
        return ring[next].name
    }

    private func applyPreset(named name: String) -> String? {
        if let preset = (savedPresets + PresetLibrary.all).first(where: {
            $0.name.caseInsensitiveCompare(name) == .orderedSame
        }) {
            applySavedPreset(preset)
            return preset.name
        }
        guard let engine = presets.first(where: {
            $0.id.caseInsensitiveCompare(name) == .orderedSame || $0.name.caseInsensitiveCompare(name) == .orderedSame
        }) else { return nil }
        apply(presetId: engine.id)
        return engine.name
    }

    private func selectNextOutput() -> String? {
        let playable = outputDevices.filter { !status.unusableOutputUIDs.contains($0.uid) }
        guard !playable.isEmpty else { return nil }
        let current = playable.firstIndex { $0.uid == selectedDeviceUID }
        let next = playable[current.map { ($0 + 1) % playable.count } ?? 0]
        guard next.uid != selectedDeviceUID else { return next.name }
        selectDevice(next.uid)
        return next.name
    }
}
