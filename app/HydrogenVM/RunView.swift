import Darwin
import CoreMotion
import GameController
import SwiftUI
import UIKit

/// Owns one emulation session for the Run screen.
@Observable
@MainActor
final class RunModel {
    struct LogLine: Identifiable {
        let id: Int
        let text: String
        let level: HVMLogLevel
    }

    let app: InstalledApp
    /// The save that this session plays with: the game's own, or the one it has with mods.
    private(set) var save: GameSave
    private(set) var frame: CGImage?
    /// The engine has presented GPU frames. A game drawn only on the GPU (Android games, which
    /// have no UIKit layer over them) never delivers a `frame`, yet it is on screen.
    private(set) var gpuPresenting = false
    /// Something of the game is on screen: a composited frame or a GPU present.
    var hasPicture: Bool { frame != nil || gpuPresenting }
    /// GPU-rendered GL drawable, shown under `frame` (nil on the software renderer).
    private(set) var glLayer: CALayer?
    private(set) var screenSize = CGSize(width: 320, height: 480)
    private(set) var log: [LogLine] = []
    private(set) var running = false
    /// The guest text field that has focus, if any: the host keyboard bar is shown for it (#303).
    private(set) var keyboard: HVMTextInputRequest?
    var photoPicker: GamePhotoRequest?
    var documentPicker: HVMDocumentPickerRequest?
    /// The video the game is playing, shown over the game picture.
    private(set) var movie: GameMovieRequest?
    private(set) var fps = 0
    private(set) var orientation = GuestOrientation.portrait
    private(set) var activity = PlayerActivity()
    private(set) var frameTimeP95 = 0.0
    /// Counts up every second. The page looks at the game's picture again then (its layer may have another size, the blurred
    /// bars may still show the picture before), but not at the controls.
    private(set) var pictureLooks = 0
    var volume: Double = 1 { didSet { session?.outputVolume = Float(volume) } }
    /// How loud the game's music and effects are beside each other. Kept for this game by the functions below and not by a
    /// `didSet`: in an @Observable class that also runs in `init`, and SwiftUI makes a RunModel whenever it looks at the page
    /// that shows the game. A setting that changes there has it look again, without end.
    private(set) var musicLevel = 1.0
    private(set) var effectLevel = 1.0
    func setMusicLevel(_ value: Double) {
        musicLevel = value
        session?.musicLevel = Float(value)
        UserDefaults.standard.set(value, forKey: PlaySettings.key(.musicLevel, app.info.bundleIdentifier))
    }
    func setEffectLevel(_ value: Double) {
        effectLevel = value
        session?.effectLevel = Float(value)
        UserDefaults.standard.set(value, forKey: PlaySettings.key(.effectLevel, app.info.bundleIdentifier))
    }
    /// Slow motion and fast forward. Kept nowhere: the next start is at the game's own speed.
    var speed = GameSpeed() { didSet { if speed.now != oldValue.now { applySpeed() } } }
    /// The speed that this phone reaches, when that is less than was asked for.
    private(set) var slowedSpeed: Double?
    private(set) var finger: HelpingFinger
    @ObservationIgnored private var fingerTask: Task<Void, Never>?
    /// How the player turned the picture with the button in the controls.
    @ObservationIgnored var turned: GuestOrientation?
    /// The player listens to something else, so the game's own music is silent.
    private(set) var otherMusicPlays = false
    /// The game sends one finished stream of sound, in which nobody can tell the music from the rest.
    private(set) var mixesItsSound = false
    /// Achievements and notices that wait to be shown; the first one is on the screen.
    private(set) var trophies: [TrophyNews] = []
    let clips = ClipRecorder()
    @ObservationIgnored private let haptics = GameHaptics()
    // A movie shown before the game's first frame still takes touches (a tap to skip it).
    var inputEnabled: Bool { running && (hasPicture || movie != nil) && !closing && activity.acceptsInput }
    @ObservationIgnored private var activityTimer: Timer?
    @ObservationIgnored private var activeTouches: [Int: CGPoint] = [:]
    var controllerLayout: VirtualControllerLayout {
        didSet {
            var previous = oldValue
            previous.enabled = controllerLayout.enabled
            if previous == controllerLayout {
                VirtualControllerLayout.setEnabled(controllerLayout.enabled, bundleID: app.info.bundleIdentifier)
            } else {
                controllerLayout.save(bundleID: app.info.bundleIdentifier)
            }
            syncVirtualController()
        }
    }
    @ObservationIgnored private var virtualController: VirtualControllerCoordinator?

    private func cancelActiveTouches() {
        virtualController?.releaseAllInputs()
        for (finger, point) in activeTouches {
            session?.touch(.cancelled, x: Float(point.x), y: Float(point.y), finger: UInt(finger))
        }
        if let index = trace?.finger { _ = trace?.finish(index, cancelled: true) }
        activeTouches.removeAll()
    }

    /// A game that is paused or put away is at its own speed, so that it saves without delay and finds no time gone when it
    /// comes back.
    private func applySpeed() {
        guard let session else { return }
        let wanted = running && !closing && activity.acceptsInput ? min(max(speed.now * (play.bridge.slowing ? 0.5 : 1), GameSpeed.choices[0]), GameSpeed.choices.last!) : 1
        if session.speed != wanted { session.speed = wanted }
    }

    var corruptionEnabled: Bool { session?.corruptionEnabled ?? false }
    var activeCorruptions: Int { session?.activeCorruptions ?? 0 }
    func triggerCorruptionBlast() { session?.triggerCorruptionBlast() }
    func clearCorruptions() { session?.clearCorruptions() }
    func undoCorruption() { session?.undoCorruption() }
    var lastCorruption: String { session?.lastCorruption ?? "" }
    var corruptionCode: String { PlaySettings.corruptCode(session?.runningCorruptionSeed ?? 0) }

    func setFinger(_ next: HelpingFinger) {
        let changed = next.mode != finger.mode || next.spot != finger.spot
        if finger.letsGo(for: next), let down = activeTouches[HelpingFinger.index] { touch(.ended, at: down, finger: HelpingFinger.index) }
        finger = next
        if changed { finger.save(app.info.bundleIdentifier) }
        guard fingerTask == nil, finger.works else { return }
        fingerTask = Task { [weak self] in
            while !Task.isCancelled, let seconds = self?.moveFinger() { try? await Task.sleep(for: .seconds(seconds)) }
        }
    }
    func pressFinger(_ button: ToolButton) {
        var next = finger
        next.button = button
        setFinger(next)
    }
    /// The next move of the helping finger. nil: it has nothing left to do.
    private func moveFinger() -> Double? {
        let down = activeTouches[HelpingFinger.index]
        let step = finger.next(isDown: down != nil, speed: session?.currentSpeed ?? 1)
        switch step.move {
        case .press:
            if let spot = finger.spot { touch(.began, at: spot.guestPoint(guestSize: screenSize, orientation: turned ?? orientation), finger: HelpingFinger.index) }
        case .lift:
            if let down { touch(.ended, at: down, finger: HelpingFinger.index) }
        case .wait: break
        }
        if finger.works, running { return step.seconds }
        fingerTask = nil
        return nil
    }

    func togglePause() {
        guard running, !closing else { return }
        cancelActiveTouches()
        activity.userPaused.toggle()
        reconcileActivity()
        syncVirtualController()
        if !activity.userPaused { refreshMoment() }
        if activity.userPaused, UserDefaults.standard.bool(forKey: "museum.auto." + app.info.bundleIdentifier) {
            Task { [weak self] in
                guard let self, self.activity.userPaused, !self.catcher.isBusy else { return }
                await self.catcher.look()
                guard self.activity.userPaused else { return }
                await self.catcher.keepInMuseum()
            }
        } else if !activity.userPaused { catcher.stop() }
    }

    @ObservationIgnored private var nextCollection = Date.distantPast
    @ObservationIgnored private var collecting = false
    @ObservationIgnored private var audioEnabled = false
    private func collectMuseum(_ game: HVMSession, finish: Bool = false) {
        let id = app.info.bundleIdentifier
        let enabled = !finish && UserDefaults.standard.bool(forKey: "museum.auto." + id)
        guard enabled || audioEnabled else { return }
        guard finish || !collecting && Date() >= nextCollection else { return }
        nextCollection = Date().addingTimeInterval(6)
        audioEnabled = enabled
        collecting = true
        game.collectSounds(enabled) { [weak self] clips in
            self?.collecting = false
            if !clips.isEmpty { Task.detached(priority: .utility) { MuseumClips.keep(clips, game: id) } }
        }
    }

    @ObservationIgnored private var leaves = false
    /// To Android's home screen: the game keeps its place and waits, as on a phone.
    func putAway() {
        guard running, !closing, !activity.putAway, !leaves else { return }
        cancelActiveTouches()
        leaves = true
        // A game that waits draws nothing, so its picture comes first.
        takePicture { [weak self] in
            guard let self, self.leaves else { return }
            AndroidPhone.keep(self.save.picture, of: self.app.info.bundleIdentifier)
            self.activity.putAway = true
            self.reconcileActivity()
        }
    }
    func comeBack() {
        leaves = false
        activity.putAway = false
        reconcileActivity()
    }

    private func reconcileActivity() {
        guard let session else { return }
        guard !closing else { return }
        // As Android does it: the game that waits saves and ends before iOS ends the whole app.
        if activity.putAway, running, FreeMemory.now < 160 << 20 { return stop() }
        // On a copy: a change in place always counts as one, and this runs ten times a second. The whole page was made anew
        // each time, also under a finger that was just choosing something in the controls.
        var next = activity
        let command = next.reconcile(ready: hasPicture, backgrounded: session.isBackgrounded, running: running)
        if next.phase != activity.phase { activity = next }
        switch command {
        case .background: session.enterBackground(); stopSensors(); haptics.stop()
        case .foreground: session.enterForeground()
        case nil: break
        }
        if inputEnabled && !motion.isAccelerometerActive { startSensors() }
        play.bridge.syncLocal(playing: inputEnabled)
        if inputEnabled { play.pass(); collectMuseum(session) }
        applySpeed()
        syncVirtualController()
    }

    var crashReport: String?
    var savedCrash: CrashReport?
    var reportSaveError: String?
    var safeModeRetryOffer: String?
    @ObservationIgnored private var retryReport: CrashReport?
    @ObservationIgnored private var retryAfter: TimeInterval?
    @ObservationIgnored private var retryTask: Task<Void, Never>?
    @ObservationIgnored private var sessionStartTime: Date?
    /// Names of the mods this session runs with; a problem report says so.
    @ObservationIgnored private var activeMods: [String] = []
    @ObservationIgnored private var activeFallback: String?
    @ObservationIgnored private var triedFallbackThisRun = false
    @ObservationIgnored private var lastKeepGoing = false
    @ObservationIgnored private var memoryTimer: Timer?
    @ObservationIgnored private var memorySamples: [[String: Any]] = []
    var exitMessage: String?
    @ObservationIgnored private var triesAndroidNext = false
    /// Set when the session ended because the user pressed Stop.
    private(set) var finished = false
    /// The app was asked to close and is saving.
    private(set) var closing = false
    @ObservationIgnored private var userStopped = false
    @ObservationIgnored private var lifecycleObservers: [NSObjectProtocol] = []
    @ObservationIgnored private var backgroundTask: UIBackgroundTaskIdentifier = .invalid

    @ObservationIgnored private var session: HVMSession?
    @ObservationIgnored private let motion = CMMotionManager()
    @ObservationIgnored private var nextLogID = 0
    @ObservationIgnored private var frameCount = 0
    @ObservationIgnored private var lastPresented: UInt64 = 0
    /// "Enhance for me", while it still finds out what suits this game.
    @ObservationIgnored private var enhancement: Enhancement?
    /// The settings that this visit began with, and how large the engine then drew the game.
    @ObservationIgnored private var setup = Enhancement.Setup()
    @ObservationIgnored private var drawnScale = 0
    @ObservationIgnored private var meter = PictureMeter()
    @ObservationIgnored private var fpsTimer: Timer?

    init(app: InstalledApp) {
        self.app = app
        let choice = PlaySettings.choice(app.info.bundleIdentifier)
        self.save = app.save
        self.controllerLayout = VirtualControllerLayout.load(bundleID: app.info.bundleIdentifier)
        self.musicLevel = choice.musicLevel
        self.effectLevel = choice.effectLevel
        self.finger = HelpingFinger.load(app.info.bundleIdentifier)
        play = PlayDirector(game: app.info.bundleIdentifier)
        catcher = PictureHunter(game: app.info.bundleIdentifier)
    }

    /// CI hook: HVM_AUTORUN=<bundle id> launches that app at startup (see LibraryView);
    /// in that mode the guest log is mirrored to stdout and HVM_AUTOTAP="x,y@t;x,y@t"
    /// taps the screen t seconds after the first frame.
    static let automation = ProcessInfo.processInfo.environment["HVM_AUTORUN"] != nil
    @ObservationIgnored private var tapsScheduled = false

    /// Unbuffered write to stdout (captured by `simctl launch --console-pty`).
    nonisolated static func console(_ line: String) {
        FileHandle.standardOutput.write(Data((line + "\n").utf8))
    }

    private func scheduleAutoTaps() {
        guard Self.automation, !tapsScheduled,
              let spec = ProcessInfo.processInfo.environment["HVM_AUTOTAP"], !spec.isEmpty else { return }
        tapsScheduled = true
        for item in spec.split(separator: ";") {
            let parts = item.split(separator: "@")
            let xy = parts.first?.split(separator: ",").compactMap { Double($0) } ?? []
            guard xy.count == 2, parts.count == 2, let t = Double(parts[1]) else { continue }
            let p = CGPoint(x: xy[0], y: xy[1])
            Task { @MainActor [weak self] in
                try? await Task.sleep(for: .seconds(t))
                Self.console("[autotap] \(p.x),\(p.y)")
                self?.touch(.began, at: p, finger: 0)
                try? await Task.sleep(for: .milliseconds(50))
                self?.touch(.ended, at: p, finger: 0)
            }
        }
    }

