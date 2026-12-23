//
// GlobalHotkeys.swift — system-wide shortcuts through Carbon's
// RegisterEventHotKey, the one global hotkey API that needs no Accessibility
// permission. The registrations live only as long as they are asked for.
//
import AppKit
import Carbon.HIToolbox
import RoomcutCore

@MainActor
final class GlobalHotkeys {
    private var references: [EventHotKeyRef] = []
    private var handler: EventHandlerRef?
    private let onFire: (HotkeyAction) -> Void
    private static let signature: OSType = 0x524D4354   // 'RMCT'

    init(onFire: @escaping (HotkeyAction) -> Void) {
        self.onFire = onFire
    }

    // Replaces whatever was registered. Returns the actions macOS refused.
    func register(_ bindings: [HotkeyAction: HotkeyBinding]) -> Set<HotkeyAction> {
        unregister()
        guard !bindings.isEmpty, installHandler() else { return Set(bindings.keys) }
        var refused: Set<HotkeyAction> = []
        for (action, binding) in bindings {
            guard binding.isUsable, let index = HotkeyAction.allCases.firstIndex(of: action) else { continue }
            var reference: EventHotKeyRef?
            let id = EventHotKeyID(signature: Self.signature, id: UInt32(index))
            let status = RegisterEventHotKey(UInt32(binding.keyCode), Self.carbonModifiers(binding.modifiers), id,
                                             GetApplicationEventTarget(), 0, &reference)
            if status == noErr, let reference {
                references.append(reference)
            } else {
                refused.insert(action)
            }
        }
        return refused
    }

    func unregister() {
        for reference in references { UnregisterEventHotKey(reference) }
        references = []
    }

    private func installHandler() -> Bool {
        if handler != nil { return true }
        var type = EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyPressed))
        let status = InstallEventHandler(GetApplicationEventTarget(), { _, event, context in
            var id = EventHotKeyID()
            let status = GetEventParameter(event, EventParamName(kEventParamDirectObject),
                                           EventParamType(typeEventHotKeyID), nil,
                                           MemoryLayout<EventHotKeyID>.size, nil, &id)
            guard status == noErr, let context, id.signature == GlobalHotkeys.signature,
                  Int(id.id) < HotkeyAction.allCases.count else { return OSStatus(eventNotHandledErr) }
            let hotkeys = Unmanaged<GlobalHotkeys>.fromOpaque(context).takeUnretainedValue()
            let action = HotkeyAction.allCases[Int(id.id)]
            // Carbon delivers on the main thread's event loop.
            MainActor.assumeIsolated { hotkeys.onFire(action) }
            return noErr
        }, 1, &type, Unmanaged.passUnretained(self).toOpaque(), &handler)
        return status == noErr
    }

    private static func carbonModifiers(_ modifiers: HotkeyBinding.Modifiers) -> UInt32 {
        var value = 0
        if modifiers.contains(.command) { value |= cmdKey }
        if modifiers.contains(.option) { value |= optionKey }
        if modifiers.contains(.shift) { value |= shiftKey }
        if modifiers.contains(.control) { value |= controlKey }
        return UInt32(value)
    }
}

extension HotkeyBinding {
    // The combination a key press describes; nil for one that cannot be bound.
    init?(event: NSEvent) {
        var modifiers: Modifiers = []
        if event.modifierFlags.contains(.control) { modifiers.insert(.control) }
        if event.modifierFlags.contains(.option) { modifiers.insert(.option) }
        if event.modifierFlags.contains(.shift) { modifiers.insert(.shift) }
        if event.modifierFlags.contains(.command) { modifiers.insert(.command) }
        let special: [Int: String] = [
            kVK_LeftArrow: "←", kVK_RightArrow: "→", kVK_UpArrow: "↑", kVK_DownArrow: "↓",
            kVK_Space: "Space", kVK_Return: "↩", kVK_Tab: "⇥", kVK_Home: "↖", kVK_End: "↘",
            kVK_PageUp: "⇞", kVK_PageDown: "⇟",
            kVK_F1: "F1", kVK_F2: "F2", kVK_F3: "F3", kVK_F4: "F4", kVK_F5: "F5", kVK_F6: "F6",
            kVK_F7: "F7", kVK_F8: "F8", kVK_F9: "F9", kVK_F10: "F10", kVK_F11: "F11", kVK_F12: "F12",
        ]
        // The unshifted character on the keyboard in use, so ⇧⌘/ reads as "/".
        let typed = event.characters(byApplyingModifiers: [])?.uppercased()
        guard let name = special[Int(event.keyCode)] ?? typed,
              !name.isEmpty, name.unicodeScalars.allSatisfy({ !CharacterSet.controlCharacters.contains($0) }) else {
            return nil
        }
        self.init(keyCode: event.keyCode, modifiers: modifiers, keyName: name)
        guard isUsable else { return nil }
    }
}
