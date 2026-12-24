import Foundation
import Combine

public enum RoomcutNowPlayingTheme: String, CaseIterable, Identifiable, Codable {
    case cover
    case meshGradient
    case halo

    public var id: String { rawValue }

    public var title: String {
        switch self {
        case .cover: return "Cover"
        case .meshGradient: return "Mesh Gradient"
        case .halo: return "Halo"
        }
    }
}

// The Now Playing layout variant, a second axis alongside the theme: A is the
// current single-card layout, B shows it split into two.
public enum RoomcutNowPlayingLayout: String, CaseIterable, Identifiable, Codable {
    case b
    case a

    public var id: String { rawValue }

    public var title: String {
        switch self {
        case .b: return "B"
        case .a: return "A"
        }
    }
}

// App appearance override (Settings → Appearance). `system` follows macOS.
public enum RoomcutAppearance: String, CaseIterable, Identifiable, Codable {
    case system
    case light
    case dark

    public var id: String { rawValue }

    public var title: String {
        switch self {
        case .system: return "Auto"
        case .light: return "Light"
        case .dark: return "Dark"
        }
    }
}

// UI language override (Settings → Appearance). `auto` follows the macOS system
// language; the others force a specific language regardless of the system.
public enum AppLanguage: String, CaseIterable, Identifiable, Codable {
    case auto
    case korean
    case english
    case japanese
    case french
    case german

    public var id: String { rawValue }

    // The user's current pick, mirrored here from the view model so the L() helper
    // can resolve strings without a SwiftUI dependency. UI runs on the main thread,
    // so a plain static is safe under the v5 language mode.
    public static var preference: AppLanguage = .auto

    // The concrete language strings are rendered in: the user's pick, or the macOS
    // system language when set to auto.
    public static var effective: AppLanguage {
        preference == .auto ? system : preference
    }

    // Set by tests that check Korean wording, so they do not depend on the
    // language of the machine running them.
    static var systemOverride: AppLanguage?

    // macOS UI language, mapped onto a supported language (English is the fallback).
    public static var system: AppLanguage {
        if let systemOverride { return systemOverride }
        let code = (Locale.preferredLanguages.first ?? "en").lowercased()
        if code.hasPrefix("ko") { return .korean }
        if code.hasPrefix("ja") { return .japanese }
        if code.hasPrefix("fr") { return .french }
        if code.hasPrefix("de") { return .german }
        return .english
    }

    // Native display name for the Settings language menu.
    public var displayName: String {
        switch self {
        case .auto:     return L("자동", "Automatic", "自動", "Automatique", "Automatisch")
        case .korean:   return "한국어"
        case .english:  return "English"
        case .japanese: return "日本語"
        case .french:   return "Français"
        case .german:   return "Deutsch"
        }
    }
}

// Inline 5-language string. Korean is the project's base language; English shows
// when macOS runs in English; ja/fr/de are full translations. Co-locating the
// translations at the call site keeps them next to the UI they belong to.
public func L(_ ko: String, _ en: String, _ ja: String, _ fr: String, _ de: String) -> String {
    switch AppLanguage.effective {
    case .korean:   return ko
    case .english:  return en
    case .japanese: return ja
    case .french:   return fr
    case .german:   return de
    case .auto:     return en   // unreachable: effective never returns .auto
    }
}

