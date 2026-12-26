import Photos
import ReplayKit
import SwiftUI

/// "Save that!": iOS keeps the last seconds of a game ready while it is played, and one tap puts them in Photos.
///
/// The seconds are put aside the moment the in-game controls open, so the video ends with the game and not with the player
/// looking for the button. What isn't saved is deleted when the controls close.
@MainActor
@Observable
final class ClipRecorder {
    static let settingKey = "player.saveThat"
    static var isOn: Bool { UserDefaults.standard.bool(forKey: settingKey) }
    static let seconds: TimeInterval = 15

    enum State: Equatable {
        case off          // not switched on, or iOS said no
        case recording    // nothing put aside yet
        case preparing, ready, saving, saved
        case failed(String)
    }
    private(set) var state = State.off
    @ObservationIgnored private var clip: URL?
    @ObservationIgnored private var asked = false
    /// The file iOS is writing for the controls that are open now; nil once they are closed.
    @ObservationIgnored private var wanted: URL?

    /// iOS asks the player for permission the first time.
    func start() {
        guard Self.isOn, !asked else { return }   // before anything else: most players never need the screen recorder
        let recorder = RPScreenRecorder.shared()
        guard recorder.isAvailable else { return }
        asked = true
        recorder.isMicrophoneEnabled = false
        recorder.startClipBuffering { @Sendable [weak self] error in
            let trouble = error?.localizedDescription
            Task { @MainActor in
                guard let self, self.asked else { return }
                if let trouble { RunModel.console("[clip] \(trouble)"); self.asked = false }
                self.state = trouble == nil ? .recording : .off
            }
        }
    }

    func stop() {
        guard asked else { return }
        asked = false
        wanted = nil
        drop()
        state = .off
        RPScreenRecorder.shared().stopClipBuffering { @Sendable _ in }
    }

    /// The controls opened.
    func putAside() {
        guard asked, state == .recording else { return }
        // An export that is still under way from the last time shows another moment, and is deleted when it is done.
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("Clip-\(UUID().uuidString).mp4")
        state = .preparing
        wanted = url
        RPScreenRecorder.shared().exportClip(to: url, duration: Self.seconds) { @Sendable [weak self] error in
            let trouble = error?.localizedDescription
            Task { @MainActor in
                guard let self, self.wanted == url else { try? FileManager.default.removeItem(at: url); return }
                if let trouble { self.state = .failed(trouble); return }
                self.clip = url
                self.state = .ready
            }
        }
    }

    /// The controls closed.
    func letGo() {
        wanted = nil
        guard asked else { return }
        drop()
        state = .recording
    }

    private func drop() {
        if let clip { try? FileManager.default.removeItem(at: clip) }
        clip = nil
    }

    func save() {
        guard state == .ready, let clip, let shown = wanted else { return }
        // From here on it belongs to this save, and the controls can close or put the next one aside meanwhile.
        self.clip = nil
        state = .saving
        Task {
            var trouble: String?
            do { try await PhotosApp.add(clip, as: .video) } catch { trouble = error.localizedDescription }
            try? FileManager.default.removeItem(at: clip)
            if let trouble { RunModel.console("[clip] \(trouble)") }
            guard wanted == shown else { return }
            state = trouble.map(State.failed) ?? .saved
        }
    }

}

/// Adds to the Photos app, and can see nothing in it. iOS asks the player the first time.
enum PhotosApp {
    private enum Trouble: LocalizedError {
        case notAllowed
        var errorDescription: String? { "HydrogenVM may not add to Photos. Allow it in the iPhone's Settings, under Apps." }
    }

    static func add(_ file: URL, as kind: PHAssetResourceType) async throws {
        let answer = await PHPhotoLibrary.requestAuthorization(for: .addOnly)
        guard answer == .authorized || answer == .limited else { throw Trouble.notAllowed }
        try await PHPhotoLibrary.shared().performChanges {
            PHAssetCreationRequest.forAsset().addResource(with: kind, fileURL: file, options: nil)
        }
    }
}

/// The button in the in-game controls.
struct SaveThatButton: View {
    let clips: ClipRecorder

    private var label: (text: String, symbol: String) {
        switch clips.state {
        case .off, .recording, .preparing: ("Getting the last \(Int(ClipRecorder.seconds)) seconds…", "film")
        case .ready: ("Save the last \(Int(ClipRecorder.seconds)) seconds", "film")
        case .saving: ("Saving to Photos…", "film")
        case .saved: ("Saved to Photos", "checkmark.circle.fill")
        case .failed(let why): (why, "exclamationmark.triangle")
        }
    }

    var body: some View {
        Button(action: clips.save) {
            Label(label.text, systemImage: label.symbol)
                .font(.caption.weight(.medium))
                .multilineTextAlignment(.leading)
                .frame(maxWidth: .infinity)
        }
        .buttonStyle(.bordered)
        .tint(clips.state == .saved ? .green : .accentColor)
        .controlSize(.small)
        .disabled(clips.state != .ready)
        .accessibilityIdentifier("player-save-that")
    }
}
