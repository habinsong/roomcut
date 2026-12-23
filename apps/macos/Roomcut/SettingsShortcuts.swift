//
// SettingsShortcuts.swift — the global shortcuts popover in Settings: what each
// one does, the combination it has, and a way to record another.
//
import AppKit
import SwiftUI
import RoomcutCore
import RoomcutPresentationCore

struct ShortcutsPopover: View {
    @ObservedObject var model: RoomcutViewModel
    @Environment(\.colorScheme) private var scheme
    @State private var recording: HotkeyAction?
    @State private var monitor: Any?

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            ForEach(HotkeyAction.allCases) { action in
                HStack(spacing: 8) {
                    Text(action.title)
                        .font(.system(size: 12, weight: .medium))
                    Spacer(minLength: 12)
                    if model.unavailableHotkeys.contains(action) {
                        Image(systemName: "exclamationmark.triangle.fill")
                            .font(.system(size: 10))
                            .foregroundStyle(.orange)
                            .help(L("다른 앱이 이 조합을 쓰고 있습니다", "Another app uses this combination",
                                    "他のアプリがこの組み合わせを使っています", "Une autre app utilise cette combinaison",
                                    "Eine andere App nutzt diese Kombination"))
                    }
                    Button { recording == action ? stop() : start(action) } label: {
                        Text(label(for: action))
                            .font(.system(size: 12, weight: .semibold).monospacedDigit())
                            .frame(minWidth: 84)
                            .padding(.horizontal, 8)
                            .padding(.vertical, 5)
                            .background(Capsule().fill(.quaternary))
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(action.title)
                    .accessibilityValue(label(for: action))
                }
            }
        }
        .padding(14)
        .frame(width: 320)
        .onDisappear { stop() }
    }

    private func label(for action: HotkeyAction) -> String {
        if recording == action { return L("누르세요…", "Type…", "入力…", "Saisir…", "Drücken…") }
        return model.hotkeys[action]?.display ?? "—"
    }

    private func start(_ action: HotkeyAction) {
        stop()
        recording = action
        model.recordingHotkey = true
        monitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            switch Int(event.keyCode) {
            case 53: stop()                                        // ⎋
            case 51: model.setHotkey(nil, for: action); stop()     // ⌫
            default:
                guard let binding = HotkeyBinding(event: event) else { NSSound.beep(); return nil }
                model.setHotkey(binding, for: action)
                stop()
            }
            return nil
        }
    }

    private func stop() {
        if let monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
        recording = nil
        model.recordingHotkey = false
    }
}