    func finishDocument(_ path: String?, requestId: UInt64) {
        guard running, !closing, documentPicker?.requestId == requestId else { return }
        session?.submitDocument(path, requestId: requestId)
    }

    func finishPhoto(_ data: Data?, requestId: UInt64) {
        guard running, !closing, photoPicker?.id == requestId else { return }
        session?.submitPhoto(data, requestId: requestId)
    }

    /// The video ended, could not be played, or was taken down: the game moves on.
    func finishMovie(requestId: UInt64) {
        guard movie?.id == requestId else { return }
        movie = nil
        session?.movieFinished(requestId)
    }

    /// Runs on the game's thread, so it is made outside the main actor. A backup that fails (no storage
    /// left) is no reason not to play: it is only written to the console.
    private nonisolated static func prepare(_ mods: ModStore, backingUp save: GameSave?) -> @Sendable () -> Void {
        {
            mods.removeOldCopies()
            guard let save else { return }
            do { try SaveBackup.automatic(of: save) }
            catch { console("[backup] automatic backup failed: \(error.localizedDescription)") }
        }
    }

    private nonisolated static func prepare(_ mods: ModStore, copying own: GameSave, into saves: PlayerSaves) -> @Sendable () -> Void {
        {
            mods.removeOldCopies()
            do { try saves.fillGlitched(from: own) }
            catch { console("[corruption] the save couldn't be copied, so the game begins anew: \(error.localizedDescription)") }
        }
    }

    /// Runs on the game's thread too. The screen may be gone by then.
    private nonisolated static func release(_ modded: ModStore.Launch?, _ save: GameSave) -> @Sendable () -> Void {
        {
            ModStore.ended(modded)
            PlayerSaves.ended(save)
        }
    }

    // MARK: Photo mode

    /// The game as it was when the controls opened. A paused game draws nothing, so this is the picture that there is.
    @ObservationIgnored private var moment: (picture: Still, told: GuestOrientation)?
    @ObservationIgnored private var hasControls = false
    /// What is on photo mode's page. The game waits meanwhile.
    private(set) var photo: Still?
    @ObservationIgnored private var pausedForPhoto = false

    /// False: nothing was drawn yet since the controls opened.
    func openPhoto() -> Bool {
        guard photo == nil else { return true }
        photo = uprightMoment
        guard photo != nil else { return false }
        pausedForPhoto = running && !closing && !activity.userPaused
        if pausedForPhoto { togglePause() }
        return true
    }
    func closePhoto() {
        photo = nil
        if pausedForPhoto, activity.userPaused { togglePause() }
        pausedForPhoto = false
    }
    private var uprightMoment: Still? {
        guard let moment else { return nil }
        let turns = moment.told.photoTurns(chosen: turned)
        return turns == 0 ? moment.picture : moment.picture.turned(turns)
    }
    /// The controls closed. A paused game keeps its moment: there is no other until it goes on.
    func controlsClosed() {
        hasControls = false
        clips.letGo()
        if !activity.userPaused, !opensNumbers, !opensPage { moment = nil }
    }
    /// The game went on after a pause: with the controls still open, this is the moment for the next photo.
    private func refreshMoment() {
        if hasControls { takePicture(.asPhoto) } else { moment = nil }
    }

    // MARK: Change a number

    let numbers = NumberHunter()
    /// Live tweaks for the current game.
    let play: PlayDirector
    let catcher: PictureHunter
    /// The page is open, and the game waits meanwhile.
    private(set) var changesNumbers = false
    @ObservationIgnored private var opensNumbers = false
    @ObservationIgnored private var pausedForNumbers = false

    /// With a picture of the game as it is now. A paused game draws none, so then it's the one that there is.
    func openNumbers() {
        guard running, !closing, !changesNumbers, !opensNumbers, !opensPage, page == nil, photo == nil else { return }
        guard !activity.userPaused else { return showNumbers() }
        opensNumbers = true
        moment = nil
        takePicture(.forNumbers) { [weak self, weak game = session] in
            guard let self, self.session === game else { return }   // another try of the game began meanwhile
            if self.running, !self.closing { self.showNumbers() }
            self.opensNumbers = false
        }
    }
    private func showNumbers() {
        numbers.opened(with: uprightMoment)
        changesNumbers = true
        pausedForNumbers = !activity.userPaused
        if pausedForNumbers { togglePause() }
    }
    func closeNumbers() {
        changesNumbers = false
        if pausedForNumbers, activity.userPaused { togglePause() }
        pausedForNumbers = false
    }

    // MARK: Rules and pictures

    /// A page over the game, which waits meanwhile.
    enum PlayPage { case tweaks, pictures }
    private(set) var page: PlayPage?
    @ObservationIgnored private var pausedForPage = false
    @ObservationIgnored private var opensPage = false

    private(set) var trace: ActionTrace?
    private(set) var tracedSpot: NormalizedTargetPoint?
    private(set) var previousSpots: [NumberSpot] = []
    private var tracingID = UUID()
    private(set) var guidedValue: NumberSpot?
    private(set) var guidedArea: CGRect?
    private(set) var traceMessage = ""
    private(set) var preparingTrace = false

    func beginGuidedTrace(_ spot: NumberSpot, area: CGRect) async {
        guard page == .tweaks, canTrace, !numbers.isBusy, !preparingTrace, numbers.hunt.step == .ask else { return }
        preparingTrace = true
        defer { preparingTrace = false }
        cancelTrace()
        let token = tracingID
        numbers.choose(spot)
        await numbers.search()
        guard token == tracingID, page == .tweaks else { return }
        guard numbers.hunt.step == .play else {
            traceMessage = numbers.hunt.note?.text ?? numbers.hunt.hint(hasPicture: true)
            return
        }
        guidedValue = spot
        guidedArea = area
        await repeatGuidedTrace()
    }

    func repeatGuidedTrace() async {
        guard !play.isHunting, let area = guidedArea, let spot = guidedValue, canTrace, page == .tweaks else { return }
        let token = tracingID
        if numbers.hunt.places > 0 && numbers.hunt.places <= 16 {
            let problem = await play.startHunt(of: 0, name: "Counter " + spot.number.text)
            guard token == tracingID, page == .tweaks else { return }
            if let problem { traceMessage = problem; return }
        }
        numbers.moreRounds()
        previousSpots = numbers.spots
        tracedSpot = nil
        traceMessage = ""
        trace = ActionTrace(area: area, facing: turned ?? orientation)
        pausedForPage = true
        closePage()
    }

    func evaluateTrace() async {
        let token = tracingID
        await play.takeClues()
        guard token == tracingID, page == .tweaks, let spot = guidedValue, tracedSpot != nil else { return }
        await numbers.waitForReading()
        guard token == tracingID, page == .tweaks, !Task.isCancelled else { return }
        if case .found = play.hunt {
            numbers.startOver()
            cancelTrace()
            return
        }
        if case .nothing = play.hunt { play.endHunt() }
        var readings = numbers.spots
        if !spot.place.isEmpty, spot.later(in: readings) == nil, let picture = numbers.picture {
            let area = spot.place.insetBy(dx: -0.04, dy: -0.018)
            readings = await NumberReader.shared.read(picture, part: area)
            guard token == tracingID, page == .tweaks, !Task.isCancelled else { return }
        }
        guard !spot.place.isEmpty, let next = spot.observedChange(in: readings) else {
            traceMessage = "No clear change at that position. Repeat the action or enter the current value manually."
            return
        }
        await refineGuidedTrace(next)
    }

    func refineGuidedTrace(_ next: NumberSpot) async {
        guard let spot = guidedValue, !numbers.isBusy, canTrace, page == .tweaks else { return }
        let token = tracingID
        numbers.moreRounds()
        numbers.huntReturned()
        numbers.choose(next)
        await numbers.search()
        guard token == tracingID, page == .tweaks else { return }
        if numbers.hunt.note != nil {
            if numbers.hunt.step == .ask { cancelTrace() }
            traceMessage = numbers.hunt.note?.text ?? numbers.hunt.hint(hasPicture: true)
        } else {
            guidedValue = next
            traceMessage = spot.number.text + " → " + next.number.text + " · " + String(numbers.hunt.places) + " possible locations"
        }
    }

    func stopGuidedTrace() {
        if guidedValue != nil { numbers.startOver() }
        cancelTrace()
    }
    var canTrace: Bool { session?.allowInternet == false }

    func cancelTrace() {
        tracingID = UUID()
        guidedValue = nil
        guidedArea = nil
        traceMessage = ""
        trace = nil
        tracedSpot = nil
        previousSpots = []
    }

    func startTrace(_ area: CGRect) {
        guard canTrace, page == .tweaks, !numbers.isReading else { return }
        cancelTrace()
        previousSpots = numbers.spots
        trace = ActionTrace(area: area, facing: turned ?? orientation)
        pausedForPage = true
        closePage()
    }

