import AVFoundation
import SwiftUI

/// Records with the phone's microphone, into a plain .wav.
@MainActor
@Observable
final class SoundRecorder {
    static let longest = 30.0
    private(set) var isRecording = false
    private(set) var isDenied = false
    /// iOS didn't let it begin, for example during a call.
    private(set) var hasFailed = false
    private(set) var seconds = 0.0
    /// 0...1
    private(set) var level = 0.0
    /// The file, once the player has stopped.
    private(set) var finished: URL?
    @ObservationIgnored private var recorder: AVAudioRecorder?
    @ObservationIgnored private var watch: Task<Void, Never>?
    /// Goes up with every start and cancel: iOS may ask the player first, and by then the page can be gone.
    @ObservationIgnored private var asked = 0

    func start() async {
        guard !isRecording else { return }
        asked += 1
        let mine = asked, isAllowed = await AVAudioApplication.requestRecordPermission()
        isDenied = !isAllowed
        hasFailed = false
        guard isAllowed, mine == asked, !isRecording else { return }
        finished = nil
        let file = FileManager.default.temporaryDirectory.appendingPathComponent("Workshop recording.wav")
        let session = AVAudioSession.sharedInstance()
        do {
            try session.setCategory(.playAndRecord, options: [.defaultToSpeaker, .allowBluetoothA2DP])
            try session.setActive(true)
            let recorder = try AVAudioRecorder(url: file, settings: [AVFormatIDKey: kAudioFormatLinearPCM, AVSampleRateKey: 44_100.0, AVNumberOfChannelsKey: 1,
                                                                     AVLinearPCMBitDepthKey: 16, AVLinearPCMIsFloatKey: false, AVLinearPCMIsBigEndianKey: false])
            recorder.isMeteringEnabled = true
            guard recorder.record(forDuration: Self.longest) else { failed(); return }
            self.recorder = recorder
        } catch { failed(); return }
        seconds = 0
        isRecording = true
        watch = Task {
            // It stops by itself at the longest, or when a call comes in.
            while let recorder, recorder.isRecording, !Task.isCancelled {
                recorder.updateMeters()
                seconds = recorder.currentTime
                level = min(max(1 + Double(recorder.averagePower(forChannel: 0)) / 50, 0), 1)
                try? await Task.sleep(for: .milliseconds(60))
            }
            if !Task.isCancelled { end(keep: true) }
        }
    }

    func stop() { end(keep: true) }
    func cancel() { asked += 1; end(keep: false) }

    private func end(keep: Bool) {
        watch?.cancel()
        watch = nil
        guard let recorder else { return }
        recorder.stop()
        self.recorder = nil
        finished = keep ? recorder.url : nil
        isRecording = false
        Self.letGo()
    }

    private func failed() {
        hasFailed = true
        Self.letGo()
    }

    /// Gives the microphone back, and other apps may play on.
    private static func letGo() { try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation) }
}