@MainActor
final class AppPreferences: ObservableObject {
    @Published private(set) var theme: RoomcutNowPlayingTheme
    @Published private(set) var layout: RoomcutNowPlayingLayout
    @Published private(set) var appearance: RoomcutAppearance
    @Published private(set) var themeSync: Bool
    @Published private(set) var language: AppLanguage
    @Published private(set) var hotkeysEnabled: Bool
    @Published private(set) var hotkeys: [HotkeyAction: HotkeyBinding]
    @Published private(set) var updateCheckEnabled: Bool
    @Published private(set) var suspendsSpaceInCalls: Bool
    @Published private(set) var keepsAlbumLoudness: Bool
    // Per-app volume, by bundle ID; only apps that were changed.
    private(set) var appVolumes: [String: Double]
    private(set) var mutedApps: Set<String>
    private let defaults: UserDefaults
    private enum Key {
        static let theme = "com.roomcut.nowPlayingTheme"
        static let layout = "com.roomcut.nowPlayingLayout"
        static let appearance = "com.roomcut.appearance"
        static let themeSync = "com.roomcut.themeSync"
        static let language = "com.roomcut.language"
        static let speakerSpacePreset = "com.roomcut.space.preset.speaker"
        static let headphoneSpacePreset = "com.roomcut.space.preset.headphone"
        static let outputKinds = "com.roomcut.space.outputIsHeadphone"
        static let speakerPlacements = "com.roomcut.space.speakerPlacements"
        static let manualSpeakerAngle = "com.roomcut.space.manualSpeakerAngle"
        static let loudnessReferences = "com.roomcut.loudness.references"
        static let autoSpaceAdopted = "com.roomcut.space.autoAdopted"
        static let hotkeysEnabled = "com.roomcut.hotkeys.enabled"
        static let hotkeys = "com.roomcut.hotkeys.bindings"
        static let updateCheck = "com.roomcut.update.enabled"
        static let suspendsSpaceInCalls = "com.roomcut.calls.suspendsSpace"
        static let keepsAlbumLoudness = "com.roomcut.trackGain.keepsAlbums"
        static let appVolumes = "com.roomcut.apps.volumes"
        static let mutedApps = "com.roomcut.apps.muted"
    }

    init(defaults: UserDefaults) {
        self.defaults = defaults
        theme = defaults.string(forKey: Key.theme).flatMap(RoomcutNowPlayingTheme.init(rawValue:)) ?? .cover
        layout = defaults.string(forKey: Key.layout).flatMap(RoomcutNowPlayingLayout.init(rawValue:)) ?? .b
        appearance = defaults.string(forKey: Key.appearance).flatMap(RoomcutAppearance.init(rawValue:)) ?? .system
        themeSync = defaults.bool(forKey: Key.themeSync)
        language = defaults.string(forKey: Key.language).flatMap(AppLanguage.init(rawValue:)) ?? .auto
        // These three are on until switched off.
        hotkeysEnabled = defaults.object(forKey: Key.hotkeysEnabled) as? Bool ?? true
        hotkeys = Self.loadHotkeys(defaults)
        updateCheckEnabled = defaults.object(forKey: Key.updateCheck) as? Bool ?? true
        suspendsSpaceInCalls = defaults.object(forKey: Key.suspendsSpaceInCalls) as? Bool ?? true
        keepsAlbumLoudness = defaults.object(forKey: Key.keepsAlbumLoudness) as? Bool ?? true
        appVolumes = (defaults.dictionary(forKey: Key.appVolumes) as? [String: Double] ?? [:])
            .filter { $0.value >= 0 && $0.value <= 1 }
        mutedApps = Set(defaults.stringArray(forKey: Key.mutedApps) ?? [])
        AppLanguage.preference = language
    }

    private static func loadHotkeys(_ defaults: UserDefaults) -> [HotkeyAction: HotkeyBinding] {
        guard let data = defaults.data(forKey: Key.hotkeys),
              let stored = try? JSONDecoder().decode([String: HotkeyBinding].self, from: data) else {
            return HotkeyBinding.defaults
        }
        var result: [HotkeyAction: HotkeyBinding] = [:]
        for (key, binding) in stored {
            if let action = HotkeyAction(rawValue: key), binding.isUsable { result[action] = binding }
        }
        return result
    }

    func setUpdateCheckEnabled(_ value: Bool) { updateCheckEnabled = value; defaults.set(value, forKey: Key.updateCheck) }

    func setAppVolume(_ volume: Double, muted: Bool, for bundleIDs: [String]) {
        for bundle in bundleIDs {
            appVolumes[bundle] = volume < 1 ? volume : nil
            if muted { mutedApps.insert(bundle) } else { mutedApps.remove(bundle) }
        }
        defaults.set(appVolumes, forKey: Key.appVolumes)
        defaults.set(mutedApps.sorted(), forKey: Key.mutedApps)
    }

    func setSuspendsSpaceInCalls(_ value: Bool) {
        suspendsSpaceInCalls = value
        defaults.set(value, forKey: Key.suspendsSpaceInCalls)
    }

