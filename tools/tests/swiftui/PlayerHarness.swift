import SwiftUI
import UIKit

struct HarnessAppInfo {
    let bundlePath: String
    let bundleIdentifier = "com.hvm.player-harness"
    let version = "1"
    let isAndroid = false
    let hasTabletVersion = false
    let iconPath: String? = nil
}
enum HVMLogLevel { case error, stderr, warning, debug, stdout, info }
enum HVMTouchPhase: Int { case began = 0, moved = 1, ended = 3, cancelled = 4 }
// The synthetic player has no engine, GPU layer, or host-fault handler.
let HVMGLLayerUnitTransformKey = "hvmUnitTransform"

// The fixture has no emulator or host-fault signal handler.
enum HVMCrashJournal {
    static func openSignalFile(_ path: String) {}
    static func closeSignalFile() {}
    static func availableMemory() -> UInt64 { UInt64(os_proc_available_memory()) }
}

enum HVMEngine {
    /// EDITOR_GAME_RUNNING=1: a game that is slow to end is still in memory.
    static func liveGuestArenaCount() -> UInt { ProcessInfo.processInfo.environment["EDITOR_GAME_RUNNING"] == "1" ? 1 : 0 }
    static func wait(forGuestArenaRelease timeout: TimeInterval) -> Bool { true }
    static func chooseFallback(forCrashReport crashReport: String,
                               internetAccess: Bool,
                               unlockFrameRate: Bool,
                               gles1Emulate: Bool,
                               maxTextureSize: UInt32) -> String? { nil }
    static func fallbackLabel(forId fallbackId: String) -> String? { nil }
    /// Strong colors take a while, as on a slow phone.
    static func finishedPicture(_ picture: CGImage, look: String, sharp: Bool, forDisplay shortSide: Int) -> CGImage? {
        if look == PictureLook.vivid.rawValue { Thread.sleep(forTimeInterval: 5) }
        return picture
    }
}

enum AppIcon {
    static func cached(_ path: String) -> UIImage? { nil }
    static func load(_ path: String) -> UIImage? { UIImage(contentsOfFile: path) }
    static func decode(_ path: String) -> UIImage? { UIImage(contentsOfFile: path) }
}

@Observable @MainActor
final class PlayerProbe {
    static let shared = PlayerProbe()
    /// Photos on their way out of the app, which lie in the temporary folder for as long: how many now, and how many so far.
    private(set) var outgoing = "0 of 0"
    @ObservationIgnored private var outgoingSoFar = Set<String>()
    func watchOutgoing() async {
        while !Task.isCancelled {
            let now = ((try? FileManager.default.contentsOfDirectory(atPath: FileManager.default.temporaryDirectory.path)) ?? []).filter { $0.hasPrefix("Outgoing-") }
            outgoingSoFar.formUnion(now)
            let text = "\(now.count) of \(outgoingSoFar.count)"
            if text != outgoing { outgoing = text }
            try? await Task.sleep(for: .milliseconds(300))
        }
    }
    var touch = "none"
    var lifecycle = "active"
    var volume: Float = 1
    /// One after the other.
    var speeds = [1.0]
    /// The helping finger is number 11: how often it came down, and where.
    var helps = 0
    var helpedAt = "none"
    var stopCount = 0
    var lastOrientation = 1
    var maximumTouches = 0
    var cancellations = 0
    var frameDelivered = false
    var keyText = ""
    var keyEvent = "none"
    var movedFingers: Set<UInt> = []
    var endedFingers: Set<UInt> = []
    weak var session: HVMSession?
}

struct HVMPhotoPickerRequest {
    let active: Bool
    let requestId: UInt64
}

struct HVMDocumentPickerRequest {
    let active: Bool
    let requestId: UInt64
    let types: [String]
}

struct HVMVibration {
    let classic: Bool
    let pattern: [NSNumber]
    let repeatFrom: Int
}

struct HVMMovieRequest {
    let active: Bool
    let requestId: UInt64
    let path: String
}