    private func observeTouch(_ phase: HVMTouchPhase, at point: CGPoint, index: Int) {
        guard let facing = trace?.facing else { return }
        guard canTrace, facing == (turned ?? orientation) else { cancelTrace(); return }
        if phase == .began { trace?.begin(index, at: point, size: screenSize) }
        guard phase == .ended || phase == .cancelled,
              let spot = trace?.finish(index, cancelled: phase == .cancelled) else { return }
        trace = nil
        tracedSpot = spot
        let id = tracingID
        Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(600))
            guard let self, self.tracingID == id, self.inputEnabled, !self.hasControls,
                  facing == (self.turned ?? self.orientation) else { return }
            self.open(.tweaks)
        }
    }

    func useTrace(_ mode: HelpingFinger.Mode) {
        guard canTrace, let spot = tracedSpot else { return }
        var next = finger
        next.mode = mode
        next.spot = spot
        next.button = ToolButton()
        setFinger(next)
        cancelTrace()
        closePage()
    }

    func open(_ next: PlayPage) {
        guard running, !closing, !changesNumbers, !opensNumbers, !opensPage, page == nil, photo == nil else { return }
        guard !activity.userPaused else { return show(next) }
        if next == .tweaks {
            opensPage = true
            moment = nil
            takePicture(.forNumbers) { [weak self, weak game = session] in
                guard let self, self.session === game else { return }
                self.opensPage = false
                if self.running, !self.closing { self.show(.tweaks) }
            }
            return
        }
        // What the game draws with in the next moment is what is on the screen.
        opensPage = true
        session?.watchPictures()
        Task { [weak self, weak game = session] in
            try? await Task.sleep(for: .milliseconds(500))
            guard let self, self.session === game else { return }
            self.opensPage = false
            if self.running, !self.closing, self.page == nil, !self.changesNumbers { self.show(next) }
        }
    }
    private func show(_ next: PlayPage) {
        page = next
        pausedForPage = !activity.userPaused
        if pausedForPage { togglePause() }
        if next == .pictures { Task { await catcher.look() } }
        else { numbers.opened(with: uprightMoment) }
    }

    // Hand off the existing paused frame without resuming between the two tools.
    func captureValue(_ spot: NumberSpot?) {
        cancelTrace()
        if let spot { numbers.choose(spot) }
        pausedForNumbers = pausedForPage
        pausedForPage = false
        page = nil
        changesNumbers = true
    }
    func closePage() {
        page = nil
        if pausedForPage, activity.userPaused { togglePause() }
        pausedForPage = false
    }
    /// From "Change a number": the game goes on, and the engine looks what changes it.
    func hunt(_ id: Int, name: String) async -> String? {
        if let problem = await play.startHunt(of: id, name: name) { return problem }
        numbers.startOver()
        pausedForNumbers = true
        closeNumbers()
        return nil
    }

    // MARK: The play diary

    /// Written down every minute, and at the end.
    @ObservationIgnored private var visit: Visit?
    @ObservationIgnored private var visitBegun = 0
    private func played(_ seconds: Double) {
        guard visit != nil else { return }
        visit!.seconds += seconds
        if visit!.seconds.truncatingRemainder(dividingBy: 60) < seconds { noteVisit() }
    }
    private func noteVisit() {
        guard DiaryFile.isOn, let visit else { return }
        let begun = visitBegun
        Task.detached(priority: .utility) {
            do { try DiaryFile.usual.note(visit, since: begun) } catch { Self.console("[diary] \(error.localizedDescription)") }
        }
    }

    // MARK: A picture of the game, for its save

    /// Has the game's next frame copied and keeps it with the save: what the pages show, and what a backup is known by.
    /// `then` comes when that is done, or when no frame came: a paused game draws none.
    /// `asPhoto`: as large as it is, for photo mode too. Next to a game that fills the memory, it is a smaller one.
    func takePicture(_ use: PictureUse = .forSave, then: @escaping @MainActor () -> Void = {}) {
        guard let session, hasPicture else { return then() }
        session.keepNextFrame()
        let overlay = frame, save = save, isMoment = use != .forSave
        let longSide = use == .forSave ? Self.pictureSide : use == .asPhoto && FreeMemory.now > 400 << 20 ? 4096 : 2048
        Task {
            for _ in 0..<(isMoment ? 50 : 12) {   // a game that was paused takes a moment to draw again
                try? await Task.sleep(for: .milliseconds(20))
                let told = GuestOrientation(rawValue: session.interfaceOrientation) ?? orientation   // once: the game may turn at any time
                guard let picture = session.newStillPicture(withOverlay: overlay, orientation: told.rawValue, longSide: longSide) else { continue }
                if isMoment, hasControls || opensNumbers || opensPage { moment = (Still(image: picture), told) }
                // A save that is being deleted would come back as a folder with only this in it.
                guard PlayerSaves.started(save) else { break }
                // Waited for: the page behind the game looks at the picture as soon as the game has ended.
                await Task.detached(priority: .userInitiated) {
                    Self.keep(picture, of: save)
                    PlayerSaves.ended(save)
                }.value
                break
            }
            then()
        }
    }

    enum PictureUse { case forSave, asPhoto, forNumbers }
    /// The longer side of the picture that is kept with a save.
    private nonisolated static let pictureSide = 640
    private nonisolated static func keep(_ picture: CGImage, of save: GameSave) {
        let whole = UIImage(cgImage: picture), much = CGFloat(pictureSide) / max(whole.size.width, whole.size.height)
        let small = much < 1 ? whole.preparingThumbnail(of: CGSize(width: whole.size.width * much, height: whole.size.height * much)) ?? whole : whole
        guard let data = small.jpegData(compressionQuality: 0.8) else { return }
        try? FileManager.default.createDirectory(at: save.picture.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? data.write(to: save.picture, options: .atomic)
    }

    private func show(_ news: TrophyNews) {
        trophies.append(news)
        guard trophies.count == 1 else { return }
        AccessibilityNotification.Announcement("\(news.title). \(news.message)").post()
        Task { [weak self] in
            while let self, let first = self.trophies.first {
                try? await Task.sleep(for: .seconds(3.5))
                if self.trophies.first?.id == first.id { self.trophies.removeFirst() }
                try? await Task.sleep(for: .milliseconds(400))
            }
        }
    }

    func start(keepGoing: Bool, detailedRecording: Bool = false) {
        guard session == nil else { return }
        lastKeepGoing = keepGoing
        sessionStartTime = Date()
        visit = Visit(game: app.info.bundleIdentifier, title: app.title, start: Date(), seconds: 0)
        visitBegun = DiaryFile.usual.begin(app.info.bundleIdentifier)
        speed = GameSpeed()
        play.bridge.reloadVisitor()
        finger.button = ToolButton()
        moment = nil
        let fallback = activeFallback ?? Self.compatFallback(for: app.info.bundleIdentifier)
        activeFallback = fallback
        // With mods on, the modded copy of the game runs, with saves of its own.
        let store = app.modStore
        let modded = store.start()
        let player = modded == nil ? app.saves.startCurrent() : app.saves.current
        let own = modded?.save ?? player.save
        if modded != nil { PlayerSaves.started(own) }
        // Corruption Mode never touches a real save: it gets a copy of its own.
        let glitches = PlaySettings.choice(app.info.bundleIdentifier).corruptEnabled
        save = glitches ? app.saves.glitched : own
        let s = HVMSession(bundlePath: modded?.bundle.path(percentEncoded: false) ?? app.info.bundlePath,
                           homePath: save.home.path(percentEncoded: false))
        cancelTrace()
        numbers.reset(for: s)
        opensNumbers = false
        play.begin(s)
        play.bridge.primary = s
        catcher.session = s
        (page, opensPage, pausedForPage) = (nil, false, false)
        activeMods = modded?.mods ?? []
        if !activeMods.isEmpty { append("[mods] on: \(activeMods.joined(separator: ", "))", .info) }
        else if store.needsRebuild { append("[mods] off: the game changed since they were applied", .info) }
        let prepare = glitches ? Self.prepare(store, copying: own, into: app.saves) : Self.prepare(store, backingUp: SaveBackup.automaticIsOn ? own : nil)
        s.beforeLaunch = prepare
        if app.info.isAndroid, let android = AndroidPhone.archive, PlaySettings.runsOnAndroid(app.info.bundleIdentifier) {
            s.androidSystem = AndroidPhone.systemPath
            s.beforeLaunch = {
                prepare()
                do { try AndroidPhone.install(android) }
                catch { Self.console("[android] the system couldn't be unpacked: \(error.localizedDescription)") }
            }
            append("[android] on Android's own framework", .info)
        }
        s.afterExit = Self.release(modded, own)
        let id = app.info.bundleIdentifier, choice = PlaySettings.choice(id)
        enhancement = Enhancement.valid(id)
        setup = Enhancement.current(id)
        drawnScale = 0
        meter = PictureMeter()
        s.clockShiftSeconds = GameDate.seconds(choice.dateDays)
        s.language = choice.language.isEmpty ? nil : choice.language
        s.tabletVersion = choice.tabletVersion && app.info.hasTabletVersion
        if choice.trophies, !glitches {
            s.trophyFile = save.trophies.path(percentEncoded: false)
            s.playerName = player.isFirst && player.name == PlayerSaves.firstName ? "Player" : player.name
        }
        s.musicLevel = Float(musicLevel)
        s.effectLevel = Float(effectLevel)
        if choice.vibration {
            s.onVibrate = { [weak self] vibration in
                MainActor.assumeIsolated {
                    guard let self, self.running, !self.closing, !self.activity.userPaused else { return }
                    self.haptics.play(vibration)
                }
            }
        }
        s.onTrophy = { [weak self] title, message, achievement in
            MainActor.assumeIsolated {
                self?.show(TrophyNews(title: title, message: message, isAchievement: achievement))
            }
        }
        s.keepGoing = keepGoing
        s.playSession = true
        s.detailedRecording = detailedRecording
        // GPU rendering unless the player turned it off for this game (or, from
        // older builds, for every game).
        s.useGPU = !Self.softwareRendering(for: app.info.bundleIdentifier)
        s.gles1Emulate = s.useGPU && choice.gles1Emulate
        s.allowInternet = Self.allowsInternet(for: app.info.bundleIdentifier)
        s.unlockFrameRate = Self.unlocksFrameRate(for: app.info.bundleIdentifier)
        if Self.higherResolution(for: app.info.bundleIdentifier) {
            s.resolutionScale = choice.scale
            let native = UIScreen.main.nativeBounds.size
            s.displayShortSidePixels = Int(min(native.width, native.height))
        }
        s.sharpPicture = choice.sharp2D
        s.look = choice.look.rawValue
        s.corruptionEnabled = choice.corruptEnabled
        s.corruptionIntervalSeconds = Float(choice.corruptInterval)
        s.corruptionMaxCount = choice.corruptLimit
        s.corruptionAffectMemory = choice.corruptMemory
        s.corruptionAffectGraphics = choice.corruptGraphics
        s.corruptionAffectAudio = choice.corruptAudio
        s.corruptionStrength = choice.corruptStrength
        s.corruptionSeed = PlaySettings.corruptSeed(choice.corruptCode) ?? 0
        if choice.sharp2D || choice.look != .none {
            let native = UIScreen.main.nativeBounds.size
            s.displayShortSidePixels = Int(min(native.width, native.height))
        }
        s.useBlockCache = Self.usesFastLaunchCache(for: app.info.bundleIdentifier)
        if let fallback {
            s.safeModeFallback = fallback
            switch fallback {
            case "gles1-emulation": s.gles1Emulate = true
            case "frame-rate-cap": s.unlockFrameRate = false
            case "internet-off": s.allowInternet = false
            case "reduced-texture-resolution": s.maxTextureSize = 1024
            case "extra-memory-headroom": s.memoryBudgetBytes = 2048 * 1024 * 1024
            default: break
            }
        }
        // Taller guest screen and safe-area insets, per game; both are cleared when off.
        let display = UIScreen.main.bounds.size
        let scene = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
            .first { $0.keyWindow != nil }
        let inset = scene?.keyWindow?.safeAreaInsets ?? .zero
        let hostOrientation = scene.flatMap { GuestOrientation(rawValue: $0.effectiveGeometry.interfaceOrientation.rawValue) }
        let portraitInsets = hostOrientation.map {
            GuestScreenSettings.portraitInsets(top: inset.top, left: inset.left, bottom: inset.bottom, right: inset.right, host: $0)
        } ?? (top: 0, left: 0, bottom: 0, right: 0)
        GuestScreenSettings.apply(bundleID: app.info.bundleIdentifier, display: display,
                                  insets: portraitInsets,
                                  orientation: .portrait) { name, value in
            if app.info.isAndroid && name == GuestScreenSettings.heightVariable {
                s.androidScreenHeight = Int(value ?? "") ?? 0
            }
            if let value { setenv(name, value, 1) } else { unsetenv(name) }
        }
        if app.info.isAndroid, AndroidPhone.isIncluded { s.androidNotices = AndroidPhone.notices }
        // The bridge delivers every callback on the main queue.
        s.onTextInput = { [weak self] request in
            MainActor.assumeIsolated { if let self { self.keyboard = request.active && !self.closing ? request : nil } }
        }
        s.onDocumentPicker = { [weak self] request in
            MainActor.assumeIsolated {
                guard let self, self.running, !self.closing else { return }
                if request.active { self.documentPicker = request }
                else if self.documentPicker?.requestId == request.requestId { self.documentPicker = nil }
            }
        }
        s.onPhotoPicker = { [weak self] request in
            MainActor.assumeIsolated {
                guard let self, self.running, !self.closing else { return }
                if request.active { self.photoPicker = GamePhotoRequest(id: request.requestId) }
                else if self.photoPicker?.id == request.requestId { self.photoPicker = nil }
            }
        }
        s.onMovie = { [weak self] request in
            MainActor.assumeIsolated {
                guard let self, self.running, !self.closing else { return }
                if request.active { self.movie = GameMovieRequest(id: request.requestId, url: URL(fileURLWithPath: request.path)) }
                else if self.movie?.id == request.requestId { self.movie = nil }
            }
        }
        s.onFrame = { [weak self] image in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.frame = image
                self.orientation = GuestOrientation(rawValue: self.session?.interfaceOrientation ?? 1) ?? .portrait
                self.frameCount += 1
                self.scheduleAutoTaps()
                if let size = self.session?.screenSize, size != self.screenSize { self.screenSize = size }
                self.syncVirtualController()
            }
        }
        s.onGLLayer = { [weak self] layer in
            MainActor.assumeIsolated {
                Self.console("[gpu] GL layer \(layer.map { "\($0.bounds.size)" } ?? "removed")")
                self?.glLayer = layer
                self?.pictureLooks += 1   // it can be the same layer with another size
                self?.syncOrientation()
            }
        }
        s.onLog = { [weak self] line, level in
            MainActor.assumeIsolated { self?.append(line, level) }
        }
        s.onExit = { [weak self] code, crash in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.play.bridge.stop()
                self.keyboard = nil
                self.photoPicker = nil
                self.documentPicker = nil
                self.movie = nil
                self.running = false
                self.closing = false
                self.changesNumbers = false
                self.page = nil
                self.noteVisit()
                self.visit = nil
                self.cancelActiveTouches()
                self.virtualController?.disconnect()
                self.stopSensors()
                self.haptics.end()
                self.clips.stop()
                self.activityTimer?.invalidate()
                self.fpsTimer?.invalidate()
                self.reconcileActivity()
                UIApplication.shared.isIdleTimerDisabled = false
                if Self.automation {
                    Self.console("[hvm-exit] status=\(code)\(crash.map { " crash:\n" + $0 } ?? "")")
                }
                self.endBackgroundTask()
                self.memoryTimer?.invalidate()
                self.noteAndroid(crashed: crash != nil)
                // Some games crash whenever they close, whatever their picture is. What the player saw until then counts.
                self.enhance(crashed: crash != nil && !self.userStopped)
                if let crash {
                    var fields = self.session?.crashBundle.flatMap { $0.data(using: .utf8) }
                        .flatMap { try? JSONSerialization.jsonObject(with: $0) } as? [String: Any] ?? [:]
                    fields["summary"] = fields["summary"] ?? crash.components(separatedBy: "\n").first
                    fields["report"] = crash
                    // The issue composer only gets the first 1000 characters of the JSON.
                    // Include the offline guest's last request number without dumping its payload.
                    if self.app.info.bundleIdentifier == "com.hydrogenvm.clashroyale.guestdev" {
                        let marker = "GuestOffline: outgoing kind="
                        for line in self.log.reversed() {
                            guard let range = line.text.range(of: marker),
                                  let kind = UInt16(line.text[range.upperBound...].prefix(while: { $0.isNumber })) else { continue }
                            fields["appLastOfflineRequest"] = Int(kind)
                            break
                        }
                    }
                    fields["bundleId"] = self.app.info.bundleIdentifier
                    fields["recordingPath"] = self.session?.recordingPath ?? self.save.home.appending(path: "Library/HydrogenVM/last-session.hvmrec").path(percentEncoded: false)
                    fields["memorySamples"] = self.memorySamples
                    if !self.activeMods.isEmpty { fields["mods"] = self.activeMods }
                    if self.numbers.hasChanged { fields["changedNumbers"] = true }
                    if let fb = self.activeFallback { fields["safeModeFallback"] = fb }
                    if fields["logs"] == nil { fields["logs"] = self.log.suffix(3000).map(\.text) }
                    let usedInternet = self.session?.allowInternet ?? false
                    let usedUnlockFPS = self.session?.unlockFrameRate ?? false
                    let usedGles1 = self.session?.gles1Emulate ?? false
                    let usedMaxTex = self.session?.maxTextureSize ?? 0
                    self.session = nil
                    let withinWindow = self.sessionStartTime.map { Date().timeIntervalSince($0) <= 180 } ?? false
                    do {
                        self.retryReport = try CrashReport.save(fields, app: self.app.info.bundleIdentifier)
                        CrashReport.clearPending()
                    } catch {
                        if self.userStopped { self.finished = true; return }
                        self.reportSaveError = "Could not save the crash report: \(error.localizedDescription)"
                        self.crashReport = crash
                        return
                    }
                    // It was being closed anyway. The report is kept, and nothing stands in the player's way.
                    if self.userStopped { self.finished = true; return }
                    if withinWindow, !self.triedFallbackThisRun,
                       let chosen = HVMEngine.chooseFallback(forCrashReport: crash + "\n" + self.logText,
                                                             internetAccess: usedInternet,
                                                             unlockFrameRate: usedUnlockFPS,
                                                             gles1Emulate: usedGles1,
                                                             maxTextureSize: usedMaxTex) {
                        self.retryAfter = self.sessionStartTime.map { Date().timeIntervalSince($0) }
                        if UserDefaults.standard.bool(forKey: "player.safeModeAlwaysRetry") {
                            self.retryInSafeMode(fallback: chosen)
                        } else {
                            self.safeModeRetryOffer = chosen
                        }
                        return
                    }
                    self.declineSafeModeRetry()
                } else {
                    self.session = nil
                    CrashReport.clearPending()
                    if self.userStopped { self.finished = true }
                    else { self.exitMessage = "The app exited (status \(code))." + (self.triesAndroidNext ? " Its next start uses Android\u{2019}s own system, which may suit it better." : "") }
                }
            }
        }
        session = s
        sampleMemory()
        HVMCrashJournal.openSignalFile(CrashReport.signal.path)
        memoryTimer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.sampleMemory() }
        }
        running = true
        activity.hostBackgrounded = UIApplication.shared.applicationState == .background
        s.outputVolume = Float(volume)
        s.start()
        syncVirtualController()
        activityTimer = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.reconcileActivity() }
        }
        observeHostLifecycle()
        UIApplication.shared.isIdleTimerDisabled = true
        startSensors()
        clips.start()
        fpsTimer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                self.frameTimeP95 = self.session?.frameTimeP95Milliseconds ?? 0
                self.pictureLooks += 1
                if let session = self.session {
                    if session.otherMusicPlays != self.otherMusicPlays { self.otherMusicPlays = session.otherMusicPlays }
                    let mixes = (session.diagnostics["finishedMixVoices"]?.intValue ?? 0) > 0
                    if mixes != self.mixesItsSound { self.mixesItsSound = mixes }
                    let slowed = self.speed.slowed(to: session.currentSpeed).map { ($0 * 10).rounded() / 10 }
                    if slowed != self.slowedSpeed { self.slowedSpeed = slowed }
                }
                // GPU-presented games show frames without a new UIKit composite,
                // so count what the engine presented rather than delivered images.
                let presented = self.session?.framesPresented ?? 0
                self.drawnScale = max(self.drawnScale, self.session?.drawnScale ?? 0)
                if presented > 0 && self.glLayer != nil && !self.gpuPresenting {
                    self.gpuPresenting = true
                    self.reconcileActivity()
                    if self.inputEnabled && !self.motion.isAccelerometerActive { self.startSensors() }
                }
                if let fb = self.activeFallback, let start = self.sessionStartTime,
                   let prior = self.retryAfter, self.triedFallbackThisRun,
                   Self.retrySucceeded(previousLifetime: prior, elapsed: Date().timeIntervalSince(start),
                                       hasPicture: self.hasPicture) {
                    Self.setCompatFallback(fb, for: self.app.info.bundleIdentifier)
                    self.retryAfter = nil
                }
                if self.inputEnabled { self.played(1) }
                self.fps = presented >= self.lastPresented ? max(Int(presented - self.lastPresented), self.frameCount) : self.frameCount
                self.lastPresented = presented
                self.frameCount = 0
                self.meter.add(frames: self.fps, isPlaying: self.inputEnabled && self.speed.now == 1 && self.keyboard == nil && self.photoPicker == nil && self.documentPicker == nil)
                // On the GPU path onFrame rarely fires, so follow the guest's
                // orientation here too (landscape games rotate at startup).
                self.syncOrientation()
            }
        }
    }

    /// "Enhance for me" learns from this visit.
    private func enhance(crashed: Bool) {
        let id = app.info.bundleIdentifier
        // Safe Mode held the game at its own frame rate, so this visit says nothing about the unlocked one.
        let meter = activeFallback == "frame-rate-cap" && setup.unlocked ? PictureMeter() : meter
        enhancement?.ended(meter, drawn: drawnScale, crashed: crashed, now: Enhancement.valid(id))?.use(for: id)
        if enhancement?.isTrying != true, !crashed { Enhancement.note(meter, with: setup, id) }
        enhancement = nil
    }

    nonisolated static func compatFallbackKey(_ bundleID: String) -> String { "compatFallback.\(bundleID)" }
    nonisolated static func compatFallback(for bundleID: String) -> String? {
        UserDefaults.standard.string(forKey: compatFallbackKey(bundleID))
    }
    nonisolated static func setCompatFallback(_ fallback: String?, for bundleID: String) {
        if let fallback, !fallback.isEmpty {
            UserDefaults.standard.set(fallback, forKey: compatFallbackKey(bundleID))
        } else {
            UserDefaults.standard.removeObject(forKey: compatFallbackKey(bundleID))
        }
    }

    nonisolated static func retrySucceeded(previousLifetime: TimeInterval, elapsed: TimeInterval,
                                           hasPicture: Bool) -> Bool {
        hasPicture && elapsed >= 5 && elapsed > previousLifetime
    }

    func retryInSafeMode(fallback: String) {
        guard !triedFallbackThisRun, let report = retryReport else { return }
        safeModeRetryOffer = nil
        retryReport = nil
        triedFallbackThisRun = true
        activeFallback = fallback
        append("[hvm] safe-mode retry: waiting for the previous game to stop", .info)
        retryTask = Task { [weak self] in
            let released = await Task.detached { HVMEngine.wait(forGuestArenaRelease: 2.0) }.value
            guard !Task.isCancelled, let self else { return }
            guard released else {
                self.append("[hvm] Safe Mode could not start because the previous game is still stopping.", .error)
                self.savedCrash = report
                return
            }
            self.frame = nil
            self.glLayer = nil
            self.gpuPresenting = false
            self.lastPresented = 0
            self.frameCount = 0
            self.append("[hvm] safe-mode retry: relaunching with fallback \(fallback)", .info)
            self.start(keepGoing: self.lastKeepGoing)
        }
    }

    /// An Android game that didn't start: on automatic the next start is on the other Android.
    private func noteAndroid(crashed: Bool) {
        guard app.info.isAndroid, AndroidPhone.isIncluded, let session, let sessionStartTime else { return }
        let id = app.info.bundleIdentifier, was = session.androidSystem != nil
        PlaySettings.learn(id, onAndroid: was, started: PlaySettings.started(hasPicture: hasPicture, seconds: Date().timeIntervalSince(sessionStartTime),
                                                                             crashed: crashed, wasStopped: userStopped))
        triesAndroidNext = !was && PlaySettings.runsOnAndroid(id)
        if triesAndroidNext { append("[android] it didn't start, so its next start is on Android's own framework", .info) }
    }

    func declineSafeModeRetry() {
        safeModeRetryOffer = nil
        if let report = retryReport {
            savedCrash = report
            retryReport = nil
        }
    }

    /// Per-game renderer choice; key "softwareRenderer.<bundle id>".
    nonisolated static func softwareRenderingKey(_ bundleID: String) -> String { "softwareRenderer.\(bundleID)" }
    nonisolated static func softwareRendering(for bundleID: String) -> Bool {
        let d = UserDefaults.standard
        if d.object(forKey: softwareRenderingKey(bundleID)) != nil { return d.bool(forKey: softwareRenderingKey(bundleID)) }
        return (d.object(forKey: "softwareRenderer") as? Bool)
            ?? ImprovementPackStore.profile(bundleID)?.softwareRenderer ?? false
    }

    /// Per-game "Allow internet" switch; key "internet.<bundle id>", off unless the player turns it on.
    /// Games stay offline by default; this lets one chosen game reach its servers, e.g. to download
    /// content it needs before those servers close (Minion Rush's DLC).
    nonisolated static func internetKey(_ bundleID: String) -> String { "internet.\(bundleID)" }
    nonisolated static func unlockFPSKey(_ bundleID: String) -> String { "unlockFPS.\(bundleID)" }
    /// Per-game "Higher resolution": draw the game's picture at up to 3x (just enough for this display).
    nonisolated static func higherResolutionKey(_ bundleID: String) -> String { "higherResolution.\(bundleID)" }
    nonisolated static func higherResolution(for bundleID: String) -> Bool {
        (UserDefaults.standard.object(forKey: higherResolutionKey(bundleID)) as? Bool)
            ?? ImprovementPackStore.profile(bundleID)?.higherResolution ?? false
    }
    nonisolated static func unlocksFrameRate(for bundleID: String) -> Bool {
        UserDefaults.standard.bool(forKey: unlockFPSKey(bundleID))
    }
    nonisolated static func allowsInternet(for bundleID: String) -> Bool {
        UserDefaults.standard.bool(forKey: internetKey(bundleID))
    }
    nonisolated static func fastLaunchCacheKey(_ bundleID: String) -> String { "fastLaunchCache.\(bundleID)" }
    nonisolated static func usesFastLaunchCache(for bundleID: String) -> Bool {
        let d = UserDefaults.standard
        if d.object(forKey: fastLaunchCacheKey(bundleID)) != nil { return d.bool(forKey: fastLaunchCacheKey(bundleID)) }
        return true
    }

    private func syncOrientation() {
        guard let s = session else { return }
        let o = GuestOrientation(rawValue: s.interfaceOrientation) ?? .portrait
        if o != orientation { orientation = o }
        // GPU-presented games send no software frames, so the guest screen (in points, what
        // touches are mapped to: 768x1024 for an iPad-only game) is picked up here too.
        if s.screenSize.width > 0, s.screenSize != screenSize { screenSize = s.screenSize }
        syncVirtualController()
    }

    func syncVirtualController(effectiveOrientation: GuestOrientation? = nil) {
        if virtualController == nil {
            let coordinator = VirtualControllerCoordinator(layout: controllerLayout)
            coordinator.onTouch = { [weak self] phase, point, finger in
                self?.touch(phase, at: point, finger: finger)
            }
            coordinator.onTilt = { [weak self] ax, ay, az in
                self?.session?.setAccelerationX(ax, y: ay, z: az)
            }
            virtualController = coordinator
        }
        virtualController?.syncState(
            enabled: running && !closing && controllerLayout.enabled,
            layout: controllerLayout,
            guestSize: screenSize,
            orientation: effectiveOrientation ?? turned ?? orientation,
            inputEnabled: inputEnabled
        )
    }

    /// A GitHub issue for this session, built from the console: only the lines that
    /// point at a problem (errors, warnings, missing functions, crashes, GPU status),
    /// with repeats folded into a count, plus the last few lines for context.
    func consoleIssueURL() -> URL {
        let report = ConsoleReport(lines: log.map { ($0.text, $0.level) })
        let title = "[console] \(app.info.bundleIdentifier): \(report.headline ?? "problem report")"
        var body = "**App:** \(app.title) \(app.info.version) (`\(app.info.bundleIdentifier)`)\n"
        body += "**Emulator:** `\(HVMSession.emulatorCommit.prefix(12))` · renderer \(session?.useGPU == false ? "software" : "GPU")"
        body += " · \(fps) fps · p95 frame \(String(format: "%.1f", frameTimeP95)) ms\n"
        body += "**Device:** \(CrashReport.deviceModel), iOS \(UIDevice.current.systemVersion)\n\(modsLine)\n"
        let full = report.markdown(limit: 200_000)
        let short = report.markdown(limit: 3600 - body.count)
        body += short
        if short.count < full.count {
            // GitHub caps the URL, so the full filtered list goes to the clipboard.
            UIPasteboard.general.string = full
            body += "\n_The full list of problems was copied to the clipboard; paste it below._\n"
        }
        body += "\n_Sent from the in-game console. Describe what you were doing when it went wrong:_\n\n"
        var url = URLComponents(string: "https://github.com/lawsharley0-cyber/HydrogenVM/issues/new")!
        url.queryItems = [URLQueryItem(name: "title", value: String(title.prefix(150))),
                          URLQueryItem(name: "body", value: body)]
        return url.url!
    }

    /// The console's problems and the whole log, as a one-tap report.
    func consoleProblemReport() -> ProblemReport {
        let report = ConsoleReport(lines: log.map { ($0.text, $0.level) })
        var summary = "**App:** \(app.title) \(app.info.version) (`\(app.info.bundleIdentifier)`) · \(app.info.isAndroid ? "Android" : "iOS")\n"
        summary += ProblemReporter.deviceLine + " · renderer \(session?.useGPU == false ? "software" : "GPU")"
        summary += " · \(fps) fps · p95 frame \(String(format: "%.1f", frameTimeP95)) ms\n\(modsLine)\n"
        summary += report.markdown(limit: 20_000)
        return ProblemReport(title: "[console] \(app.info.bundleIdentifier): \(report.headline ?? "problem report")",
                             summary: summary,
                             parts: [.init(name: "problems.md", text: report.markdown(limit: 400_000), language: "markdown"),
                                     .init(name: "log.txt", text: logText)])
    }

    /// What makes this game another one than its file, for a report: the mods that are on, and numbers that the player changed.
    /// The names of mods are a stranger's, so they are shown as code: nothing in them is a link or a mention.
    private var modsLine: String {
        (numbers.hasChanged ? "**Changed numbers:** yes\n" : "") + (activeMods.isEmpty ? "" : "**Mods:** " + activeMods.map { "`" + $0.filter { !$0.isNewline && $0 != "`" } + "`" }.joined(separator: ", ") + "\n")
    }

    private func sampleMemory() {
        memorySamples.append(["utc": ISO8601DateFormatter().string(from: Date()),
                              "availableBytes": HVMCrashJournal.availableMemory()])
        if memorySamples.count > 120 { memorySamples.removeFirst() }
        let recPath = session?.recordingPath ?? save.home.appending(path: "Library/HydrogenVM/last-session.hvmrec").path(percentEncoded: false)
        let fields: [String: Any] = ["bundleId": app.info.bundleIdentifier, "appVersion": app.info.version, "mods": activeMods,
                                     "changedNumbers": numbers.hasChanged, "recordingPath": recPath,
                                     "deviceModel": CrashReport.deviceModel,
                                     "iOSVersion": UIDevice.current.systemVersion,
                                     "host": ["pageSize": getpagesize()],
                                     "memorySamples": memorySamples,
                                     "logs": log.suffix(2000).map(\.text)]
        do {
            try FileManager.default.createDirectory(at: CrashReport.directory, withIntermediateDirectories: true)
            let data = try JSONSerialization.data(withJSONObject: fields)
            try data.write(to: CrashReport.pending, options: .atomic)
        } catch { reportSaveError = "Could not save the session snapshot: \(error.localizedDescription)" }
    }

    /// Close the app the way iOS would: it gets resign-active / background / terminate and
    /// saves, then stops (onExit follows). The session force-stops a hung app after a few seconds.
    func stop() {
        guard running, !closing else { return }
        if let session { collectMuseum(session, finish: true) }
        play.bridge.stop()
        cancelActiveTouches()
        virtualController?.disconnect()
        // A game that stands still because it has crashed isn't closed by the player: what happened is shown, and it counts.
        userStopped = !(session?.hasCrashed ?? false)
        closing = true
        keyboard = nil   // it would lie over "Close now"
        applySpeed()
        stopSensors()
        haptics.stop()
        // The game as it is left; then it may save and end.
        let session = session
        takePicture { session?.stopGracefully() }
    }
    /// The player doesn't want to wait for the game any longer. What it has written by now is kept.
    func closeNow() {
        guard running, closing else { return }
        session?.stopNow()
    }

    func teardown() {
        retryTask?.cancel()
        stop()
        virtualController?.disconnect()
        virtualController = nil
        memoryTimer?.invalidate()
        fpsTimer?.invalidate()
        fpsTimer = nil
        activityTimer?.invalidate()
        activityTimer = nil
        fingerTask?.cancel()
        fingerTask = nil
        cancelActiveTouches()
        for o in lifecycleObservers { NotificationCenter.default.removeObserver(o) }
        lifecycleObservers.removeAll()
        endBackgroundTask()
        UIApplication.shared.isIdleTimerDisabled = false
    }

    /// HydrogenVM itself going to the background: pass it on so the game saves, and keep
    /// HydrogenVM awake long enough for that (the game is then paused, using no CPU).
    private func observeHostLifecycle() {
        guard lifecycleObservers.isEmpty else { return }
        let nc = NotificationCenter.default
        lifecycleObservers.append(nc.addObserver(forName: UIApplication.willResignActiveNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                // Now, as a game may draw nothing more once the app is in the background.
                guard let self, self.running, !self.closing else { return }
                self.takePicture()
            }
        })
        lifecycleObservers.append(nc.addObserver(forName: UIApplication.didEnterBackgroundNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.running else { return }
                self.backgroundTask = UIApplication.shared.beginBackgroundTask(withName: "Save game") { [weak self] in
                    MainActor.assumeIsolated { self?.endBackgroundTask() }
                }
                self.cancelActiveTouches()
                self.noteVisit()
                self.activity.hostBackgrounded = true
                self.reconcileActivity()
                self.stopSensors()
                // Saving is quick; give the game a few seconds, then let iOS suspend us.
                Task { @MainActor [weak self] in
                    try? await Task.sleep(for: .seconds(4))
                    self?.endBackgroundTask()
                }
            }
        })
        lifecycleObservers.append(nc.addObserver(forName: UIApplication.willEnterForegroundNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.running, !self.closing else { return }
                self.endBackgroundTask()
                self.activity.hostBackgrounded = false
                self.reconcileActivity()
            }
        })
        lifecycleObservers.append(nc.addObserver(forName: UIApplication.willTerminateNotification, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.running else { return }
                // HydrogenVM is being quit: save what we can in the little time iOS allows, and in slow motion that is less.
                self.closing = true
                self.applySpeed()
                self.session?.stopGracefully()
                let deadline = Date().addingTimeInterval(1.5)
                while self.running && Date() < deadline { RunLoop.current.run(until: Date().addingTimeInterval(0.05)) }
            }
        })
    }

    private func endBackgroundTask() {
        guard backgroundTask != .invalid else { return }
        UIApplication.shared.endBackgroundTask(backgroundTask)
        backgroundTask = .invalid
    }

    /// The player opened the in-game controls: the game as it is now goes to its save and into the clip.
    func controlsOpen() {
        hasControls = true
        clips.putAside()
        takePicture(.asPhoto)
    }

    func submitText(_ text: String, focusId: UInt64, sequence: UInt64) {
        session?.submitText(text, focusId: focusId, sequence: sequence)
    }
    func submitReturnKey(focusId: UInt64) { session?.submitReturnKey(forFocus: focusId) }
    func insertText(_ text: String, focusId: UInt64) { session?.insertText(text, focusId: focusId) }
    func deleteBackward(focusId: UInt64) { session?.deleteBackward(forFocus: focusId) }
    /// The player asked to close the keyboard. The guest may refuse (textFieldShouldEndEditing:), in which case it
    /// publishes the active state again and the bar comes back, so the bar is not removed here.
    func dismissKeyboard(focusId: UInt64) { session?.dismissKeyboard(forFocus: focusId) }

    func touch(_ phase: HVMTouchPhase, at p: CGPoint, finger: Int) {
        // A finger that is already down always gets its end, even if input closed meanwhile
        // (a movie shown before the first frame ended while it was held).
        let lifting = (phase == .ended || phase == .cancelled) && activeTouches[finger] != nil
        guard lifting || phase == .cancelled || inputEnabled else { return }
        guard phase == .began || activeTouches[finger] != nil else { return }
        if phase == .ended || phase == .cancelled { activeTouches[finger] = nil }
        else { activeTouches[finger] = p }
        if phase == .began, play.bridge.shareActions { play.bridge.send(.action) }
        session?.touch(phase, x: Float(p.x), y: Float(p.y), finger: UInt(finger))
        if trace != nil { observeTouch(phase, at: p, index: finger) }
    }

    private func append(_ line: String, _ level: HVMLogLevel) {
        if Self.automation { Self.console(line) }
        #if COLD_START_URL_TEST && targetEnvironment(simulator)
        if line.split(separator: "\n").contains("ALL CHECKS PASSED") {
            ColdStartURLTest.record("guest-passed", value: app.info.bundleIdentifier)
        }
        #endif
        var parts = line.split(separator: "\n", omittingEmptySubsequences: false)
        if parts.count > 1, parts.last?.isEmpty == true { parts.removeLast() }
        for part in parts {
            log.append(LogLine(id: nextLogID, text: String(part), level: level))
            nextLogID += 1
        }
        if log.count > 2000 { log.removeFirst(log.count - 1500) }
    }

    var logText: String { log.map(\.text).joined(separator: "\n") }

    private func startSensors() {
        guard inputEnabled, motion.isAccelerometerAvailable, !motion.isAccelerometerActive else { return }
        motion.accelerometerUpdateInterval = 1.0 / 60
        motion.startAccelerometerUpdates(to: .main) { [weak self] data, _ in
            guard let a = data?.acceleration else { return }
            MainActor.assumeIsolated {
                guard let self, self.inputEnabled else { return }
                // When the virtual controller thumbstick is actively driving tilt, do not overwrite it with device gravity.
                if self.virtualController?.isDrivingTilt == true { return }
                let scene = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
                    .first { $0.activationState == .foregroundActive }
                let host = GuestOrientation(rawValue: scene?.effectiveGeometry.interfaceOrientation.rawValue ?? 1) ?? .portrait
                let mapped = self.orientation.acceleration(x: a.x, y: a.y, z: a.z, host: host)
                self.session?.setAccelerationX(mapped.0, y: mapped.1, z: mapped.2)
            }
        }
        startControllers()
    }

    private func stopSensors() {
        motion.stopAccelerometerUpdates()
        stopControllers()
    }

    func pressBackButton() {
        guard app.info.isAndroid, running, !closing else { return }
        session?.sendAndroidKey(4, down: true) // KEYCODE_BACK = 4
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(50))
            self?.session?.sendAndroidKey(4, down: false)
        }
    }

    @ObservationIgnored private var controllerObserver: NSObjectProtocol?

    private func attachController(_ controller: GCController) {
        guard app.info.isAndroid, let gp = controller.extendedGamepad else { return }
        gp.valueChangedHandler = { [weak self] pad, element in
            MainActor.assumeIsolated {
                guard let self, self.inputEnabled, let session = self.session else { return }
                if element === pad.leftThumbstick || element === pad.rightThumbstick || element === pad.dpad {
                    session.sendJoystickLX(pad.leftThumbstick.xAxis.value,
                                           ly: -pad.leftThumbstick.yAxis.value,
                                           rx: pad.rightThumbstick.xAxis.value,
                                           ry: -pad.rightThumbstick.yAxis.value,
                                           hatX: pad.dpad.xAxis.value,
                                           hatY: -pad.dpad.yAxis.value)
                } else if element === pad.buttonA {
                    session.sendAndroidKey(96, down: pad.buttonA.isPressed)   // KEYCODE_BUTTON_A
                } else if element === pad.buttonB {
                    session.sendAndroidKey(97, down: pad.buttonB.isPressed)   // KEYCODE_BUTTON_B
                } else if element === pad.buttonX {
                    session.sendAndroidKey(99, down: pad.buttonX.isPressed)   // KEYCODE_BUTTON_X
                } else if element === pad.buttonY {
                    session.sendAndroidKey(100, down: pad.buttonY.isPressed)  // KEYCODE_BUTTON_Y
                } else if element === pad.leftShoulder {
                    session.sendAndroidKey(102, down: pad.leftShoulder.isPressed) // KEYCODE_BUTTON_L1
                } else if element === pad.rightShoulder {
                    session.sendAndroidKey(103, down: pad.rightShoulder.isPressed) // KEYCODE_BUTTON_R1
                } else if element === pad.buttonMenu {
                    session.sendAndroidKey(108, down: pad.buttonMenu.isPressed) // KEYCODE_BUTTON_START
                } else if element === pad.buttonOptions {
                    session.sendAndroidKey(109, down: pad.buttonOptions?.isPressed ?? false) // KEYCODE_BUTTON_SELECT
                }
            }
        }
    }

    private func startControllers() {
        guard app.info.isAndroid, controllerObserver == nil else { return }
        for c in GCController.controllers() { attachController(c) }
        controllerObserver = NotificationCenter.default.addObserver(
            forName: .GCControllerDidConnect, object: nil, queue: .main
        ) { [weak self] _ in
            // Re-scan instead of reading note.object: neither the Notification nor the controller
            // is Sendable, and Swift 6 rejects passing them into the main actor. Attaching sets the
            // gamepad's handler, so attaching an already attached controller again is harmless.
            Task { @MainActor in
                for c in GCController.controllers() { self?.attachController(c) }
            }
        }
    }

    private func stopControllers() {
        if let obs = controllerObserver {
            NotificationCenter.default.removeObserver(obs)
            controllerObserver = nil
        }
        for c in GCController.controllers() { c.extendedGamepad?.valueChangedHandler = nil }
    }
}

