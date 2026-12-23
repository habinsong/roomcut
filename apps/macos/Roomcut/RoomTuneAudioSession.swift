@preconcurrency import AVFoundation
import RoomcutCore

@MainActor
final class RoomTuneAudioSession: RoomTuneAudio {
    private lazy var hardware = RoomTuneAudioHardware()
    private lazy var round = RoomTuneRound(transport: hardware)
    var inputPeak: Float { hardware.recorder.peakLevel }

    func requestPermission() async -> Bool {
        let permission = AsyncStream<Bool> { completion in
            AVCaptureDevice.requestAccess(for: .audio) { granted in
                completion.yield(granted); completion.finish()
            }
        }
        for await granted in permission { return granted }
        return false
    }

    func measure(deviceID: String) async throws -> [(freq: Double, db: Double)] {
        try await round.measure(deviceID: deviceID)
    }
}

private struct RoomTuneAudioFailure: LocalizedError {
    let message: String
    init(_ message: String) { self.message = message }
    var errorDescription: String? { message }
}

// Accessed by RoomTuneWorkQueue only; peakLevel is the recorder's locked getter.
private final class RoomTuneAudioHardware: RoomTuneTransport {
    let recorder = RoomTuneRecorder()
    private let engine = AVAudioEngine()
    private let player = AVAudioPlayerNode()
    private var attached = false
    private var buffer: AVAudioPCMBuffer?

    func prepare(deviceID: String, url: URL) throws {
        guard let device = AVCaptureDevice(uniqueID: deviceID) else { throw RoomTuneAudioFailure(L("마이크 연결을 확인하세요", "Check the microphone connection", "マイクの接続を確認してください", "Vérifiez la connexion du micro", "Mikrofonverbindung prüfen")) }
        guard let buffer = RoomTuneSweep.makeBuffer() else { throw RoomTuneAudioFailure(L("테스트음 생성 실패", "Couldn't create the test tone", "テスト音を生成できませんでした", "Impossible de créer le signal test", "Testton konnte nicht erzeugt werden")) }
        do { try recorder.start(device: device, to: url) }
        catch { throw RoomTuneAudioFailure(L("녹음 시작 실패: \(error.localizedDescription)", "Recording failed to start: \(error.localizedDescription)", "録音を開始できませんでした: \(error.localizedDescription)", "Échec du démarrage de l'enregistrement : \(error.localizedDescription)", "Aufnahme konnte nicht gestartet werden: \(error.localizedDescription)")) }
        if !attached {
            engine.attach(player)
            engine.connect(player, to: engine.mainMixerNode, format: buffer.format)
            attached = true
        }
        do { try engine.start() }
        catch { throw RoomTuneAudioFailure(L("오디오 엔진 시작 실패: \(error.localizedDescription)", "Audio engine failed to start: \(error.localizedDescription)", "オーディオエンジンを開始できませんでした: \(error.localizedDescription)", "Échec du démarrage du moteur audio : \(error.localizedDescription)", "Audio-Engine konnte nicht gestartet werden: \(error.localizedDescription)")) }
        self.buffer = buffer
    }
    func play(completion: @escaping () -> Void) throws {
        guard let buffer else { throw RoomTuneAudioFailure(L("테스트음 생성 실패", "Couldn't create the test tone", "テスト音を生成できませんでした", "Impossible de créer le signal test", "Testton konnte nicht erzeugt werden")) }
        player.scheduleBuffer(buffer, at: nil, options: [], completionCallbackType: .dataPlayedBack) { _ in completion() }
        player.play()
    }
    func stop() -> URL? {
        player.stop(); engine.stop(); buffer = nil
        return recorder.stop()
    }
    func checkHealth() throws {
        try recorder.checkHealth()
        guard engine.isRunning else { throw RoomTuneRoundError.playbackInterrupted }
    }
}