final class HVMTextInputRequest {
    let active: Bool, keyInput: Bool, hasText: Bool
    let text = "", placeholder = ""
    let focusId: UInt64 = 1, ackSeq: UInt64 = 0
    let keyboardType = 0, returnKeyType = 0, autocapitalizationType = 0, autocorrectionType = 0
    let secure = false, multiline = false
    init(active: Bool = true, keyInput: Bool = false, hasText: Bool = false) {
        self.active = active; self.keyInput = keyInput; self.hasText = hasText
    }
}

/// Replaces only the emulator bridge. The actual RunModel, RunView, UIKit
/// viewport and geometry are compiled into this synthetic UI fixture.
@MainActor
final class HVMSession {
    static let emulatorCommit = "harness"
    var keepGoing = false
    var useGPU = false
    var playSession = false
    var detailedRecording = false
    var allowInternet = false
    var unlockFrameRate = false
    var useBlockCache = false
    var resolutionScale = 1
    var displayShortSidePixels = 0
    var safeModeFallback: String?
    var gles1Emulate = false
    var maxTextureSize: UInt32 = 0
    var memoryBudgetBytes: UInt64 = 0
    var recordingPath: String?
    var beforeLaunch: (() -> Void)?
    var afterExit: (() -> Void)?
    var onFrame: ((CGImage) -> Void)?
    var onGLLayer: ((CALayer?) -> Void)?
    var onLog: ((String, HVMLogLevel) -> Void)?
    var onExit: ((Int, String?) -> Void)?
    var crashBundle: String?
    var onTextInput: ((HVMTextInputRequest) -> Void)?
    var onDocumentPicker: ((HVMDocumentPickerRequest) -> Void)?
    var onMovie: ((HVMMovieRequest) -> Void)?
    var onPhotoPicker: ((HVMPhotoPickerRequest) -> Void)?
    var onVibrate: ((HVMVibration) -> Void)?
    var onTrophy: ((String, String, Bool) -> Void)?
    var clockShiftSeconds: Int64 = 0
    var language: String?
    var tabletVersion = false
    var sharpPicture = false
    var look = ""
    var trophyFile: String?
    var playerName: String?
    var musicLevel: Float = 1
    var effectLevel: Float = 1
    var otherMusicPlays = false
    var speed = 1.0 { didSet { if speed != oldValue { PlayerProbe.shared.speeds.append(speed) } } }
    var currentSpeed: Double { speed }
    let diagnostics: [String: NSNumber] = [:]
    func keepNextFrame() {}
    /// Without a graphics chip the picture is what UIKit drew. PLAYER_TURNS_IN_PHOTO=1: the game turns on its side just then.
    func newStillPicture(withOverlay overlay: CGImage?, orientation: Int, longSide: Int) -> CGImage? {
        if longSide > 1000, ProcessInfo.processInfo.environment["PLAYER_TURNS_IN_PHOTO"] == "1" { interfaceOrientation = 3 }
        return overlay
    }
    private(set) var submittedPhotos: [(id: UInt64, data: Data?)] = []
    var screenSize = CGSize(width: 320, height: 480)
    var interfaceOrientation = 1
    var isBackgrounded = false
    var frameTimeP95Milliseconds = 4.2
    var framesPresented: UInt64 = 0
    var outputVolume: Float = 1 { didSet { PlayerProbe.shared.volume = outputVolume } }
    private var activeFingers: Set<UInt> = []
    init(bundlePath: String, homePath: String) { PlayerProbe.shared.session = self }
    func start() {
        // PLAYER_TROPHY_TEST=1: the player gets an achievement a moment after the start.
        if ProcessInfo.processInfo.environment["PLAYER_TROPHY_TEST"] == "1" {
            Task { @MainActor [weak self] in
                try? await Task.sleep(for: .seconds(1))
                self?.onTrophy?("Level 10 done", "Achievement earned", true)
            }
        }
        interfaceOrientation = Int(ProcessInfo.processInfo.environment["PLAYER_ORIENTATION"] ?? "1") ?? 1
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(100))
            self?.deliverFrame()
            if ProcessInfo.processInfo.environment["PLAYER_KEYINPUT_TEST"] == "1" {
                self?.publishKeyInput()
            }
        }
    }
    func deliverFrame() {
        // Distinct framebuffer corners expose reversed orientation visually.
        let image = UIGraphicsImageRenderer(size: CGSize(width: 320, height: 480)).image { context in
            UIColor.red.setFill(); context.fill(CGRect(x: 0, y: 0, width: 160, height: 240))
            UIColor.green.setFill(); context.fill(CGRect(x: 160, y: 0, width: 160, height: 240))
            UIColor.blue.setFill(); context.fill(CGRect(x: 0, y: 240, width: 160, height: 240))
            UIColor.yellow.setFill(); context.fill(CGRect(x: 160, y: 240, width: 160, height: 240))
        }
        PlayerProbe.shared.lastOrientation = interfaceOrientation
        framesPresented += 1
        onFrame?(image.cgImage!)
        PlayerProbe.shared.frameDelivered = true
    }
    func stopGracefully() {
        PlayerProbe.shared.stopCount += 1
        PlayerProbe.shared.lifecycle = "stopped"
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            self?.onExit?(0, nil)
        }
    }
    func enterBackground() {
        PlayerProbe.shared.lifecycle = "pausing"
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            self?.isBackgrounded = true
            PlayerProbe.shared.lifecycle = "paused"
        }
    }
    func enterForeground() { isBackgrounded = false; PlayerProbe.shared.lifecycle = "active" }
    func touch(_ phase: HVMTouchPhase, x: Float, y: Float, finger: UInt) {
        if phase == .began { activeFingers.insert(finger) }
        PlayerProbe.shared.maximumTouches = max(PlayerProbe.shared.maximumTouches, activeFingers.count)
        if finger == HelpingFinger.index {
            if phase == .began { PlayerProbe.shared.helps += 1 }
            PlayerProbe.shared.helpedAt = "\(phase.rawValue):\(Int(x.rounded())),\(Int(y.rounded()))"
        }
        if phase == .moved { PlayerProbe.shared.movedFingers.insert(finger) }
        if phase == .ended { PlayerProbe.shared.endedFingers.insert(finger) }
        if phase == .cancelled { PlayerProbe.shared.cancellations += 1 }
        if phase == .ended || phase == .cancelled { activeFingers.remove(finger) }
        PlayerProbe.shared.touch = "\(phase.rawValue):\(Int(x.rounded())),\(Int(y.rounded())):\(finger)"
    }
    func setAccelerationX(_ x: Double, y: Double, z: Double) {}
    func sendAndroidKey(_ keyCode: Int32, down: Bool) {}
    func sendJoystickLX(_ lx: Float, ly: Float, rx: Float, ry: Float, hatX: Float, hatY: Float) {}
    func submitText(_ text: String, focusId: UInt64, sequence: UInt64) {}
    func submitDocument(_ path: String?, requestId: UInt64) {}
    func movieFinished(_ requestId: UInt64) {}
    func submitPhoto(_ data: Data?, requestId: UInt64) { submittedPhotos.append((requestId, data)) }
    func submitReturnKey(forFocus focusId: UInt64) {}
    private func publishKeyInput(active: Bool = true) {
        onTextInput?(HVMTextInputRequest(active: active, keyInput: true,
                                        hasText: !PlayerProbe.shared.keyText.isEmpty))
    }
    func insertText(_ text: String, focusId: UInt64) {
        guard focusId == 1 else { return }
        PlayerProbe.shared.keyText += text
        PlayerProbe.shared.keyEvent = text == "\n" ? "return" : "insert"
        publishKeyInput()
    }
    func deleteBackward(forFocus focusId: UInt64) {
        guard focusId == 1 else { return }
        if !PlayerProbe.shared.keyText.isEmpty { PlayerProbe.shared.keyText.removeLast() }
        PlayerProbe.shared.keyEvent = "delete"
        publishKeyInput()
    }
    func dismissKeyboard(forFocus focusId: UInt64) {
        guard focusId == 1 else { return }
        PlayerProbe.shared.keyEvent = "dismiss"
        publishKeyInput(active: false)
    }
}