/// An achievement, or a notice that the game shows.
struct TrophyNews: Identifiable {
    let id = UUID()
    let title: String
    let message: String
    let isAchievement: Bool
}

/// Slides in at the top for a moment. Touches go through to the game.
private struct TrophyBanner: View {
    let news: TrophyNews
    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: news.isAchievement ? "trophy.fill" : "bell.fill")
                .font(.title3)
                .foregroundStyle(news.isAchievement ? Color(red: 0.98, green: 0.79, blue: 0.27) : .white)
            VStack(alignment: .leading, spacing: 1) {
                Text(news.title).font(.old(16, .bold)).lineLimit(1)
                if !news.message.isEmpty { Text(news.message).font(.old(13)).opacity(0.85).lineLimit(2) }
            }
        }
        .foregroundStyle(.white)
        .padding(.horizontal, 18).padding(.vertical, 10)
        .glass(radius: 14)
        .frame(maxWidth: 420)
    }
}

/// How the in-game controls come and go. A leaving view keeps taking touches until its animation has
/// fully ended, after it already looks gone, so the first tap after closing the controls never
/// reached the game.
private struct PlayerControlsTransition: Transition {
    func body(content: Content, phase: TransitionPhase) -> some View {
        content
            .scaleEffect(phase.isIdentity ? 1 : 0.9, anchor: .topTrailing)
            .opacity(phase.isIdentity ? 1 : 0)
            .allowsHitTesting(phase.isIdentity)
    }
}

