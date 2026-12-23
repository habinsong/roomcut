//
// AppVolumeList.swift — one row per app: icon, name, level and mute, shown in
// the popover of the top bar's app-volume button.
//
import AppKit
import SwiftUI
import RoomcutCore
import RoomcutPresentationCore

struct AppVolumeList: View {
    @ObservedObject var model: RoomcutViewModel
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        VStack(spacing: 6) {
            ForEach(model.appVolumeEntries) { entry in row(entry) }
        }
    }

    private func row(_ entry: AppVolumeEntry) -> some View {
        HStack(spacing: 8) {
            icon(entry)
                .frame(width: 18, height: 18)
                .accessibilityHidden(true)
            Text(entry.name)
                .font(.system(size: 12, weight: .medium))
                .lineLimit(1)
                .truncationMode(.tail)
                .frame(width: 96, alignment: .leading)
                .help(entry.name)
            Slider(value: Binding(get: { entry.volume }, set: { model.setAppVolume($0, for: entry) }), in: 0...1)
                .controlSize(.small)
                .tint(RoomcutTokens.blue(scheme))
                .opacity(entry.muted ? 0.4 : 1)
                .accessibilityLabel(L("\(entry.name) 음량", "\(entry.name) volume", "\(entry.name) の音量",
                                      "Volume de \(entry.name)", "Lautstärke von \(entry.name)"))
                .accessibilityValue("\(Int((entry.volume * 100).rounded()))%")
            Button { model.setAppMuted(!entry.muted, for: entry) } label: {
                Image(systemName: entry.muted ? "speaker.slash.fill" : "speaker.wave.2.fill")
                    .font(.system(size: 12))
                    .foregroundStyle(entry.muted ? RoomcutTokens.red : RoomcutTokens.textPrimary(scheme))
                    .frame(width: 20, height: 18)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(entry.muted
                ? L("\(entry.name) 음소거 해제", "Unmute \(entry.name)", "\(entry.name) のミュートを解除",
                    "Réactiver \(entry.name)", "\(entry.name) laut schalten")
                : L("\(entry.name) 음소거", "Mute \(entry.name)", "\(entry.name) をミュート",
                    "Couper \(entry.name)", "\(entry.name) stumm schalten"))
        }
        .opacity(entry.playing ? 1 : 0.65)
    }

    @ViewBuilder
    private func icon(_ entry: AppVolumeEntry) -> some View {
        if let image = NSRunningApplication(processIdentifier: entry.pid)?.icon {
            Image(nsImage: image).resizable()
        } else {
            Image(systemName: "app.dashed").resizable().scaledToFit().foregroundStyle(.secondary)
        }
    }
}

// The list, with words for when it has nothing to show.
struct AppVolumePopover: View {
    @ObservedObject var model: RoomcutViewModel

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(L("앱별 음량", "App Volumes", "アプリごとの音量", "Volume par app", "Lautstärke pro App"))
                .font(.system(size: 12, weight: .semibold))
            switch model.appVolumeSupport {
            case .oldDriver:
                note(L("드라이버를 다시 설치하면 쓸 수 있습니다", "Reinstall the driver to use this",
                       "ドライバを再インストールすると使えます", "Réinstallez le pilote pour l'utiliser",
                       "Dafür den Treiber neu installieren"))
            case .unknown, .ready:
                if model.appVolumeEntries.isEmpty {
                    note(L("Roomcut으로 재생 중인 앱이 없습니다", "No app is playing through Roomcut",
                           "Roomcut で再生中のアプリはありません", "Aucune app ne lit via Roomcut",
                           "Keine App spielt über Roomcut"))
                } else {
                    AppVolumeList(model: model)
                }
            }
        }
        .padding(14)
        .frame(width: 320, alignment: .leading)
        .task { await model.followAppVolumes() }
    }

    private func note(_ text: String) -> some View {
        Text(text).font(.system(size: 11)).foregroundStyle(.secondary)
    }
}