    func setHotkeysEnabled(_ value: Bool) { hotkeysEnabled = value; defaults.set(value, forKey: Key.hotkeysEnabled) }
    // nil clears the action. A combination belongs to one action only.
    func setHotkey(_ binding: HotkeyBinding?, for action: HotkeyAction) {
        var next = hotkeys
        if let binding {
            guard binding.isUsable else { return }
            for (other, existing) in next where other != action
                && existing.keyCode == binding.keyCode && existing.modifiers == binding.modifiers {
                next[other] = nil
            }
        }
        next[action] = binding
        hotkeys = next
        let stored = Dictionary(uniqueKeysWithValues: next.map { ($0.key.rawValue, $0.value) })
        if let data = try? JSONEncoder().encode(stored) { defaults.set(data, forKey: Key.hotkeys) }
    }

    func setTheme(_ value: RoomcutNowPlayingTheme) { theme = value; defaults.set(value.rawValue, forKey: Key.theme) }
    func setLayout(_ value: RoomcutNowPlayingLayout) { layout = value; defaults.set(value.rawValue, forKey: Key.layout) }
    func setAppearance(_ value: RoomcutAppearance) { appearance = value; defaults.set(value.rawValue, forKey: Key.appearance) }
    func setThemeSync(_ value: Bool) { themeSync = value; defaults.set(value, forKey: Key.themeSync) }
    func setKeepsAlbumLoudness(_ value: Bool) { keepsAlbumLoudness = value; defaults.set(value, forKey: Key.keepsAlbumLoudness) }
    // The Space preset each output was last left on; nil once it was adjusted.
    func spacePresetID(headphone: Bool) -> String? {
        defaults.string(forKey: headphone ? Key.headphoneSpacePreset : Key.speakerSpacePreset)
    }
    func setSpacePresetID(_ id: String?, headphone: Bool) {
        defaults.set(id, forKey: headphone ? Key.headphoneSpacePreset : Key.speakerSpacePreset)
    }
    // Speaker or Headphone, as last picked for each device.
    var remembersOutputs: Bool { defaults.object(forKey: Key.outputKinds) != nil }
    func outputIsHeadphone(uid: String) -> Bool? {
        (defaults.dictionary(forKey: Key.outputKinds) as? [String: Bool])?[uid]
    }
    func setOutputIsHeadphone(_ value: Bool, uid: String) {
        var kinds = defaults.dictionary(forKey: Key.outputKinds) as? [String: Bool] ?? [:]
        kinds[uid] = value
        defaults.set(kinds, forKey: Key.outputKinds)
    }
    func loudnessReference(uid: String) -> Double? {
        (defaults.dictionary(forKey: Key.loudnessReferences) as? [String: Double])?[uid]
    }
    func setLoudnessReference(_ value: Double, uid: String) {
        var references = defaults.dictionary(forKey: Key.loudnessReferences) as? [String: Double] ?? [:]
        references[uid] = value
        defaults.set(references, forKey: Key.loudnessReferences)
    }
    func speakerPlacement(uid: String) -> SpeakerPlacement? {
        SpeakerPlacement(stored: (defaults.dictionary(forKey: Key.speakerPlacements) as? [String: [Double]])?[uid])
    }
    func setSpeakerPlacement(_ value: SpeakerPlacement, uid: String) {
        var placements = defaults.dictionary(forKey: Key.speakerPlacements) as? [String: [Double]] ?? [:]
        placements[uid] = value.stored
        defaults.set(placements, forKey: Key.speakerPlacements)
    }
    // The angle set by hand, kept while a distance is in use.
    var manualSpeakerAngle: Double? {
        get { defaults.object(forKey: Key.manualSpeakerAngle) as? Double }
        set { defaults.set(newValue, forKey: Key.manualSpeakerAngle) }
    }
    var autoSpaceAdopted: Bool {
        get { defaults.bool(forKey: Key.autoSpaceAdopted) }
        set { defaults.set(newValue, forKey: Key.autoSpaceAdopted) }
    }
    func setLanguage(_ value: AppLanguage) {
        language = value
        AppLanguage.preference = value
        defaults.set(value.rawValue, forKey: Key.language)
    }
}