/// The game's speed. A view of its own: it changes every second, and only this has to be drawn again then, not the controls.
private struct SpeedText: View {
    let model: RunModel
    var showsFrameTime = false

    var body: some View {
        HStack(spacing: 4) {
            Text("\(model.fps) FPS")
                .font(.old(12, .bold).monospacedDigit())
                .foregroundStyle(model.fps >= 30 ? .green : .yellow)
            if showsFrameTime, model.frameTimeP95 > 0 {
                Text("(\(String(format: "%.1f", model.frameTimeP95))ms)")
                    .font(.old(12).monospacedDigit())
                    .foregroundStyle(.secondary)
            }
        }
    }
}

struct RunView: View {
    let recentTitles: [String]
    let leaveFor: ((Int?) -> Void)?
    /// The game was opened from Android's home screen: its Home key goes there, and the game waits.
    let android: AndroidVisit?
    @State private var visit: AndroidVisit.Page?
    @AppStorage("device.overlayNavigation") private var navEnabled = false
    @State private var leaving = false
    @State private var selectingRecent = false
    let app: InstalledApp
    let keepGoing: Bool
    let detailedRecording: Bool
    @State private var model: RunModel
    @State private var showLog = false
    @State private var hudExpanded = false
    @State private var numberButton = ToolButton()
    @State private var overlay = PlayerOverlay()
    @AppStorage(PlayerOverlay.settingKey) private var showDebugOverlay = PlayerOverlay.settingDefault
    @State private var inspectAfterStop = false
    @State private var showFiles = false
    @State private var confirmInspect = false
    @State private var editingControllerTargets = false
    @State private var choosingSpot = false
    @State private var isSlowToClose = false
    @State private var noPhoto = false
    @State private var page = PlayerPage.play
    @State private var overrideOrientation: GuestOrientation?
    /// Display mode for this game; the global default lives in the library's Options menu.
    @AppStorage private var scaleSetting: String?
    @AppStorage(PlayerSettings.scaleModeKey) private var defaultScaleSetting = PlayerScaleMode.fit.rawValue
    @AppStorage private var cropFocusSetting: String
    /// Bumped so the toggles above re-read UserDefaults.
    @State private var virtualTick = 0
    @AppStorage("player.filter") private var filterSetting = PlayerFilter.linear.rawValue
    /// Read by the session at start (RunModel.start): GPU rendering unless this is on. Per game.
    @AppStorage private var softwareRenderer: Bool
    @AppStorage private var allowInternet: Bool
    @AppStorage private var unlockFrameRate: Bool
    @AppStorage private var higherResolution: Bool
    @AppStorage private var oldPhone: Bool
    @AppStorage(ClipRecorder.settingKey) private var savesClips = false
    @Environment(\.dismiss) private var dismiss

