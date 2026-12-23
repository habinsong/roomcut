import AppKit
import SwiftUI
import UniformTypeIdentifiers
import RoomcutCore
import RoomcutPresentationCore

// The preset selector at the foot of Home's Basic and Advanced sheets.
// MARK: - EQ preset selector (native glass, no accent tint)

struct EqPresetPicker: View {
    @ObservedObject var model: RoomcutViewModel
    @Environment(\.colorScheme) private var scheme
    @State private var showTree = false
    @State private var saveName = ""
    // What the last file import did, shown from its button.
    @State private var importNote: String?

    var body: some View {
        HStack(spacing: 8) {
            Button(action: importFile) {
                Image(systemName: "folder")
                    .font(.system(size: 11, weight: .semibold))
                    .foregroundStyle(RoomcutTokens.textPrimary(scheme))
                    .frame(width: 24, height: 24)
                    .contentShape(Circle())
            }
            .buttonStyle(.plain)
            .help(importTitle)
            .accessibilityLabel(importTitle)
            .popover(isPresented: Binding(get: { importNote != nil }, set: { if !$0 { importNote = nil } }),
                     arrowEdge: .top) {
                Text(importNote ?? "")
                    .font(.system(size: 11).monospacedDigit())
                    .fixedSize()
                    .padding(10)
            }

            Button { showTree = true } label: {
                HStack(spacing: 6) {
                    Text(L("EQ Preset", "EQ Preset", "EQ プリセット", "Préréglage EQ", "EQ-Preset"))
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(RoomcutTokens.textPrimary(scheme))
                        .lineLimit(1)
                        .fixedSize(horizontal: true, vertical: false)
                    Spacer(minLength: 6)
                    Text(model.currentPresetName)
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(RoomcutTokens.textPrimary(scheme))
                        .lineLimit(1)
                        .minimumScaleFactor(0.72)
                    Image(systemName: "chevron.up.chevron.down")
                        .font(.system(size: 9, weight: .semibold))
                        .foregroundStyle(RoomcutTokens.textTertiary(scheme))
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .popover(isPresented: $showTree, arrowEdge: .bottom) {
                PresetTreeView(model: model)
            }
            .accessibilityLabel(L("EQ 프리셋", "EQ preset", "EQ プリセット", "Préréglage EQ", "EQ-Preset"))
            .accessibilityValue(model.currentPresetName)
            .frame(maxWidth: .infinity)

            if model.isCustomCurve {
                Divider().frame(height: 18)
                TextField("Custom", text: $saveName)
                    .textFieldStyle(.plain)
                    .textContentType(nil)
                    .autocorrectionDisabled()
                    .font(.system(size: 12))
                    .frame(width: 64)
                    .onSubmit(save)
                Button(action: save) {
                    Image(systemName: "square.and.arrow.down")
                        .font(.system(size: 11, weight: .semibold))
                        .foregroundStyle(RoomcutTokens.blue(scheme))
                        .frame(width: 24, height: 24)
                        .contentShape(Circle())
                }
                .buttonStyle(.plain)
                .help(saveName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                      ? L("Custom 저장", "Save Custom", "カスタムを保存", "Enregistrer Custom", "Custom speichern")
                      : L("프리셋 저장", "Save preset", "プリセットを保存", "Enregistrer le préréglage", "Preset speichern"))
                .accessibilityLabel(L("EQ 프리셋 저장", "Save EQ preset", "EQ プリセットを保存",
                                      "Enregistrer le préréglage EQ", "EQ-Preset speichern"))
            }

            Button(action: resetToFlat) {
                Image(systemName: "arrow.counterclockwise")
                    .font(.system(size: 11, weight: .semibold))
                    .foregroundStyle(RoomcutTokens.textPrimary(scheme))
                    .frame(width: 24, height: 24)
                    .contentShape(Circle())
            }
            .buttonStyle(.plain)
            .help(L("Flat으로 초기화", "Reset to Flat", "Flat にリセット", "Réinitialiser à Flat", "Auf Flat zurücksetzen"))
            .accessibilityLabel(L("EQ 초기화", "Reset EQ", "EQ をリセット", "Réinitialiser l'EQ", "EQ zurücksetzen"))
        }
        .padding(.horizontal, 9)
        .padding(.vertical, 8)
        .frame(maxWidth: .infinity)
        // `.clear` (not `.regular`) so it doesn't read as a bright white pill when it
        // sits over the already-frosted sheet glass (glass-on-glass); clip trims the
        // drop shadow so it lies flat.
        .glassEffect(.clear, in: Capsule())
        .clipShape(Capsule())
        .disabled(!model.status.reachable)
        .animation(.snappy(duration: 0.22), value: model.isCustomCurve)
    }

    private func save() {
        model.saveCurrentAsPreset(name: saveName)
        saveName = ""
    }

    private var importTitle: String {
        L("측정·EQ 파일 가져오기", "Import a measurement or EQ file", "測定・EQ ファイルを読み込む",
          "Importer une mesure ou un EQ", "Messung oder EQ importieren")
    }

    // A file that cannot be used is explained by the window's error banner.
    private func importFile() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.commaSeparatedText, .tabSeparatedText, .plainText]
        panel.allowsMultipleSelection = false
        guard panel.runModal() == .OK, let url = panel.url, let data = try? Data(contentsOf: url),
              let result = model.importEqFile(data) else { return }
        switch result {
        case .measurement(let correction):
            importNote = String(format: "%@ · %.1f → %.1f dB RMS", bandsLabel(correction.bandsUsed),
                                correction.rmsBeforeDb, correction.rmsAfterDb)
        case .filters(let imported):
            importNote = note(for: imported)
        }
    }

    // "10 → 6 bands · preamp -6.5 dB · error 0.3 dB RMS · 1 line skipped"
    private func note(for imported: EqualizerImport) -> String {
        var parts = [imported.filterCount > imported.bandsUsed
            ? "\(imported.filterCount) → \(bandsLabel(imported.bandsUsed))"
            : bandsLabel(imported.bandsUsed)]
        if let preamp = imported.preampDb {
            parts.append(L("프리앰프", "preamp", "プリアンプ", "préampli", "Vorverstärkung")
                         + String(format: " %.1f dB", preamp))
        }
        if imported.rmsErrorDb >= 0.05 {
            parts.append(L("오차", "error", "誤差", "écart", "Abweichung")
                         + String(format: " %.1f dB RMS", imported.rmsErrorDb))
        }
        if imported.skippedLines > 0 {
            let n = imported.skippedLines
            parts.append(L("\(n)줄 건너뜀", "\(n) lines skipped", "\(n) 行をスキップ",
                           "\(n) lignes ignorées", "\(n) Zeilen übersprungen"))
        }
        return parts.joined(separator: " · ")
    }

    private func bandsLabel(_ n: Int) -> String {
        switch AppLanguage.effective {
        case .korean:   return "\(n)밴드"
        case .japanese: return "\(n) バンド"
        case .french:   return "\(n) bandes"
        case .german:   return "\(n) Bänder"
        default:        return "\(n) bands"
        }
    }

    private func resetToFlat() {
        if let flat = PresetLibrary.all.first(where: { $0.name == "Flat" }) {
            model.applySavedPreset(flat)
        } else {
            model.apply(presetId: "flat")
        }
    }
}
