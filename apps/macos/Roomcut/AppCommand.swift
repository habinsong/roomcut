//
// AppCommand.swift — the few things that can be done without opening a window:
// from a global shortcut, or from a roomcut:// URL.
//
//   roomcut://bypass/toggle | on | off      ("on" turns the processing off)
//   roomcut://preset/next | previous        (within the current preset's folder)
//   roomcut://preset?name=Bass%20Boost
//   roomcut://output/next
//   roomcut://output?name=MacBook%20Pro%20Speakers   (name or device UID)
//
import Foundation

public enum AppCommand: Equatable {
    public enum Toggle: String { case toggle, on, off }

    case bypass(Toggle)
    case nextPreset
    case previousPreset
    case preset(named: String)
    case nextOutput
    case output(named: String)

    public init?(url: URL) {
        guard url.scheme?.lowercased() == "roomcut",
              let components = URLComponents(url: url, resolvingAgainstBaseURL: false),
              let verb = components.host?.lowercased() else { return nil }
        let argument = components.path.trimmingCharacters(in: CharacterSet(charactersIn: "/")).lowercased()
        let name = components.queryItems?.first { $0.name == "name" }?.value
        switch (verb, argument, name) {
        case ("bypass", _, nil):
            guard let toggle = Toggle(rawValue: argument) else { return nil }
            self = .bypass(toggle)
        case ("preset", "next", nil): self = .nextPreset
        case ("preset", "previous", nil): self = .previousPreset
        case ("preset", "", let name?) where !name.isEmpty: self = .preset(named: name)
        case ("output", "next", nil): self = .nextOutput
        case ("output", "", let name?) where !name.isEmpty: self = .output(named: name)
        default: return nil
        }
    }
}

// What a global shortcut can be bound to.
public enum HotkeyAction: String, CaseIterable, Identifiable, Codable {
    case bypass
    case previousPreset
    case nextPreset
    case nextOutput

    public var id: String { rawValue }

    public var command: AppCommand {
        switch self {
        case .bypass:         return .bypass(.toggle)
        case .previousPreset: return .previousPreset
        case .nextPreset:     return .nextPreset
        case .nextOutput:     return .nextOutput
        }
    }

    public var title: String {
        switch self {
        case .bypass:
            return L("처리 켜기/끄기", "Toggle processing", "処理のオン/オフ",
                     "Activer/désactiver le traitement", "Verarbeitung ein/aus")
        case .previousPreset:
            return L("이전 프리셋", "Previous preset", "前のプリセット", "Préréglage précédent", "Vorheriges Preset")
        case .nextPreset:
            return L("다음 프리셋", "Next preset", "次のプリセット", "Préréglage suivant", "Nächstes Preset")
        case .nextOutput:
            return L("다음 출력 장치", "Next output device", "次の出力デバイス", "Sortie suivante", "Nächstes Ausgabegerät")
        }
    }
}

// A key combination. The key code is the hardware key (kVK_*); the name is what
// it was called on the keyboard it was recorded on.
public struct HotkeyBinding: Equatable, Codable {
    public struct Modifiers: OptionSet, Codable, Equatable {
        public let rawValue: Int
        public init(rawValue: Int) { self.rawValue = rawValue }
        public static let control = Modifiers(rawValue: 1 << 0)
        public static let option = Modifiers(rawValue: 1 << 1)
        public static let shift = Modifiers(rawValue: 1 << 2)
        public static let command = Modifiers(rawValue: 1 << 3)
    }

    public var keyCode: UInt16
    public var modifiers: Modifiers
    public var keyName: String

    public init(keyCode: UInt16, modifiers: Modifiers, keyName: String) {
        self.keyCode = keyCode
        self.modifiers = modifiers
        self.keyName = keyName
    }

    // Option and Shift on their own type characters (macOS 15 has refused such
    // combinations), and a plain key would be taken from every app.
    public var isUsable: Bool { modifiers.contains(.command) || modifiers.contains(.control) }

    public var display: String {
        var text = ""
        if modifiers.contains(.control) { text += "⌃" }
        if modifiers.contains(.option) { text += "⌥" }
        if modifiers.contains(.shift) { text += "⇧" }
        if modifiers.contains(.command) { text += "⌘" }
        return text + keyName
    }

    public static let defaults: [HotkeyAction: HotkeyBinding] = [
        .bypass: HotkeyBinding(keyCode: 0x0B, modifiers: [.control, .option, .command], keyName: "B"),
        .previousPreset: HotkeyBinding(keyCode: 0x21, modifiers: [.control, .option, .command], keyName: "["),
        .nextPreset: HotkeyBinding(keyCode: 0x1E, modifiers: [.control, .option, .command], keyName: "]"),
        .nextOutput: HotkeyBinding(keyCode: 0x1F, modifiers: [.control, .option, .command], keyName: "O"),
    ]
}