    init(app: InstalledApp, keepGoing: Bool, detailedRecording: Bool = false,
         recentTitles: [String] = [], leaveFor: ((Int?) -> Void)? = nil, android: AndroidVisit? = nil) {
        self.android = android
        self.recentTitles = recentTitles
        self.leaveFor = leaveFor
        self.detailedRecording = detailedRecording
        self.app = app
        self.keepGoing = keepGoing
        _model = State(initialValue: RunModel(app: app))
        _softwareRenderer = AppStorage(wrappedValue: RunModel.softwareRendering(for: app.info.bundleIdentifier),
                                       RunModel.softwareRenderingKey(app.info.bundleIdentifier))
        _allowInternet = AppStorage(wrappedValue: false, RunModel.internetKey(app.info.bundleIdentifier))
        _unlockFrameRate = AppStorage(wrappedValue: false, RunModel.unlockFPSKey(app.info.bundleIdentifier))
        _higherResolution = AppStorage(wrappedValue: RunModel.higherResolution(for: app.info.bundleIdentifier), RunModel.higherResolutionKey(app.info.bundleIdentifier))
        _oldPhone = AppStorage(wrappedValue: false, PlayerSettings.perGameKey(GuestScreenSettings.oldPhoneKey, bundleID: app.info.bundleIdentifier))
        _scaleSetting = AppStorage(PlayerSettings.perGameKey(PlayerSettings.scaleModeKey, bundleID: app.info.bundleIdentifier))
        _cropFocusSetting = AppStorage(wrappedValue: PlayerSettings.cropFocus(bundleID: app.info.bundleIdentifier).rawValue,
                                       PlayerSettings.perGameKey(PlayerSettings.cropFocusKey, bundleID: app.info.bundleIdentifier))
    }

    private var effectiveOrientation: GuestOrientation {
        overrideOrientation ?? model.orientation
    }

    private var effectiveScaleMode: PlayerScaleMode {
        // Observe both keys so a change to either one updates the viewport.
        _ = scaleSetting
        _ = defaultScaleSetting
        return PlayerSettings.scaleMode(bundleID: app.info.bundleIdentifier)
    }

    private var gameNavigation: some View {
        HoloKeys(recentName: android == nil ? "Recent games" : "Recent apps", back: model.pressBackButton,
                 home: { if android == nil { leaving = true } else { putAway(.home) } },
                 recents: { if android == nil { selectingRecent = true } else { putAway(.recents) } })
        .confirmationDialog("Close this game and return Home?", isPresented: $leaving, titleVisibility: .visible) {
            Button("Save and close") { leaveFor?(nil); model.stop() }
        }
        .confirmationDialog(recentTitles.isEmpty ? "No other recent games" : "Save and close before switching to…",
                            isPresented: $selectingRecent, titleVisibility: .visible) {
            ForEach(recentTitles.indices, id: \.self) { i in
                Button(recentTitles[i]) { leaveFor?(i); model.stop() }
            }
            Button("Keep playing", role: .cancel) {}
        }
    }

    private func putAway(_ page: AndroidVisit.Page) {
        // With little memory left there is no room for both: the game saves and ends, as it always did.
        guard FreeMemory.now >= 420 << 20 else { leaveFor?(nil); return model.stop() }
        model.putAway()
        visit = page
    }
    /// The player chose something on Android's home screen: this game, another one, or to leave Android.
    private func visited(_ game: InstalledApp?) {
        visit = nil
        let ended = AndroidPhone.ended().contains(app.info.bundleIdentifier)
        if game?.id == app.id, model.running, !model.closing, !ended { return model.comeBack() }
        android?.left(game)
        if model.running { model.stop() } else { dismiss() }
    }
    private func lockOrientation() {
        OrientationLock.shared.lock(hostMask(for: effectiveOrientation), preferring: effectiveOrientation.mask)
    }

    /// The orientations the phone may take while this game plays. A landscape game
    /// follows the phone into either landscape (the player turns the picture over,
    /// like a game that autorotates); a choice made with the rotate button is kept.
    private func hostMask(for orientation: GuestOrientation) -> UIInterfaceOrientationMask {
        if overrideOrientation == nil, orientation.landscape { return .landscape }
        return orientation.mask
    }

    var body: some View {
        ZStack(alignment: .topTrailing) {
            Color.black.ignoresSafeArea()

            // Viewport & Game Canvas
            GeometryReader { geo in
                let _ = model.pictureLooks
                let focusPoint = PlayerCropFocus(rawValue: cropFocusSetting)?.position ?? PlayerCropFocus.center.position
                // The phone steps aside while the controller's buttons are put in place: they need the whole screen.
                let phone = oldPhone && !editingControllerTargets ? OldPhoneLook(container: geo.size, guest: model.screenSize, orientation: effectiveOrientation,
                                                                                 displayScale: UIScreen.main.scale) : nil
                let area = phone?.screen ?? CGRect(origin: .zero, size: geo.size)
                let scaleMode = phone == nil ? effectiveScaleMode : .fit
                let playerGeo = PlayerGeometry(
                    container: area.size,
                    guest: model.screenSize,
                    pixels: model.screenSize,
                    orientation: effectiveOrientation,
                    mode: scaleMode,
                    displayScale: UIScreen.main.scale,
                    focus: focusPoint
                )
                if let phone { OldPhoneView(phone: phone, isPaused: model.activity.userPaused, press: model.togglePause) }
                ZStack {
                    EmulatorScreen(image: model.frame, glLayer: model.glLayer, guestSize: model.screenSize,
                                   orientation: effectiveOrientation,
                                   mode: scaleMode,
                                   filter: PlayerFilter(rawValue: filterSetting) ?? .linear,
                                   inputEnabled: model.inputEnabled && !editingControllerTargets && !choosingSpot,
                                   onOverlayGesture: showDebugOverlay ? nil : {
                                       model.controlsOpen()
                                       overlay.summon()
                                       withAnimation(.spring(response: 0.35, dampingFraction: 0.8)) { hudExpanded = true }
                                   },
                                   focus: focusPoint) { phase, point, finger in
                        model.touch(phase, at: point, finger: finger)
                    }
                    if editingControllerTargets {
                        VirtualControllerTargetEditorOverlay(
                            layout: $model.controllerLayout,
                            viewportRect: playerGeo.rect
                        ) {
                            editingControllerTargets = false
                        }
                    }
                    if model.play.bridge.second != nil, model.inputEnabled, !choosingSpot, !editingControllerTargets {
                        let rect = playerGeo.rect
                        LocalBridgePane(bridge: model.play.bridge)
                            .frame(width: rect.width * 0.4, height: rect.height * 0.4, alignment: .top)
                            .position(x: rect.minX + rect.width * (model.play.bridge.left ? 0.22 : 0.78), y: rect.minY + rect.height * 0.22)
                    }
                    if let spot = model.play.bridge.position, model.inputEnabled {
                        Button {
                            if model.play.bridge.previewing { model.play.bridge.receive(.rebound, preview: true) }
                            else { model.play.bridge.send(.rebound) }
                        } label: {
                            if let visitor = model.play.bridge.visitor {
                                Image(decorative: visitor.image, scale: 1).resizable().interpolation(.none)
                                    .scaledToFit().frame(width: 48, height: 48).shadow(radius: 3)
                            } else {
                                Image(systemName: "bolt.circle.fill").font(.system(size: 40))
                                    .symbolRenderingMode(.palette).foregroundStyle(.white, .cyan).shadow(radius: 5)
                            }
                        }.accessibilityLabel("Return bridge visitor")
                        .position(x: playerGeo.rect.minX + spot.x * playerGeo.rect.width, y: playerGeo.rect.minY + spot.y * playerGeo.rect.height)
                    }
                    if let trace = model.trace {
                        let rect = playerGeo.rect
                        RoundedRectangle(cornerRadius: 6).stroke(.yellow, lineWidth: 2)
                            .frame(width: rect.width * trace.area.width, height: rect.height * trace.area.height)
                            .position(x: rect.minX + rect.width * trace.area.midX, y: rect.minY + rect.height * trace.area.midY)
                            .allowsHitTesting(false)
                    }
                    if model.finger.works, let spot = model.finger.spot { HelpingFingerMark(spot: spot, picture: playerGeo.rect) }
                    if choosingSpot { HelpingFingerSpot(picture: playerGeo.rect) { helpAt($0) } }
                    if !model.closing && !model.hasPicture && model.running && model.movie == nil {
                        VStack(spacing: 12) {
                            ProgressView().tint(.white)
                            Text("Starting \(app.title)…").foregroundStyle(.white.opacity(0.8)).font(.old(16))
                        }
                    }
                    // A video the game plays (logo, intro, loading movie), over the game picture.
                    // Touches pass through to the game, which may stop the video itself.
                    if let movie = model.movie {
                        GameMoviePlayer(request: movie, volume: Float(model.volume)) { model.finishMovie(requestId: movie.id) }
                            .id(movie.id)
                            .frame(width: area.width, height: area.height)
                            .background(Color.black)
                            .allowsHitTesting(false)
                    }
                    // Over everything the game shows, a video too: it can be the only way out.
                    if model.closing {
                        VStack(spacing: 12) {
                            ProgressView().tint(.white)
                            Text("Saving \(app.title)…").foregroundStyle(.white).font(.old(16, .bold))
                            if isSlowToClose {
                                Button("Close now") { model.closeNow() }
                                    .glassButton(height: 40)
                                    .accessibilityHint("Ends the game without waiting for it any longer")
                                    .accessibilityIdentifier("player-close-now")
                            }
                        }
                        // iOS ends a game that takes longer than a few seconds. Here the player decides.
                        .task {
                            try? await Task.sleep(for: .seconds(3))
                            if !Task.isCancelled { isSlowToClose = true }
                        }
                        .onDisappear { isSlowToClose = false }
                        .padding(20)
                        .glass(radius: 14)
                    }
                    if let phone { EarlyScreenGrid(pixelsPerPoint: phone.pixelsPerPoint) }
                }
                .place(area)
            }
            // The whole display, not the safe area: the picture is centred on the
            // physical screen (the notch and home indicator only take the letterbox).
            .ignoresSafeArea()

            if model.running && !model.closing && !editingControllerTargets && !choosingSpot { toolButtons }

            // Bottom Log overlay if toggled. Like the controls it makes room for the button that ends a slow game.
            if showLog && !model.closing {
                VStack {
                    Spacer()
                    LogPanel(lines: model.log, copyText: { model.logText }, issueURL: { model.consoleIssueURL() },
                             problemReport: { model.consoleProblemReport() })
                        .frame(height: 220)
                }
            }

            // The host keyboard for a focused game text field. Respects the keyboard safe area, so it rides above it.
            if let request = model.keyboard {
                VStack {
                    Spacer()
                    if request.keyInput {
                        GameKeyInputKeyboard(request: request,
                                             onInsert: { model.insertText($0, focusId: request.focusId) },
                                             onDelete: { model.deleteBackward(focusId: request.focusId) },
                                             onDismiss: { model.dismissKeyboard(focusId: request.focusId) })
                            .frame(width: 1, height: 1)
                            .id(request.focusId)
                    } else {
                        GameKeyboardBar(request: request,
                                    onText: { model.submitText($0, focusId: request.focusId, sequence: $1) },
                                    onReturn: { model.submitReturnKey(focusId: request.focusId) },
                                    onDismiss: { model.dismissKeyboard(focusId: request.focusId) })
                        .id(request.focusId)   // a different guest field gets a fresh bar
                    }
                }
            }

        }
        .safeAreaInset(edge: .bottom, spacing: 0) {
            if navEnabled && app.info.isAndroid && model.inputEnabled && model.keyboard == nil && !choosingSpot && !editingControllerTargets {
                gameNavigation
            }
        }
        .overlay(alignment: .top) {
            if let news = model.trophies.first {
                TrophyBanner(news: news).id(news.id)
                    .padding(.top, 14).padding(.horizontal, 20)
                    .transition(.move(edge: .top).combined(with: .opacity))
                    .allowsHitTesting(false)
            }
        }
        .animation(.easeOut(duration: 0.3), value: model.trophies.first?.id)
        .overlay(alignment: .topTrailing) {
            if showsControls {
                floatingHUDPill
                    .padding(.horizontal, 16)
                    .padding(.top, 16)
                    .padding(.bottom, hudExpanded ? 16 : 0)
            }
        }
        // Not a cover of its own: this page must not go away, as it ends the game when it does.
        .overlay {
            if let photo = model.photo { PhotoPage(app: app, game: photo) { model.closePhoto() } }
            if model.changesNumbers { NumberPage(app: model.app, hunter: model.numbers, close: { model.closeNumbers() }) { await model.hunt($0, name: $1) } }
            switch model.page {
            case .tweaks: NavigationStack {
                LiveTweaksPage(model: model, director: model.play, numbers: model.numbers,
                               capture: model.captureValue, close: model.closePage)
            }
            case .pictures: CatchPage(hunter: model.catcher) { model.closePage() }
            case nil: EmptyView()
            }
        }
        .overlay {
            if let visit, let android {
                AndroidPhoneView(games: android.games, first: visit, left: visited) { if model.running, !model.closing { lockOrientation() } }
            }
        }
        .alert("No picture yet", isPresented: $noPhoto) { Button("OK", role: .cancel) {} } message: {
            Text("Let the game go on for a moment, and open the controls when you see what you like.")
        }
        .statusBarHidden(true)
        .preferredColorScheme(.dark)
        .persistentSystemOverlays(.hidden)
        // A game's touches near the screen edges go straight to it instead of waiting for iOS to
        // decide whether they start a system swipe (Control Center, Home); the swipe takes a second try.
        .defersSystemGestures(on: .all)
        .onAppear {
            OrientationLock.shared.lock(hostMask(for: effectiveOrientation), preferring: effectiveOrientation.mask)
            model.start(keepGoing: keepGoing, detailedRecording: detailedRecording)
            model.syncVirtualController(effectiveOrientation: effectiveOrientation)
        }
        .onChange(of: hudExpanded) { _, open in if !open { model.controlsClosed() } }
        .onChange(of: overrideOrientation) { _, turned in model.turned = turned }
        .onChange(of: effectiveOrientation) { _, orientation in
            OrientationLock.shared.lock(hostMask(for: orientation), preferring: orientation.mask)
            model.syncVirtualController(effectiveOrientation: orientation)
        }
        .onChange(of: model.finished) { _, done in
            if done {
                if visit != nil { return }   // it ended while it waited; Android goes on
                OrientationLock.shared.lock(.all)
                if inspectAfterStop { showFiles = true }
                else { dismiss() }
            }
        }
        .sheet(isPresented: $showFiles, onDismiss: { if model.finished { dismiss() } }) {
            GameFilesSheet(app: app, save: model.save)
        }
        .confirmationDialog("Save and stop the game to inspect files?", isPresented: $confirmInspect, titleVisibility: .visible) {
            Button("Save, Stop & Inspect") {
                inspectAfterStop = true
                if model.running { model.stop() } else { showFiles = true }
            }
        } message: {
            Text("The game closes before files or snapshots can change. Relaunch it from the Library after editing.")
        }
        .onDisappear {
            model.teardown()
            OrientationLock.shared.lock(.all)
        }
        .sheet(isPresented: Binding(get: { model.documentPicker != nil }, set: { _ in })) {
            if let request = model.documentPicker {
                GameDocumentPicker(types: request.types) { path in
                    model.finishDocument(path, requestId: request.requestId)
                }.interactiveDismissDisabled()
            }
        }
        .sheet(item: $model.photoPicker) { request in
            GamePhotoPicker { data in model.finishPhoto(data, requestId: request.id) }
                .interactiveDismissDisabled()
        }
        .sheet(item: $model.savedCrash) { CrashReportView(report: $0) }
        .alert("Safe-Mode Retry", isPresented: Binding(get: { model.safeModeRetryOffer != nil }, set: { if !$0 { model.declineSafeModeRetry() } })) {
            if let fb = model.safeModeRetryOffer {
                let label = HVMEngine.fallbackLabel(forId: fb) ?? fb
                Button("Retry in Safe Mode (\(label))") { model.retryInSafeMode(fallback: fb) }
            }
            Button("Show Crash Report", role: .cancel) { model.declineSafeModeRetry() }
        } message: {
            Text("\(app.title) stopped shortly after launch. HydrogenVM can try relaunching once with this compatibility fallback.")
        }
        .alert("\(app.title) crashed", isPresented: Binding(get: { model.crashReport != nil }, set: { if !$0 { model.crashReport = nil } })) {
            Button("Copy Report") { UIPasteboard.general.string = (model.crashReport ?? "") + "\n\n--- log ---\n" + model.logText; dismiss() }
            Button("Show Log") { showLog = true }
            Button("Close", role: .cancel) { dismiss() }
        } message: {
            Text((model.reportSaveError ?? "") + "\n" + String((model.crashReport ?? "").prefix(600)))
        }
        .alert(model.exitMessage ?? "", isPresented: Binding(get: { model.exitMessage != nil }, set: { if !$0 { model.exitMessage = nil } })) {
            Button("Show Log") { showLog = true }
            Button("Close", role: .cancel) { dismiss() }
        }
    }

