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
/// Android itself (AndroidPhoneView.swift) is not part of this app.
struct AndroidVisit {
    enum Page { case home, recents }
    let games: [InstalledApp]
    let left: (InstalledApp?) -> Void
}
enum AndroidPhone {
    static let isIncluded = false
    static let archive: URL? = nil
    static let systemPath = ""
    static let notices = ""
    static func install(_ archive: URL) throws {}
    static func keep(_ picture: URL, of game: String) {}
    static func ended() -> Set<String> { [] }
}
struct AndroidPhoneView: View {
    let games: [InstalledApp]
    let first: AndroidVisit.Page
    let left: (InstalledApp?) -> Void
    let gone: () -> Void
    var body: some View { EmptyView() }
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
    var coins = 350.0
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

enum HVMNumberAnswerKind { case done, nothing, everywhere, tooBig, internet, notNow, partly }
struct HVMNumberAnswer {
    let kind: HVMNumberAnswerKind
    var places = 0, most = 0.0, identifier = 0
}
struct HVMFoundNumber {
    let identifier: Int, value: Double, before: Double, held: Bool, lost: Bool
}

enum HVMRuleFit { case yes, ourOwn, several, nowhere, everyone }
struct HVMRuleClue {
    let fit: HVMRuleFit, rule: [String: Any], down: Int, up: Int, before: Double, after: Double
}
struct HVMRuleEvent {
    let rule: Int, before: Double, after: Double, gift: Bool
}
struct HVMCaughtPicture {
    let key: String, width: Int, height: Int, onScreen: Bool, swapped: Bool, small: CGImage?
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
    var androidScreenHeight = 0
    var androidNotices: String?
    var androidSystem: String?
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
    var corruptionEnabled = false
    var corruptionIntervalSeconds: Float = 5
    var corruptionMaxCount = 0
    var corruptionStrength = 2
    var corruptionSeed: UInt32 = 0
    var corruptionAffectMemory = true
    var corruptionAffectGraphics = true
    var corruptionAffectAudio = true
    private(set) var activeCorruptions = 0
    var runningCorruptionSeed: UInt32 { corruptionSeed == 0 ? 0xAB3F : corruptionSeed }
    var lastCorruption: String { activeCorruptions == 0 ? "" : "Broken models" }
    func triggerCorruptionBlast() { activeCorruptions += 1 }
    func undoCorruption() { activeCorruptions = max(0, activeCorruptions - 1) }
    func clearCorruptions() { activeCorruptions = 0 }
    var speed = 1.0 { didSet { if speed != oldValue { PlayerProbe.shared.speeds.append(speed) } } }
    var currentSpeed: Double { speed }
    let diagnostics: [String: NSNumber] = [:]
    func keepNextFrame() {}
    /// Without a graphics chip the picture is what UIKit drew. PLAYER_TURNS_IN_PHOTO=1: the game turns on its side just then.
    func newStillPicture(withOverlay overlay: CGImage?, orientation: Int, longSide: Int) -> CGImage? {
        if longSide > 1000, ProcessInfo.processInfo.environment["PLAYER_TURNS_IN_PHOTO"] == "1" { interfaceOrientation = 3 }
        return overlay
    }
    /// PLAYER_NUMBERS_TEST=1: a game with 350 coins on its screen. Each tap on it costs 30.
    static let hasCoins = ProcessInfo.processInfo.environment["PLAYER_NUMBERS_TEST"] == "1"
    private var coins = 350.0 {
        didSet {
            PlayerProbe.shared.coins = coins
            guard coins != oldValue else { return }
            hunted.append((oldValue, coins))
            ruleEvents += rules.map { HVMRuleEvent(rule: $0, before: oldValue, after: coins, gift: false) }
        }
    }
    // The rule hunter: one line of the game takes the coins away.
    private var hunted: [(before: Double, after: Double)] = [], rules: [Int] = [], ruleEvents: [HVMRuleEvent] = []
    var firstRules: [[String: Any]] = []
    let strangeRules: [NSNumber] = []
    func huntRule(of identifier: Int, then: @escaping (HVMNumberAnswer) -> Void) { answer(then) { game in game.hunted = []; return HVMNumberAnswer(kind: .done, places: 1) } }
    func takeRuleClues(then: @escaping ([HVMRuleClue]) -> Void) {
        let line: [String: Any] = ["program": "Game", "line": NSNumber(value: 4097), "code": "00ff00ff00ff00ff", "skip": NSNumber(value: 0), "size": NSNumber(value: 4),
                                   "fraction": NSNumber(value: false), "scale": NSNumber(value: 1.0), "most": NSNumber(value: 30.0)]
        then(hunted.last.map { [HVMRuleClue(fit: .yes, rule: line, down: hunted.count, up: 0, before: $0.before, after: $0.after)] } ?? [])
    }
    func setRules(_ all: [[String: Any]], then: @escaping ([NSNumber]) -> Void) { rules = all.compactMap { $0["id"] as? Int }; then([]) }
    func give(toRule rule: Int, amount: Double) {}
    func takeRuleEvents() -> [HVMRuleEvent] { defer { ruleEvents = [] }; return ruleEvents }
    // Catch pictures: six colours. One that has a file of the player's is swapped.
    var pictureFolder: String?
    var screenEffect: String?
    var soundEffect: String?
    private static let colours: [UIColor] = [.systemRed, .systemGreen, .systemBlue, .systemOrange, .systemPurple, .systemTeal]
    private func drawn(_ index: Int) -> UIImage {
        UIGraphicsImageRenderer(size: CGSize(width: 64, height: 64)).image { Self.colours[index].setFill(); $0.cgContext.fillEllipse(in: CGRect(x: 4, y: 4, width: 56, height: 56)) }
    }
    func watchPictures() {}
    func collectSounds(_ enabled: Bool, then: @escaping ([Data]) -> Void) { then([]) }
    func lookAtPictures(then: @escaping ([HVMCaughtPicture]) -> Void) {
        then(Self.colours.indices.map { index in
            let mine = UIImage(contentsOfFile: (pictureFolder ?? "") + "/colour\(index).png")
            return HVMCaughtPicture(key: "colour\(index)", width: 64, height: 64, onScreen: index < 4, swapped: mine != nil, small: (mine ?? drawn(index)).cgImage)
        })
    }
    func savePicture(_ key: String, then: @escaping (Bool) -> Void) {
        guard let pictureFolder, let index = key.last?.wholeNumberValue else { return then(false) }
        try? FileManager.default.createDirectory(atPath: pictureFolder, withIntermediateDirectories: true)
        then((try? drawn(index).pngData()?.write(to: URL(filePath: pictureFolder + "/" + key + "-was.png"))) != nil)
    }
    func reloadPictures(then: @escaping (Int) -> Void) { then(1) }
    private var searches = 0, keeps = false, coinsBefore: Double?
    /// One moment later, and only while the game is paused, as the engine does it.
    private func answer(_ then: @escaping (HVMNumberAnswer) -> Void, _ work: @escaping (HVMSession) -> HVMNumberAnswer) {
        Task { @MainActor in
            for _ in 0..<50 where !isBackgrounded { try? await Task.sleep(for: .milliseconds(20)) }
            then(isBackgrounded ? work(self) : HVMNumberAnswer(kind: .notNow))
        }
    }
    func findNumber(_ value: Double, step: Double, then: @escaping (HVMNumberAnswer) -> Void) {
        answer(then) { game in
            guard abs(game.coins - value) < step else { return HVMNumberAnswer(kind: .nothing) }
            game.searches += 1
            return HVMNumberAnswer(kind: .done, places: game.searches == 1 ? 1240 : 2)
        }
    }
    func startNumberSearchOver() { searches = 0 }
    func changeNumber(to value: Double, then: @escaping (HVMNumberAnswer) -> Void) {
        answer(then) { game in
            guard value < 1_000_000 else { return HVMNumberAnswer(kind: .tooBig, most: 999_999) }
            game.coinsBefore = game.coins
            game.coins = value
            return HVMNumberAnswer(kind: .done, places: 2, identifier: 1)
        }
    }
    func listNumbers(then: @escaping ([HVMFoundNumber]) -> Void) {
        then(coinsBefore.map { [HVMFoundNumber(identifier: 1, value: coins, before: $0, held: keeps, lost: false)] } ?? [])
    }
    func setNumber(_ identifier: Int, to value: Double, then: @escaping (HVMNumberAnswer) -> Void) {
        answer(then) { game in
            guard value < 1_000_000 else { return HVMNumberAnswer(kind: .tooBig, most: 999_999) }
            game.coins = value
            return HVMNumberAnswer(kind: .done, places: 2, identifier: 1)
        }
    }
    func putNumberBack(_ identifier: Int, then: @escaping (HVMNumberAnswer) -> Void) {
        answer(then) { game in
            game.keeps = false
            game.coins = game.coinsBefore ?? game.coins
            return HVMNumberAnswer(kind: .done, places: 2, identifier: 1)
        }
    }
    func holdNumber(_ identifier: Int, on: Bool, then: @escaping (HVMNumberAnswer) -> Void) {
        answer(then) { game in game.keeps = on; return HVMNumberAnswer(kind: .done, places: 2, identifier: 1) }
    }
    func forgetNumber(_ identifier: Int) { (coinsBefore, keeps) = (nil, false) }
    private(set) var submittedPhotos: [(id: UInt64, data: Data?)] = []
    var screenSize = CGSize(width: 320, height: 480)
    var interfaceOrientation = 1
    var isBackgrounded = false
    var frameTimeP95Milliseconds = 4.2
    var framesPresented: UInt64 = 0
    let drawnScale = 1
    let hasCrashed = false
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
        // PLAYER_SIDEWAYS=1: the game asks until the phone is held sideways. iOS turns nothing while the player still opens,
        // and only the real app has the delegate through which OrientationLock asks a second time.
        if ProcessInfo.processInfo.environment["PLAYER_SIDEWAYS"] == "1" {
            Task { @MainActor [weak self] in
                for _ in 0..<20 {
                    try? await Task.sleep(for: .seconds(1))
                    let windows = UIApplication.shared.connectedScenes.compactMap { ($0 as? UIWindowScene)?.keyWindow }
                    guard let self, !windows.contains(where: { $0.bounds.width > $0.bounds.height }) else { return }
                    self.turnAround()
                }
            }
        }
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(100))
            self?.deliverFrame()
            if ProcessInfo.processInfo.environment["PLAYER_KEYINPUT_TEST"] == "1" {
                self?.publishKeyInput()
            }
        }
    }
    /// The game wants the phone held on its other side.
    func turnAround() {
        interfaceOrientation = interfaceOrientation == 3 ? 4 : 3
        deliverFrame()
    }
    func deliverFrame() {
        // Distinct framebuffer corners expose reversed orientation visually.
        let image = UIGraphicsImageRenderer(size: CGSize(width: 320, height: 480)).image { context in
            UIColor.red.setFill(); context.fill(CGRect(x: 0, y: 0, width: 160, height: 240))
            UIColor.green.setFill(); context.fill(CGRect(x: 160, y: 0, width: 160, height: 240))
            UIColor.blue.setFill(); context.fill(CGRect(x: 0, y: 240, width: 160, height: 240))
            UIColor.yellow.setFill(); context.fill(CGRect(x: 160, y: 240, width: 160, height: 240))
            guard Self.hasCoins else { return }
            UIColor.black.setFill(); context.fill(CGRect(x: 0, y: 30, width: 320, height: 50))
            let writing: [NSAttributedString.Key: Any] = [.font: UIFont.boldSystemFont(ofSize: 24), .foregroundColor: UIColor.white]
            NSString(string: "Coins \(Int(coins))").draw(at: CGPoint(x: 16, y: 40), withAttributes: writing)
            NSString(string: "Level 3").draw(at: CGPoint(x: 210, y: 40), withAttributes: writing)
        }
        PlayerProbe.shared.lastOrientation = interfaceOrientation
        framesPresented += 1
        onFrame?(image.cgImage!)
        PlayerProbe.shared.frameDelivered = true
    }
    func stopGracefully() {
        PlayerProbe.shared.stopCount += 1
        PlayerProbe.shared.lifecycle = "stopped"
        // PLAYER_SLOW_TO_CLOSE=1: the game saves and saves.
        guard ProcessInfo.processInfo.environment["PLAYER_SLOW_TO_CLOSE"] != "1" else { return }
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            self?.onExit?(0, nil)
        }
    }
    func stopNow() {
        // What a game says that falls while it is ended. The player doesn't want to hear of it.
        onExit?(-1, "The game did not finish saving")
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
        if phase == .ended, Self.hasCoins {
            if !keeps { coins -= 30 }
            deliverFrame()
        }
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
            .overlay(alignment: .leading) {
                // Not in the lower corner: the keys of "Change a number" are there.
                if HVMSession.hasCoins {
                    VStack(alignment: .leading) {
                        Text(PlayerProbe.shared.lifecycle).accessibilityIdentifier("probe-lifecycle")
                        Text(verbatim: String(format: "%g", PlayerProbe.shared.coins)).accessibilityIdentifier("probe-coins")
                        Text(verbatim: PlayerProbe.shared.speeds.map { String(format: "%g", $0) }.joined(separator: " ")).accessibilityIdentifier("probe-speeds")
                    }
                    .font(.system(size: 9)).foregroundStyle(.white).allowsHitTesting(false)
                }
            }
            .overlay(alignment: .bottomLeading) {
                if !HVMSession.hasCoins {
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
                    Button("Change Guest Orientation") { PlayerProbe.shared.session?.turnAround() }.accessibilityIdentifier("probe-rotate")
                    Button("Rotate During Touch") {
                        Task { @MainActor in
                            try? await Task.sleep(for: .seconds(2))
                            PlayerProbe.shared.session?.turnAround()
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
}

struct TweaksPage: View {
    let app: InstalledApp
    let itemQuery: String
    let delta: Double?
    var body: some View { Text(itemQuery) }
}
