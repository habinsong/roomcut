//
// MenuContent.swift — the menu-bar popover: two compact cards stacked top to
// bottom.
//
// Top: a Now Playing card (live system Now Playing via NowPlayingMonitor —
// artwork, title/artist, a drag-to-seek progress bar, transport). Bottom: an
// engine status card (On/Off, current preset, output device, "Open" the main
// window). Layout follows the design the user supplied, scaled down and with the
// progress bar wired for scrubbing; only the data + actions are bound here.
//
import SwiftUI
import AppKit
import RoomcutCore
import RoomcutPresentationCore

struct MenuContent: View {
    @ObservedObject var model: EngineModel
    @ObservedObject var monitor: NowPlayingMonitor
    @Environment(\.colorScheme) private var scheme
    // Dismiss the panel / open the main window (provided by AppDelegate).
    var onDismiss: () -> Void = {}
    var onOpenMain: () -> Void = {}
    // The panel follows the content as the app list opens and closes.
    var onHeightChange: (CGFloat) -> Void = { _ in }
    @State private var showsAppVolumes = false

    // While dragging the progress bar, show this fraction instead of the live
    // elapsed; commit a real seek on release. nil = not scrubbing.
    @State private var scrubFraction: Double?

    var body: some View {
        VStack(spacing: 0) {
            nowPlayingCard
            if showsAppVolumes { appVolumeCard }
            if let update = model.availableUpdate { updateNotice(update) }
        }
        .frame(width: 340)
        .fixedSize(horizontal: false, vertical: true)
        .onGeometryChange(for: CGFloat.self, of: { $0.size.height }) { onHeightChange($0) }
        .frame(maxHeight: .infinity, alignment: .top)
    }