    // MARK: Buttons over the game

    /// Inside the safe area: under the notch or on the home bar nobody could press them.
    private var toolButtons: some View {
        GeometryReader { geo in
            ZStack {
                if model.speed.hasButton {
                    FloatingTool("Speed", value: GameSpeed.spoken(model.slowedSpeed ?? model.speed.now), tool: GameSpeed.tool, usual: GameSpeed.usualPlace,
                                 bundleID: app.info.bundleIdentifier, screen: geo.size, button: $model.speed.button) {
                        VStack(spacing: 0) {
                            Text(GameSpeed.title(model.speed.chosen)).font(.old(fixed: 19, .bold))
                            if let slowed = model.slowedSpeed { Text(GameSpeed.title(slowed)).font(.old(12, .bold)) }
                        }
                    }
                }
                if model.finger.hasButton {
                    FloatingTool("Helping finger", value: model.finger.button.isOn ? "On" : "Off", tool: HelpingFinger.tool, usual: HelpingFinger.usualPlace,
                                 bundleID: app.info.bundleIdentifier, screen: geo.size,
                                 button: Binding { model.finger.button } set: { model.pressFinger($0) }) {
                        Image(systemName: model.finger.mode == .hold ? "hand.point.up.left.fill" : "hand.tap.fill").font(.title3)
                    }
                }
                if model.play.isHunting || model.guidedValue != nil {
                    FloatingTool("Game tweaks", value: "Looking at what changes the number", tool: "rules", usual: NumberHunt.usualPlace,
                                 bundleID: app.info.bundleIdentifier, screen: geo.size, button: $numberButton, opens: { model.open(.tweaks) }) {
                        Image(systemName: "scope").font(.title3)
                    }
                } else if model.numbers.hunt.isUnderway {
                    FloatingTool("Change a number", value: "", tool: NumberHunt.tool, usual: NumberHunt.usualPlace,
                                 bundleID: app.info.bundleIdentifier, screen: geo.size, button: $numberButton, opens: { model.openNumbers() }) {
                        Text(verbatim: "123").font(.old(fixed: 17, .bold)).minimumScaleFactor(0.7).lineLimit(1)
                    }
                }
            }
        }
    }

    /// The player chose the spot for the helping finger, or changed their mind.
    private func helpAt(_ spot: NormalizedTargetPoint?) {
        choosingSpot = false
        var finger = model.finger
        if let spot { finger.spot = spot } else if finger.spot == nil { finger.mode = .off }
        model.setFinger(finger)
    }
    private func chooseSpot() {
        choosingSpot = true
        hudExpanded = false
        overlay.minimize()
    }

    // MARK: - The controls over the game

    private var virtualScreenControls: some View {
        let _ = virtualTick
        let bundleID = app.info.bundleIdentifier
        return Group {
            Toggle(isOn: Binding(get: { GuestScreenSettings.virtualScreen(bundleID: bundleID) },
                                 set: { GuestScreenSettings.setVirtualScreen($0, bundleID: bundleID); virtualTick += 1 })) {
                Text("Fill the screen: taller game screen shaped like this iPhone (next launch)").font(.old(13))
            }
            .accessibilityIdentifier("player-virtual-screen")
            if GuestScreenSettings.virtualScreen(bundleID: bundleID) {
                Toggle(isOn: Binding(get: { GuestScreenSettings.safeArea(bundleID: bundleID) },
                                     set: { GuestScreenSettings.setSafeArea($0, bundleID: bundleID); virtualTick += 1 })) {
                    Text("Keep the game's UI out of the notch and home bar (approximate)").font(.old(13))
                }
                .accessibilityIdentifier("player-safe-area")
                Picker("Result", selection: Binding(get: { GuestScreenSettings.record(bundleID: bundleID) },
                                                    set: { GuestScreenSettings.setRecord($0, bundleID: bundleID); virtualTick += 1 })) {
                    ForEach(GuestScreenRecord.allCases) { Text($0.rawValue).tag($0) }
                }
                .pickerStyle(.segmented)
                .accessibilityIdentifier("player-virtual-screen-record")
                Text("Mark a game Broken and it goes back to the normal screen.")
                    .font(.old(12)).foregroundStyle(Self.noteInk)
            }
        }
    }

    /// The controls that belong together, one page at a time: all of them at once don't fit on a phone that is held sideways.
    @ViewBuilder private var pageControls: some View {
        switch page {
        case .play: playControls
        case .picture: pictureControls
        case .sound: soundLevels
        case .more: moreControls
        }
    }

    private var playControls: some View {
        VStack(alignment: .leading, spacing: 10) {
            Button {
                hudExpanded = false
                overlay.minimize()
                model.openNumbers()
            } label: {
                Label("Change a number: coins, lives\u{2026}", systemImage: "textformat.123")
            }
            .glassButton(isWide: true)
            .disabled(!model.running || model.closing)
            .accessibilityIdentifier("player-numbers")

            HStack(spacing: 8) {
                Button {
                    hudExpanded = false
                    overlay.minimize()
                    model.open(.pictures)
                } label: { Label("Catch pictures", systemImage: "photo.on.rectangle.angled") }
                .glassButton(isWide: true)
                .accessibilityIdentifier("player-catch")
                Button {
                    hudExpanded = false
                    overlay.minimize()
                    model.open(.tweaks)
                } label: { Label("Game tweaks", systemImage: "scope") }
                .glassButton(isWide: true)
                .accessibilityIdentifier("player-tweaks")
            }
            .disabled(!model.running || model.closing)

            VStack(alignment: .leading, spacing: 4) {
                Text("Speed").font(.old(13, .bold))
                Picker("Speed", selection: Binding { model.speed.chosen } set: { model.speed.choose($0) }) {
                    ForEach(GameSpeed.choices, id: \.self) { Text(GameSpeed.title($0)).accessibilityLabel(GameSpeed.spoken($0)).tag($0) }
                }
                .pickerStyle(.segmented)
                .accessibilityIdentifier("player-speed")
                if model.speed.hasButton {
                    note(model.slowedSpeed.map { "This phone reaches \(GameSpeed.title($0)) in this part of the game." }
                         ?? "The round button over the game switches between this and normal speed. Hold it down to switch only for that long.")
                }
            }

            VStack(alignment: .leading, spacing: 4) {
                Text("Helping finger").font(.old(13, .bold))
                Picker("Helping finger", selection: Binding { model.finger.mode } set: { mode in
                    var finger = model.finger
                    finger.mode = mode
                    model.setFinger(finger)
                    if mode != .off, finger.spot == nil { chooseSpot() }
                }) {
                    ForEach(HelpingFinger.Mode.allCases) { Text($0.title).tag($0) }
                }
                .pickerStyle(.segmented)
                .accessibilityIdentifier("player-finger")
                if model.finger.hasButton {
                    Button("Choose another spot", systemImage: "scope", action: chooseSpot)
                        .glassButton()
                        .accessibilityIdentifier("player-finger-again")
                } else {
                    note("Holds one spot of the game for you, or taps it ten times a second.")
                }
            }

            if model.corruptionEnabled {
                TimelineView(.periodic(from: .now, by: 0.5)) { _ in
                    VStack(alignment: .leading, spacing: 6) {
                        let count = model.activeCorruptions
                        Text(count == 0 ? "Corruption Mode: still clean" : "Corruption Mode: \(count) \(count == 1 ? "glitch" : "glitches"), last: \(model.lastCorruption.lowercased())")
                            .font(.old(13, .bold))
                            .accessibilityIdentifier("player-corrupt-state")
                        HStack(spacing: 8) {
                            Button("More", systemImage: "bolt.fill") { model.triggerCorruptionBlast() }
                                .glassButton()
                                .accessibilityIdentifier("player-corrupt-blast")
                            Button("Undo", systemImage: "arrow.uturn.backward") { model.undoCorruption() }
                                .glassButton()
                                .disabled(count == 0)
                                .accessibilityIdentifier("player-corrupt-undo")
                            Button("Clear", systemImage: "sparkles") { model.clearCorruptions() }
                                .glassButton()
                                .disabled(count == 0)
                                .accessibilityIdentifier("player-corrupt-clear")
                        }
                        Button("Copy code \(model.corruptionCode)", systemImage: "doc.on.doc") { UIPasteboard.general.string = model.corruptionCode }
                            .glassButton()
                            .accessibilityIdentifier("player-corrupt-code")
                        note("They show when the game goes on. A friend who plays with this code gets the same glitches in the same order.")
                    }
                }
            }

            controllerControls
        }
    }

    private static let noteInk = Color.white.opacity(0.85)
    private func note(_ text: String) -> some View {
        Text(text).font(.old(12)).foregroundStyle(Self.noteInk).fixedSize(horizontal: false, vertical: true)
    }

    private var controllerControls: some View {
        VStack(alignment: .leading, spacing: 6) {
            Toggle(isOn: $model.controllerLayout.enabled) {
                Text("On-screen controller")
                    .font(.old(13))
            }
            .accessibilityIdentifier("player-virtual-controller")

            if model.controllerLayout.enabled {
                Picker("Stick Mode", selection: $model.controllerLayout.thumbstickMode) {
                    ForEach(VirtualThumbstickMode.allCases) { mode in
                        Text(mode.rawValue).tag(mode)
                    }
                }
                .pickerStyle(.segmented)
                .accessibilityIdentifier("player-virtual-controller-mode")

                Button {
                    editingControllerTargets.toggle()
                    if editingControllerTargets {
                        hudExpanded = false
                        overlay.minimize()
                    }
                } label: {
                    Label(editingControllerTargets ? "Finish Editing Targets" : "Adjust Button Targets on Screen",
                          systemImage: "hand.draw")
                }
                .glassButton()
                .accessibilityIdentifier("player-virtual-controller-targets")
            }
        }
    }

    private var moreControls: some View {
        VStack(alignment: .leading, spacing: 6) {
            Toggle(isOn: Binding(get: { !softwareRenderer }, set: { softwareRenderer = !$0 })) {
                Text("GPU rendering for this game (next launch)")
                    .font(.old(13))
            }
            .accessibilityIdentifier("player-gpu-rendering")

            Toggle(isOn: $allowInternet) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Allow internet for this game (next launch)")
                        .font(.old(13))
                    Text("Lets it reach its own servers, e.g. to download levels.")
                        .font(.old(12)).foregroundStyle(Self.noteInk)
                }
            }
            .accessibilityIdentifier("player-allow-internet")

