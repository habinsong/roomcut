import AppKit
import SwiftUI
import RoomcutCore
import RoomcutPresentationCore

// The top bar — output device picker, per-app volume and the engine ON switch.
// MARK: - TopBar (device selector + ON toggle)

struct TopBar: View {
    @ObservedObject var model: RoomcutViewModel
    // White over a dark wash, black over a bright dark-mode wash, normal tokens
    // otherwise — synced with the tab bar.
    var darkBackdrop: Bool = false
    var brightBackdrop: Bool = false
    @Environment(\.colorScheme) private var scheme
    @State private var showsAppVolumes = false
    private let chromeControlLift: CGFloat = 10

    private var ink: Color {
        if darkBackdrop { return .white }
        if brightBackdrop { return .black }
        return RoomcutTokens.textPrimary(scheme)
    }
    private var deviceName: String {
        model.outputDevices.first { $0.uid == model.selectedDeviceUID }?.name ?? L("출력 장치", "Output Device", "出力デバイス", "Périphérique de sortie", "Ausgabegerät")
    }
    var body: some View {
        HStack(spacing: 10) {
            // Device selector — no focus ring, background only while pressed.
            Menu {
                ForEach(model.outputDevices) { d in
                    Button {
                        model.selectDevice(d.uid)
                    } label: {
                        if d.uid == model.selectedDeviceUID {
                            Label(model.outputDeviceLabel(d), systemImage: "checkmark")
                        } else { Text(model.outputDeviceLabel(d)) }
                    }
                }
            } label: {
                // The width leaves the buttons on the right their room.
                let fit = NameFit(deviceName, maxWidth: 160)
                HStack(spacing: 6) {
                    Image(systemName: "hifispeaker").font(.system(size: 11, weight: .medium))
                    FittedName(name: deviceName, fit: fit)
                    Image(systemName: "chevron.down").font(.system(size: 8, weight: .semibold))
                }
                .foregroundStyle(ink)
                .padding(.horizontal, 11).padding(.vertical, fit.wraps ? 3 : 6)
            }
            .menuStyle(.button)
            .buttonStyle(PressGlassButtonStyle())
            .menuIndicator(.hidden)
            .fixedSize()
            .focusable(false)
            .disabled(!model.status.reachable)
            .accessibilityLabel(L("출력 장치, 현재 \(deviceName)", "Output device, currently \(deviceName)", "出力デバイス、現在 \(deviceName)", "Périphérique de sortie, actuellement \(deviceName)", "Ausgabegerät, aktuell \(deviceName)"))
            .offset(y: -chromeControlLift)

            WindowDragHandle()
                .frame(maxWidth: .infinity)
                .frame(height: 32)

            Button { showsAppVolumes = true } label: {
                AppVolumeMark(ink: ink)
                    .padding(.horizontal, 7).padding(.vertical, 4)
            }
            .buttonStyle(PressGlassButtonStyle())
            .focusable(false)
            .popover(isPresented: $showsAppVolumes, arrowEdge: .bottom) { AppVolumePopover(model: model) }
            .help(L("앱별 음량", "App Volumes", "アプリごとの音量", "Volume par app", "Lautstärke pro App"))
            .accessibilityLabel(L("앱별 음량", "App Volumes", "アプリごとの音量", "Volume par app",
                                  "Lautstärke pro App"))
            .offset(y: -chromeControlLift)

            MasterPowerButton(model: model, ink: ink)
                .offset(y: -chromeControlLift)
        }
        .frame(height: 32)
    }
}

// Each app's own volume: an app tile with a speaker in it.
struct AppVolumeMark: View {
    let ink: Color

    var body: some View {
        ZStack {
            Image(systemName: "app").font(.system(size: 18, weight: .medium))
            Image(systemName: "speaker.wave.2.fill").font(.system(size: 7, weight: .bold))
        }
        .foregroundStyle(ink)
        .frame(width: 22, height: 18)
    }
}

// ON / OFF — master switch (routes the system default in/out of Roomcut).
// Background only while pressed. The top bar and the menu bar panel share it.
struct MasterPowerButton: View {
    @ObservedObject var model: RoomcutViewModel
    let ink: Color

    // ON when Roomcut is the system default output (audio routed through the
    // engine), OFF when it's fully out of the path.
    private var isOn: Bool { model.roomcutIsDefault }
    private var dotColor: Color {
        if !model.status.reachable { return RoomcutTokens.red }
        if !isOn { return RoomcutTokens.amber }
        return RoomcutTokens.green
    }

    var body: some View {
        Button {
            model.setMasterEnabled(!isOn)
        } label: {
            HStack(spacing: 7) {
                Circle().fill(dotColor).frame(width: 7, height: 7)
                Text(isOn ? "ON" : "OFF")
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(ink)
            }
            .padding(.horizontal, 12).padding(.vertical, 6)
        }
        .buttonStyle(PressGlassButtonStyle())
        .fixedSize()
        .focusable(false)
        .disabled(!model.status.reachable)
        .accessibilityLabel(L("Roomcut 전원", "Roomcut power", "Roomcut 電源", "Alimentation Roomcut", "Roomcut ein/aus"))
        .accessibilityValue(isOn ? L("켜짐", "On", "オン", "Activé", "Ein") : L("꺼짐", "Off", "オフ", "Désactivé", "Aus"))
    }
}

// A button whose glass background appears only while pressed (no resting pill,
// no focus ring) — used for the chrome controls that should read as bare text.
struct PressGlassButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .background {
                if configuration.isPressed {
                    Capsule().fill(.regularMaterial)
                }
            }
            .contentShape(Capsule())
            .opacity(configuration.isPressed ? 0.85 : 1)
    }
}
