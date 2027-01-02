import SwiftUI

/// What a game needs that was opened from Android's home screen, to go back there and wait.
struct AndroidVisit {
    enum Page { case home, recents }
    let games: [InstalledApp]
    /// The game isn't waited for any longer: another one was chosen, or none.
    let left: (InstalledApp?) -> Void
}

/// "Boot into Android" (docs/ANDROID_ENVIRONMENT.md): Android 4's own home screen and its own apps. Every app runs in a
/// session of its own. When one opens another, it ends, and here the next one starts.
@Observable
@MainActor
final class AndroidPhone {
    /// A build without it, such as one from Xcode, shows no way in.
    nonisolated static var archive: URL? { Bundle.main.url(forResource: "AndroidSystem", withExtension: "zip") }
    static var isIncluded: Bool { archive != nil }
    /// Whether the library's "Android" opens Android itself.
    static let tabKey = "android.tabBoots"

    private nonisolated static var folder: URL { URL.applicationSupportDirectory.appending(path: "HydrogenVM", directoryHint: .isDirectory) }
    /// Android's own files, made from the archive.
    private nonisolated static var system: URL { folder.appending(path: "AndroidSystem", directoryHint: .isDirectory) }
    /// What its apps keep: where the icons are, the alarms, the Calculator's history.
    private nonisolated static var home: URL { folder.appending(path: "AndroidPhone", directoryHint: .isDirectory) }

    private nonisolated static var files: URL { home.appending(path: "data/system", directoryHint: .isDirectory) }
    /// What games put into the status bar (runtime/android/JavaNotices.cpp).
    nonisolated static var notices: String { files.appending(path: "notifications.txt").path(percentEncoded: false) }
    /// How a game looked when it was left, for Android's recent apps (Recents.java).
    nonisolated static func keep(_ picture: URL, of game: String) {
        let folder = files.appending(path: "recent", directoryHint: .isDirectory), place = folder.appending(path: game)
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try? FileManager.default.removeItem(at: place)
        try? FileManager.default.copyItem(at: picture, to: place)
    }
    /// The games that the player swiped away there since the last time this was asked.
    static func ended() -> Set<String> {
        let list = files.appending(path: "ended.txt")
        let games = (try? String(contentsOf: list, encoding: .utf8)) ?? ""
        try? FileManager.default.removeItem(at: list)
        return Set(games.split(separator: "\n").map(String.init))
    }

    private(set) var frame: CGImage?
    private(set) var glLayer: CALayer?
    private(set) var screenSize = CGSize(width: 320, height: 568)
    private(set) var orientation = GuestOrientation.portrait
    private(set) var problem: String?
    private(set) var finished = false
    /// The game that the player tapped. It opens as from the library: with its own save, mods and settings.
    private(set) var chosen: InstalledApp?

    @ObservationIgnored private var session: HVMSession?
    @ObservationIgnored private var games: [InstalledApp] = []
    @ObservationIgnored private var height = 568
    @ObservationIgnored private var closing = false
    @ObservationIgnored private var asleep = false
    @ObservationIgnored private var opensRecents = false

    func start(games: [InstalledApp], place: CGSize, first: AndroidVisit.Page) {
        guard session == nil, !finished, !closing else { return }
        opensRecents = first == .recents
        self.games = games
        if place.width > 0 { height = min(1024, max(480, Int((320 * place.height / place.width).rounded(.down)))) }
        Task { await boot() }
    }

    func again() {
        problem = nil
        Task { await boot() }
    }

    private func boot() async {
        guard let archive = Self.archive else { return problem = "This build of HydrogenVM came without Android." }
        do {
            try await Task.detached(priority: .userInitiated) {
                try FileManager.default.createDirectory(at: Self.home, withIntermediateDirectories: true)
                try Self.install(archive)
            }.value
        } catch { return problem = error.localizedDescription }
        open(Self.launcher, nil)
    }

    /// Quick when it is there already.
    nonisolated static func install(_ archive: URL) throws {
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try HVMEngine.installAndroidSystem(archive.path(percentEncoded: false), into: systemPath)
        // It can be made again at any time, so it needs no room in the player's backups.
        var system = Self.system, values = URLResourceValues()
        values.isExcludedFromBackup = true
        try system.setResourceValues(values)
    }
    nonisolated static var systemPath: String { system.path(percentEncoded: false) }

    private static var launcher: String { system.appending(path: "apps/Launcher.app").path(percentEncoded: false) }

    private func open(_ app: String, _ intent: String?) {
        guard !closing else { return finished = true }
        let s = HVMSession(bundlePath: app, homePath: Self.home.path(percentEncoded: false))
        s.androidSystem = Self.systemPath
        s.androidApps = games.map(\.info.bundlePath)
        s.androidIntent = intent
        s.androidScreenHeight = height
        s.playSession = true
        s.onFrame = { [weak self, weak s] image in
            MainActor.assumeIsolated {
                guard let self, let s, self.session === s else { return }
                self.frame = image
                if self.opensRecents {   // as soon as there is something behind them
                    self.opensRecents = false
                    self.press(187)
                }
                self.screenSize = s.screenSize
                self.orientation = GuestOrientation(rawValue: s.interfaceOrientation) ?? .portrait
            }
        }
        s.onGLLayer = { [weak self, weak s] layer in
            MainActor.assumeIsolated {
                guard let self, let s, self.session === s else { return }
                self.glLayer = layer
            }
        }
        s.onExit = { [weak self, weak s] code, crash in
            MainActor.assumeIsolated {
                guard let self, let s, self.session === s else { return }
                self.ended(app, next: s.nextApp, intent: s.nextIntent, crash: crash, code: code)
            }
        }
        session = s
        s.start()
        if asleep { s.enterBackground() }
    }