    private var appVolumeCard: some View {
        AppVolumePopover(model: model)
            .frame(width: 340)
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 24, style: .continuous))
            .padding(.bottom, 8)
    }

    // Only while a newer release is known.
    private func updateNotice(_ update: ReleaseInfo) -> some View {
        Button {
            NSWorkspace.shared.open(update.page)
            onDismiss()
        } label: {
            HStack(spacing: 6) {
                Image(systemName: "arrow.down.circle.fill")
                Text(L("Roomcut \(update.version) 나옴 — 열기", "Roomcut \(update.version) is out — open",
                       "Roomcut \(update.version) が公開 — 開く", "Roomcut \(update.version) disponible — ouvrir",
                       "Roomcut \(update.version) ist da — öffnen"))
            }
            .font(.system(size: 11, weight: .semibold))
            .foregroundStyle(ink)
            .padding(.horizontal, 14)
            .padding(.vertical, 8)
            .background(.ultraThinMaterial, in: Capsule())
        }
        .buttonStyle(.plain)
        .padding(.bottom, 8)
    }

    // MARK: - Now Playing card (top)

    private var nowPlayingCard: some View {
        VStack(spacing: 0) {
            VStack(spacing: 0) {
                HStack(spacing: 10) {
                    thumbnail
                    VStack(alignment: .leading, spacing: 1) {
                        Text(npTitle)
                            .font(.system(size: 13, weight: .semibold))
                            .lineLimit(1)
                        Text(npArtist)
                            .font(.system(size: 11, weight: .regular))
                            .foregroundStyle(ink.opacity(0.5))
                            .lineLimit(1)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .clipped()
                    .accessibilityElement(children: .ignore)
                    .accessibilityLabel(hasNowPlaying ? "\(npTitle), \(npArtist)" : openMainLabel)
                    .accessibilityHint(openMainLabel)
                    .accessibilityAddTraits(.isButton)
                    .accessibilityAction { openMainWindow() }
                    // A slot this wide ends the title where the progress bar
                    // ends.
                    MasterPowerButton(model: model, ink: ink)
                        .padding(4).contentShape(Rectangle()).onTapGesture {}.padding(-4)
                        .frame(width: 54, alignment: .trailing)
                }
                .padding(.top, 14)
                .padding(.leading, 14)
                .padding(.trailing, 8)

                HStack(alignment: .center, spacing: 6) {
                    Text(clock(displayElapsed))
                        .frame(width: 42, alignment: .leading)
                        .lineLimit(1)
                        .foregroundStyle(ink.opacity(0.5))
                    progressBar
                    Text(remainingClock)
                        .frame(width: 48, alignment: .trailing)
                        .lineLimit(1)
                        .foregroundStyle(ink.opacity(0.5))
                }
                .font(.system(size: 11).monospacedDigit())
                // A near miss of the bar is not a click on the card.
                .padding(.vertical, 7).contentShape(Rectangle()).onTapGesture {}.padding(.vertical, -7)
                .padding(.top, 10)
                .padding(.horizontal, 18)

                HStack(alignment: .bottom, spacing: 6) {
                    Button { NSApp.terminate(nil) } label: {
                        Image(systemName: "xmark")
                            .font(.system(size: 16, weight: .medium))
                            .frame(width: 42, alignment: .leading)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(L("Roomcut 종료", "Quit Roomcut", "Roomcutを終了", "Quitter Roomcut", "Roomcut beenden"))

                    HStack(spacing: 20) {
                        Button { monitor.command(.previous) } label: {
                            Image(systemName: "backward.fill").imageScale(.large)
                        }
                        .accessibilityLabel(L("이전 곡", "Previous Track", "前の曲", "Piste précédente", "Vorheriger Titel"))
                        Button { monitor.command(.togglePlayPause) } label: {
                            Image(systemName: isPlaying ? "pause.fill" : "play.fill")
                                .imageScale(.large)
                                .font(.title)
                        }
                        .accessibilityLabel(isPlaying ? L("일시정지", "Pause", "一時停止", "Pause", "Pause")
                                                      : L("재생", "Play", "再生", "Lecture", "Wiedergabe"))
                        Button { monitor.command(.next) } label: {
                            Image(systemName: "forward.fill").imageScale(.large)
                        }
                        .accessibilityLabel(L("다음 곡", "Next Track", "次の曲", "Piste suivante", "Nächster Titel"))
                    }
                    .buttonStyle(.plain)
                    .disabled(!hasNowPlaying)
                    .font(.title2)
                    .frame(maxWidth: .infinity)

                    Button { showsAppVolumes.toggle() } label: {
                        AppVolumeMark(ink: ink)
                            .padding(.horizontal, 7).padding(.vertical, 3)
                            .background(ink.opacity(showsAppVolumes ? 0.14 : 0), in: Capsule())
                            .contentShape(Capsule())
                            .padding(.trailing, -7)
                            .frame(width: 48, alignment: .trailing)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(L("앱별 음량", "App Volumes", "アプリごとの音量", "Volume par app", "Lautstärke pro App"))
                    .accessibilityAddTraits(showsAppVolumes ? .isSelected : [])
                }
                // Nor is a click between the buttons.
                .padding(.vertical, 6).contentShape(Rectangle()).onTapGesture {}.padding(.vertical, -6)
                .padding(.top, 6)
                .padding(.bottom, 18)
                .padding(.horizontal, 18)
                Spacer(minLength: 0)
            }
            .frame(height: 132)
            .foregroundStyle(ink)
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 30, style: .continuous))
            // The rest of the card opens the app.
            .contentShape(RoundedRectangle(cornerRadius: 30, style: .continuous))
            .onTapGesture { openMainWindow() }
        }
        .frame(maxWidth: .infinity, alignment: .top)
        .padding(.vertical, 8)
    }

    // The cover shows the player itself.
    @ViewBuilder
    private var thumbnail: some View {
        if let snap, snap.pid > 0 {
            Button { showSource(snap) } label: { albumArt }
                .buttonStyle(.plain)
                .help(showSourceLabel)
                .accessibilityLabel(showSourceLabel)
        } else {
            albumArt
        }
    }

    // Live album art when available; otherwise a neutral placeholder.
    private var albumArt: some View {
        Group {
            if let art = monitor.artwork, hasNowPlaying {
                ExtendedArtwork(image: art, blurRadius: 10)
            } else {
                Rectangle()
                    .fill(ink.opacity(0.12))
                    .overlay(
                        Image(systemName: "music.note")
                            .font(.system(size: 16))
                            .foregroundStyle(ink.opacity(0.45))
                    )
            }
        }
        .frame(width: 46, height: 46)
        .clipped()
        .clipShape(RoundedRectangle(cornerRadius: 11, style: .continuous))
    }

    // Drag/click anywhere on the bar to seek (live tracks with a known duration).
    private var progressBar: some View {
        GeometryReader { geo in
            let w = geo.size.width
            ZStack(alignment: .leading) {
                Capsule(style: .continuous).fill(ink.opacity(0.33))
                Capsule(style: .continuous).fill(ink)
                    .frame(width: max(0, w * fraction))
            }
            .contentShape(Rectangle())
            .gesture(
                seekable
                ? DragGesture(minimumDistance: 0)
                    .onChanged { v in scrubFraction = clamp(v.location.x / w) }
                    .onEnded { v in
                        let f = clamp(v.location.x / w)
                        monitor.seek(toSeconds: f * duration)
                        scrubFraction = nil
                    }
                : nil
            )
        }
        .frame(height: 5)
        .accessibilityElement()
        .accessibilityLabel(L("재생 위치", "Playback position", "再生位置", "Position de lecture", "Wiedergabeposition"))
        .accessibilityValue(L("\(Int(fraction * 100)) 퍼센트", "\(Int(fraction * 100)) percent", "\(Int(fraction * 100)) パーセント", "\(Int(fraction * 100)) pour cent", "\(Int(fraction * 100)) Prozent"))
        .accessibilityAdjustableAction { direction in
            guard seekable else { return }
            let next = direction == .increment ? liveElapsed + 5 : liveElapsed - 5
            monitor.seek(toSeconds: max(0, min(duration, next)))
        }
    }

    // MARK: - Bindings / derived data

    private var snap: NowPlayingMonitor.Snapshot? {
        guard monitor.available, let s = monitor.snapshot, !s.title.isEmpty else { return nil }
        return s
    }
    private var hasNowPlaying: Bool { snap != nil }
    private var npTitle: String { snap?.title ?? "" }
    private var npArtist: String { snap?.artist.nonEmpty ?? snap?.appName ?? "" }
    private var isPlaying: Bool { snap?.playing ?? false }

    private var duration: Double { snap?.duration ?? 0 }
    private var seekable: Bool { hasNowPlaying && duration > 0 }
    private var liveElapsed: Double { duration > 0 ? min(duration, monitor.elapsedNow) : 0 }
    // Fraction shown on the bar: the scrub position while dragging, else live.
    private var fraction: Double {
        if let s = scrubFraction { return s }
        return duration > 0 ? clamp(liveElapsed / duration) : 0
    }
    private var displayElapsed: Double { fraction * duration }
    private var remainingClock: String {
        guard duration > 0 else { return "-0:00" }
        return "-" + clock(max(0, duration - displayElapsed))
    }

    private func openMainWindow() {
        onOpenMain()
    }

    // Brings the playing app forward. The publisher can be a helper (WebKit's,
    // for Safari), so go to the app it works for. It is already running:
    // opening it only shows it.
    private func showSource(_ source: NowPlayingMonitor.Snapshot) {
        let owner = AppIdentity.of(AudioAppClient(pid: source.pid, bundleID: source.bundleIdentifier, playing: true))
        guard let app = NSRunningApplication(processIdentifier: owner.pid), app.activationPolicy != .prohibited,
              let url = app.bundleURL else { return }
        onDismiss()
        NSWorkspace.shared.openApplication(at: url, configuration: NSWorkspace.OpenConfiguration())
    }

    private var openMainLabel: String {
        L("메인 창 열기", "Open Main Window", "メインウインドウを開く", "Ouvrir la fenêtre principale", "Hauptfenster öffnen")
    }
    private var showSourceLabel: String {
        L("재생 중인 앱 보기", "Show the playing app", "再生中のアプリを表示", "Afficher l'app en lecture", "Wiedergabe-App zeigen")
    }

    // Card text/icons: white in dark, black in light.
    private var ink: Color { scheme == .dark ? .white : .black }

    private func clamp(_ x: Double) -> Double { max(0, min(1, x)) }
    private func clock(_ seconds: Double) -> String {
        let s = Int(seconds.rounded())
        return String(format: "%d:%02d", s / 60, s % 60)
    }
}