struct PlayerHarness: View {
    let app: InstalledApp
    @AppStorage(PlayerSettings.scaleModeKey) private var defaultScale = PlayerScaleMode.fit.rawValue
    var body: some View {
        RunView(app: app, keepGoing: false)
            .overlay(alignment: .bottomLeading) {
                VStack {
                    if ProcessInfo.processInfo.environment["PLAYER_KEYINPUT_TEST"] == "1" {
                        Text(PlayerProbe.shared.keyText).accessibilityIdentifier("probe-key-text")
                        Text(PlayerProbe.shared.keyEvent).accessibilityIdentifier("probe-key-event")
                    }
                    Text(PlayerProbe.shared.touch).accessibilityIdentifier("probe-touch")
                    Text(PlayerProbe.shared.lifecycle).accessibilityIdentifier("probe-lifecycle")
                    Text(verbatim: String(PlayerProbe.shared.volume)).accessibilityIdentifier("probe-volume")
                    Text(verbatim: PlayerProbe.shared.speeds.map { String(format: "%g", $0) }.joined(separator: " ")).accessibilityIdentifier("probe-speeds")
                    Text("\(PlayerProbe.shared.helps)").accessibilityIdentifier("probe-helps")
                    Text(PlayerProbe.shared.helpedAt).accessibilityIdentifier("probe-helped-at")
                    Text("\(PlayerProbe.shared.maximumTouches)").accessibilityIdentifier("probe-max-touches")
                    Text("\(PlayerProbe.shared.cancellations)").accessibilityIdentifier("probe-cancellations")
                    Text(PlayerProbe.shared.frameDelivered ? "ready" : "waiting").accessibilityIdentifier("probe-frame")
                    Text(PlayerProbe.shared.outgoing).accessibilityIdentifier("probe-outgoing")
                    Text("\(PlayerOverlay.gestureHoldSeconds)").accessibilityIdentifier("probe-hold-seconds")
                    Text("\(PlayerProbe.shared.movedFingers.count)").accessibilityIdentifier("probe-moved-fingers")
                    Text("\(PlayerProbe.shared.endedFingers.count)").accessibilityIdentifier("probe-ended-fingers")
                    Text(defaultScale).accessibilityIdentifier("probe-scale-default")
                    Button("Default Extended Bars") {
                        UserDefaults.standard.set(PlayerScaleMode.extended.rawValue, forKey: PlayerSettings.scaleModeKey)
                    }.accessibilityIdentifier("probe-default-extended")
                    Button("Default Fill") {
                        UserDefaults.standard.set(PlayerScaleMode.fill.rawValue, forKey: PlayerSettings.scaleModeKey)
                    }.accessibilityIdentifier("probe-default-fill")
                    Button("Change Guest Orientation") {
                        guard let session = PlayerProbe.shared.session else { return }
                        session.interfaceOrientation = session.interfaceOrientation == 3 ? 4 : 3
                        session.deliverFrame()
                    }.accessibilityIdentifier("probe-rotate")
                    Button("Rotate During Touch") {
                        Task { @MainActor in
                            try? await Task.sleep(for: .seconds(2))
                            guard let session = PlayerProbe.shared.session else { return }
                            session.interfaceOrientation = session.interfaceOrientation == 3 ? 4 : 3
                            session.deliverFrame()
                        }
                    }.accessibilityIdentifier("probe-delayed-rotate")
                }
                .font(.system(size: 9))
                .foregroundStyle(.white)
                .padding(.bottom, 20)
                .task { await PlayerProbe.shared.watchOutgoing() }
            }
    }
}
