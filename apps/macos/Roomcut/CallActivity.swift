//
// CallActivity.swift — whether a voice call is going on, judged by what
// processes are doing with audio rather than by which app they are: one that is
// capturing from a device with a microphone stream and playing sound at the
// same time. Dictation and recorders only capture; players only play.
//
// Reads Core Audio's process objects (macOS 14.2+), which needs no microphone
// permission: nothing is recorded, only the running flags are read.
//
import CoreAudio
import Foundation

public struct AudioProcessState: Equatable {
    public let pid: pid_t
    public let runningInput: Bool
    public let runningOutput: Bool
    // False for a process whose "input" is only an echo reference of an output
    // device (corespeechd reports that while idle).
    public let hasInputStream: Bool

    public init(pid: pid_t, runningInput: Bool, runningOutput: Bool, hasInputStream: Bool) {
        self.pid = pid
        self.runningInput = runningInput
        self.runningOutput = runningOutput
        self.hasInputStream = hasInputStream
    }
}

public enum CallDetector {
    // The app's own measurements (Room Tune plays and records) are not calls.
    public static func isCall(_ processes: [AudioProcessState], ownPID: pid_t) -> Bool {
        processes.contains { $0.pid != ownPID && $0.runningInput && $0.runningOutput && $0.hasInputStream }
    }

    public static func currentProcesses() -> [AudioProcessState] {
        objects(AudioObjectID(kAudioObjectSystemObject), kAudioHardwarePropertyProcessObjectList)
            .compactMap { process in
                // Most processes are idle; read the rest only for those that are not.
                guard flag(process, kAudioProcessPropertyIsRunningInput) else { return nil }
                var pid: pid_t = 0
                var size = UInt32(MemoryLayout<pid_t>.size)
                var address = property(kAudioProcessPropertyPID)
                guard AudioObjectGetPropertyData(process, &address, 0, nil, &size, &pid) == noErr else { return nil }
                let inputs = objects(process, kAudioProcessPropertyDevices, kAudioObjectPropertyScopeInput)
                return AudioProcessState(
                    pid: pid,
                    runningInput: true,
                    runningOutput: flag(process, kAudioProcessPropertyIsRunningOutput),
                    hasInputStream: inputs.contains {
                        !objects($0, kAudioDevicePropertyStreams, kAudioObjectPropertyScopeInput).isEmpty
                    })
            }
    }

    private static func property(_ selector: AudioObjectPropertySelector,
                                 _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal)
        -> AudioObjectPropertyAddress {
        AudioObjectPropertyAddress(mSelector: selector, mScope: scope, mElement: kAudioObjectPropertyElementMain)
    }

    private static func objects(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector,
                                _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> [AudioObjectID] {
        var address = property(selector, scope)
        var size: UInt32 = 0
        guard AudioObjectGetPropertyDataSize(object, &address, 0, nil, &size) == noErr, size > 0 else { return [] }
        var ids = [AudioObjectID](repeating: 0, count: Int(size) / MemoryLayout<AudioObjectID>.size)
        guard AudioObjectGetPropertyData(object, &address, 0, nil, &size, &ids) == noErr else { return [] }
        return Array(ids.prefix(Int(size) / MemoryLayout<AudioObjectID>.size))
    }

    private static func flag(_ object: AudioObjectID, _ selector: AudioObjectPropertySelector) -> Bool {
        var address = property(selector)
        var value: UInt32 = 0
        var size = UInt32(MemoryLayout<UInt32>.size)
        return AudioObjectGetPropertyData(object, &address, 0, nil, &size, &value) == noErr && value != 0
    }
}

// Keeps the verdict steady: a beep or a moment of capture does not count, and a
// call that drops its streams for a second or two is still the same call.
public struct CallHold {
    public static let startsAfter: TimeInterval = 1
    public static let endsAfter: TimeInterval = 3

    public private(set) var active = false
    private var since: Date?        // when the detection last disagreed with `active`

    public init() {}

    public mutating func update(detected: Bool, now: Date) -> Bool {
        guard detected != active else {
            since = nil
            return active
        }
        let start = since ?? now
        since = start
        if now.timeIntervalSince(start) >= (active ? Self.endsAfter : Self.startsAfter) {
            active = detected
            since = nil
        }
        return active
    }
}