            Toggle(isOn: $unlockFrameRate) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Unlock frame rate (experimental, next launch)")
                        .font(.old(13))
                    Text("Runs games capped at 30 fps at 60. A game that counts frames instead of time may run too fast.")
                        .font(.old(12)).foregroundStyle(Self.noteInk)
                }
            }
            .accessibilityIdentifier("player-unlock-frame-rate")
        }
    }

    private var pictureControls: some View {
        VStack(alignment: .leading, spacing: 6) {
            pictureSize

            Toggle(isOn: $higherResolution) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Higher resolution (next launch)")
                        .font(.old(13))
                    Text("Draws the game's 3D at up to 3x the pixels. Needs GPU rendering.")
                        .font(.old(12)).foregroundStyle(Self.noteInk)
                }
            }
            .accessibilityIdentifier("player-higher-resolution")

            // Taller guest screen and safe-area insets (issue #281, modes 3 and 4); next launch.
            virtualScreenControls
        }
    }

    private var pictureSize: some View {
        VStack(alignment: .leading, spacing: 6) {
            // Keep the segmented control's selection concrete; nil is
            // only the persisted representation of the global default.
            Picker("Scale Mode", selection: Binding<String>(get: { scaleSetting ?? "" }, set: { value in
                if value.isEmpty {
                    scaleSetting = nil
                    PlayerSettings.clearScaleMode(bundleID: app.info.bundleIdentifier)
                } else {
                    scaleSetting = value
                }
            })) {
                Text("Use Default").tag("")
                ForEach(PlayerScaleMode.allCases) { mode in
                    Text(mode.rawValue).tag(mode.rawValue)
                }
            }
            .pickerStyle(.segmented)
            .accessibilityIdentifier("player-scale-mode")

            if effectiveScaleMode.crops {
                Picker("Crop Focus", selection: $cropFocusSetting) {
                    ForEach(PlayerCropFocus.allCases) { focus in
                        Text(focus.rawValue).tag(focus.rawValue)
                    }
                }
                .pickerStyle(.segmented)
                .accessibilityIdentifier("player-crop-focus")
            }
            if effectiveScaleMode.extendsBars {
                Text("The bars show a blurred, dimmed copy of the frame.")
                    .font(.old(12)).foregroundStyle(Self.noteInk)
            }

            Picker("Interpolation", selection: $filterSetting) {
                ForEach(PlayerFilter.allCases) { filter in
                    Text(filter.rawValue).tag(filter.rawValue)
                }
            }
            .pickerStyle(.segmented)
        }
        .fixedSize(horizontal: false, vertical: true)
    }

    /// Music and effects beside each other. The volume below is for all of it.
    @ViewBuilder private var soundLevels: some View {
        if model.mixesItsSound {
            Text("This game mixes its sound by itself, so its music and effects can't be set apart.")
                .font(.old(12)).foregroundStyle(Self.noteInk)
                .fixedSize(horizontal: false, vertical: true)
        } else {
            VStack(spacing: 2) {
                level("music.note", "Music", Binding { model.musicLevel } set: { model.setMusicLevel($0) }).disabled(model.otherMusicPlays)
                level("burst", "Effects", Binding { model.effectLevel } set: { model.setEffectLevel($0) })
                if model.otherMusicPlays {
                    Text("You're listening to something else, so the game's own music is silent.")
                        .font(.old(12)).foregroundStyle(Self.noteInk)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
            }
            .fixedSize(horizontal: false, vertical: true)
        }
    }

    private func level(_ symbol: String, _ name: String, _ value: Binding<Double>) -> some View {
        HStack(spacing: 12) {
            Image(systemName: symbol).frame(width: 44).accessibilityHidden(true)
            Text(name).font(.old(13)).frame(width: 48, alignment: .leading).accessibilityHidden(true)
            Slider(value: value, in: 0...1)
                .accessibilityLabel(name)
                .accessibilityIdentifier("player-level-\(name.lowercased())")
        }
        .foregroundStyle(.white)
    }

    private var showsControls: Bool {
        // They are of no use to a game that is ending, and would lie on the button that ends it now.
        guard !model.closing, model.photo == nil, !model.changesNumbers, model.page == nil, !choosingSpot else { return false }
        return showDebugOverlay || overlay.visible
    }

    private var floatingHUDPill: some View {
        Group {
            if hudExpanded {
                VStack(alignment: .leading, spacing: 14) {
                    // Header Bar with Title, FPS & Frame Time, Collapse Button
                    HStack(spacing: 8) {
                        Image(systemName: "gamecontroller.fill")
                            .foregroundStyle(.white)
                        Text(app.title)
                            .font(.old(16, .bold))
                            .foregroundStyle(.white)
                            .shadow(color: .black.opacity(0.6), radius: 0, x: 0, y: -1)
                            .lineLimit(1)

                        Spacer(minLength: 8)

                        // FPS & Frame-time Badge
                        SpeedText(model: model, showsFrameTime: true)
                            .padding(.horizontal, 6)
                            .padding(.vertical, 2)
                            .background(.black.opacity(0.4), in: Capsule())

                        Button {
                            withAnimation(.spring(response: 0.35, dampingFraction: 0.8)) {
                                hudExpanded = false
                                overlay.minimize()
                                if !showDebugOverlay { showLog = false }   // the log toggle lives in the hidden controls
                            }
                        } label: {
                            Image(systemName: "chevron.up.circle.fill")
                                .font(.title3)
                                .foregroundStyle(.white.opacity(0.8))
                        }
                        .accessibilityIdentifier("hud-minimize")
                        .accessibilityLabel("Minimize Controls")
                    }
                    .fixedSize(horizontal: false, vertical: true)

                    Divider().background(.white.opacity(0.2))

                    // Primary Action Controls
                    HStack(spacing: 12) {
                        // Pause / Resume Toggle
                        Button {
                            model.togglePause()
                        } label: {
                            Label(model.activity.userPaused ? "Resume" : "Pause",
                                  systemImage: model.activity.userPaused ? "play.fill" : "pause.fill")
                        }
                        .glassButton(model.activity.userPaused ? .go : .stop)
                        .disabled(!model.running || model.closing)
                        .accessibilityIdentifier("player-pause")

                        if app.info.isAndroid {
                            Button {
                                model.pressBackButton()
                            } label: {
                                Label("Back", systemImage: "arrow.uturn.backward")
                            }
                            .glassButton()
                            .disabled(!model.running || model.closing)
                            .accessibilityIdentifier("player-android-back")
                        }
                        if android != nil {
                            Button("Home", systemImage: "house") { hudExpanded = false; putAway(.home) }
                                .glassButton().disabled(!model.running || model.closing)
                                .accessibilityHint("To Android\u{2019}s home screen. The game waits.")
                                .accessibilityIdentifier("player-android-home")
                            Button("Recent apps", systemImage: "square.on.square") { hudExpanded = false; putAway(.recents) }
                                .glassButton().disabled(!model.running || model.closing)
                        }

                        // Manual Orientation Toggle
                        Button {
                            withAnimation {
                                switch effectiveOrientation {
                                case .portrait: overrideOrientation = .landscapeLeft
                                case .landscapeLeft: overrideOrientation = .landscapeRight
                                case .landscapeRight: overrideOrientation = .portrait
                                case .upsideDown: overrideOrientation = .portrait
                                }
                            }
                        } label: {
                            Label("Turn the picture", systemImage: effectiveOrientation.landscape ? "rectangle.landscape.rotate" : "rectangle.portrait.rotate")
                                .labelStyle(.iconOnly)
                        }
                        .glassButton()
                        .accessibilityValue(effectiveOrientation.landscape ? "Landscape" : "Portrait")
                        .accessibilityIdentifier("player-turn")

                        Spacer()

                        Button { noPhoto = !model.openPhoto() } label: {
                            Label("Photo mode", systemImage: "camera.fill").labelStyle(.iconOnly)
                        }
                        .glassButton()
                        .disabled(!model.running || model.closing)
                        .accessibilityIdentifier("player-photo")

                        // Direct Save & Files Inspector Button
                        Button {
                            confirmInspect = true
                        } label: {
                            Label("Save, Stop & Inspect Files", systemImage: "folder.fill")
                                .labelStyle(.iconOnly)
                        }
                        .glassButton()
                        .disabled(model.closing)
                        .accessibilityLabel("Save, Stop & Inspect Files")
                        .accessibilityIdentifier("player-inspect")
                    }
                    .fixedSize(horizontal: false, vertical: true)

                    Picker("Controls", selection: $page) {
                        ForEach(PlayerPage.allCases) { Text($0.title).tag($0) }
                    }
                    .pickerStyle(.segmented)
                    .accessibilityIdentifier("player-page")

                    // It scrolls when the screen isn't high enough.
                    ViewThatFits(in: .vertical) {
                        pageControls
                        // A switch is a little wider than its row, and a scroll view cuts that off.
                        ScrollView(.vertical, showsIndicators: true) { pageControls.padding(.horizontal, 4) }.padding(.horizontal, -4)
                    }

                    if savesClips && model.clips.state != .off { SaveThatButton(clips: model.clips) }

                    // Audio & System Footer
                    HStack(spacing: 12) {
                        Button {
                            model.volume = model.volume == 0 ? 1 : 0
                        } label: {
                            Image(systemName: model.volume == 0 ? "speaker.slash.fill" : "speaker.wave.2.fill")
                                .frame(width: 44, height: 44)
                        }
                        .foregroundStyle(.white)
                        .accessibilityLabel(model.volume == 0 ? "Unmute" : "Mute")
                        .accessibilityIdentifier("player-mute")

                        Slider(value: $model.volume, in: 0...1)
                            .tint(.accentColor)
                            .accessibilityLabel("Game Volume")

                        Button {
                            withAnimation { showLog.toggle() }
                        } label: {
                            Image(systemName: showLog ? "terminal.fill" : "terminal")
                                .foregroundStyle(showLog ? .green : .white)
                        }
                        .accessibilityLabel("Log")
                        .accessibilityIdentifier("player-log")

                        Button(role: .destructive) {
                            if model.running { model.stop() } else { dismiss() }
                        } label: {
                            Image(systemName: "xmark.circle.fill")
                                .font(.title3)
                                .foregroundStyle(.red)
                        }
                        .accessibilityIdentifier("player-quit")
                    }
                    .fixedSize(horizontal: false, vertical: true)
                }
                .padding(14)
                .frame(maxWidth: 360)
                .toggleStyle(GlossSwitchStyle())
                .glass()
                .transition(PlayerControlsTransition())
            } else {
                // Minimized HUD Pill Handle
                Button {
                    model.controlsOpen()
                    withAnimation(.spring(response: 0.35, dampingFraction: 0.8)) {
                        hudExpanded = true
                    }
                } label: {
                    HStack(spacing: 8) {
                        Image(systemName: "slider.horizontal.3")
                            .font(.old(13, .bold))
                            .foregroundStyle(.white)

                        SpeedText(model: model)

                        if model.speed.now != 1 {
                            Text(GameSpeed.title(model.speed.now))
                                .font(.old(12, .bold))
                                .foregroundStyle(.yellow)
                        }

                        if model.activity.userPaused {
                            Text("PAUSED")
                                .font(.system(size: 9, weight: .bold))
                                .padding(.horizontal, 4)
                                .padding(.vertical, 1)
                                .background(Color.yellow, in: Capsule())
                                .foregroundStyle(.black)
                        }
                    }
                    .padding(.horizontal, 12)
                    .padding(.vertical, 7)
                    .glass(radius: 15)
                }
                .buttonStyle(.plain)
                .fixedSize()
                .accessibilityIdentifier("player-controls")
                .accessibilityLabel("Player Controls")
                .accessibilityValue(activityLabel)
                .transition(PlayerControlsTransition())
            }
        }
    }

    private var activityLabel: String {
        if model.closing { return "Saving…" }
        guard model.running else { return "Stopped" }
        switch model.activity.phase {
        case .active: return "Running"
        case .pausing: return "Pausing…"
        case .paused: return "Paused"
        case .resuming: return "Resuming…"
        case .stopped: return "Stopped"
        }
    }

}

struct LogPanel: View {
    let lines: [RunModel.LogLine]
    let copyText: () -> String
    var issueURL: (() -> URL)? = nil
    /// With a GitHub token saved, "Report" sends this in one tap instead of opening a web form.
    var problemReport: (@MainActor () -> ProblemReport)? = nil
    @Environment(\.openURL) private var openURL
    @State private var reportStatus: String?

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 14) {
                Text("Log").font(.caption.weight(.semibold))
                Spacer()
                if let reportStatus {
                    Text(reportStatus).font(.caption2).lineLimit(1)
                }
                if let issueURL {
                    Button("Report on GitHub", systemImage: "exclamationmark.bubble") {
                        if let problemReport, ProblemReporter.hasToken {
                            let report = problemReport()
                            reportStatus = "Sending…"
                            Task {
                                do {
                                    let url = try await ProblemReporter.send(report)
                                    reportStatus = "Sent"
                                    openURL(url)
                                } catch {
                                    reportStatus = error is ProblemReporter.SendError ? "Not sent" : "Saved, sends later"
                                }
                            }
                        } else {
                            openURL(issueURL())
                        }
                    }
                        .font(.caption)
                        .accessibilityHint("Sends this session's problems and log to GitHub as an issue")
                }
                Button("Copy", systemImage: "doc.on.doc") { UIPasteboard.general.string = copyText() }
                    .labelStyle(.iconOnly).font(.caption)
            }
            .padding(.horizontal, 12).padding(.vertical, 6)
            .foregroundStyle(.white)
            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 1) {
                        ForEach(lines) { line in
                            Text(line.text)
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundStyle(color(line.level))
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .id(line.id)
                        }
                    }
                    .padding(.horizontal, 12)
                    .textSelection(.enabled)
                }
                .onChange(of: lines.last?.id) { _, id in if let id { proxy.scrollTo(id, anchor: .bottom) } }
            }
        }
        .background(Color(white: 0.08))
    }

    private func color(_ l: HVMLogLevel) -> Color {
        switch l {
        case .error, .stderr: .red
        case .warning: .orange
        case .debug: .gray
        case .stdout: .green
        default: .white
        }
    }
}