    private func ended(_ app: String, next: String?, intent: String?, crash: String?, code: Int) {
        session = nil
        glLayer = nil   // the last picture stays until the next app has one
        if closing { finished = true }
        else if let crash { problem = crash.components(separatedBy: "\n").first ?? crash }
        else if let next {
            if next.hasSuffix("/apps/HydrogenVM.app") { finished = true }   // the icon that leads out
            else if let game = games.first(where: { $0.info.bundlePath == next }) { (chosen, finished) = (game, true) }
            else { open(next, intent) }
        }
        else if app != Self.launcher { open(Self.launcher, nil) }   // Back closed it
        else { problem = "Android\u{2019}s home screen ended (\(code))." }
    }

    func touch(_ phase: HVMTouchPhase, _ point: CGPoint, _ finger: Int) {
        session?.touch(phase, x: Float(point.x), y: Float(point.y), finger: UInt(finger))
    }

    /// Android's numbers: 4 is Back, 3 is Home, 187 is Recent apps.
    func press(_ key: Int32) {
        guard let session else { return }
        session.sendAndroidKey(key, down: true)
        Task { [weak session] in
            try? await Task.sleep(for: .milliseconds(50))
            session?.sendAndroidKey(key, down: false)
        }
    }

    func sleep(_ on: Bool) {
        guard asleep != on else { return }
        asleep = on
        if on { session?.enterBackground() } else { session?.enterForeground() }
    }

    func close() {
        closing = true
        if let session { session.stopGracefully() } else { finished = true }
    }
}

struct AndroidPhoneView: View {
    let games: [InstalledApp]
    var first = AndroidVisit.Page.home
    /// The page is to close, for a game or for none.
    let left: (InstalledApp?) -> Void
    /// It is closed.
    var gone: () -> Void = { OrientationLock.shared.lock(.all) }
    @State private var phone = AndroidPhone()
    @State private var place = CGSize.zero
    @Environment(\.scenePhase) private var phase

    var body: some View {
        VStack(spacing: 0) {
            screen.frame(maxWidth: .infinity, maxHeight: .infinity)
                .onGeometryChange(for: CGSize.self) { $0.size } action: { place = $0 }
            HoloKeys(back: { phone.press(4) }, home: { phone.press(3) }, recents: { phone.press(187) })
        }
        .environment(\.androidAppearance, true)
        .background(Color.black.ignoresSafeArea())
        .preferredColorScheme(.dark)
        .task {
            OrientationLock.shared.lock(.portrait)
            // The rows above and below settle first: Android's screen is as high as what they leave.
            try? await Task.sleep(for: .milliseconds(150))
            guard !Task.isCancelled else { return }
            phone.start(games: games, place: place, first: first)
            UIDevice.current.isBatteryMonitoringEnabled = true
            while !Task.isCancelled {
                let battery = UIDevice.current   // -1: a simulator has none
                HVMEngine.setBattery(battery.batteryLevel < 0 ? 100 : Int((battery.batteryLevel * 100).rounded()), charging: [.charging, .full].contains(battery.batteryState))
                try? await Task.sleep(for: .seconds(20))
            }
        }
        .onChange(of: phase) { _, now in
            if now == .background { phone.sleep(true) } else if now == .active { phone.sleep(false) }
        }
        .onChange(of: phone.finished) { _, done in
            guard done else { return }
            left(phone.chosen)
        }
        .onDisappear {
            if !phone.finished { phone.close() }
            gone()
        }
    }

    @ViewBuilder private var screen: some View {
        if let problem = phone.problem {
            VStack(alignment: .leading, spacing: 16) {
                Text("Android stopped").font(Holo.title).foregroundStyle(Holo.blue)
                Text(problem).font(Holo.body).textSelection(.enabled)
                HStack {
                    Button("Start again") { phone.again() }.frame(maxWidth: .infinity, minHeight: 48)
                    Button("Leave") { phone.close() }.frame(maxWidth: .infinity, minHeight: 48)
                }.font(Holo.body).buttonStyle(.plain)
            }.padding(24).background(Holo.panel).padding(24).foregroundStyle(.white)
        } else if phone.frame != nil || phone.glLayer != nil {
            EmulatorScreen(image: phone.frame, glLayer: phone.glLayer, guestSize: phone.screenSize, orientation: phone.orientation,
                           onTouch: { phone.touch($0, $1, $2) })
        } else {
            VStack(spacing: 20) {
                Text("android").font(.custom("Roboto-Light", fixedSize: 44)).foregroundStyle(.white)
                ProgressView().tint(Holo.blue)
            }.accessibilityElement(children: .combine).accessibilityLabel("Android is starting")
        }
    }
}
