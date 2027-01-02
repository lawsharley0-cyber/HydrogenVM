import AudioToolbox
import AVFoundation
import SwiftUI

enum DeskApp: String, Identifiable, CaseIterable, Sendable {
    case phone, messages, contacts, calendar, photos, camera, weather, clock, calculator, notes, browser, music, settings
    var id: String { rawValue }
    func title(_ era: DeviceEra) -> String {
        if self == .photos && era.isHolo { return "Gallery" }
        return rawValue.capitalized
    }
}

extension DeviceEra {
    var accent: Color { isHolo ? Holo.blue : Color(red: 0.19, green: 0.35, blue: 0.57) }
    var radius: CGFloat { isHolo ? 1 : 10 }
    var motion: Animation { isHolo ? .easeOut(duration: 0.19) : .spring(duration: 0.36, bounce: 0.1) }
    var applicationTransition: AnyTransition { isHolo ? .scale(scale: 0.9).combined(with: .opacity) : .scale(scale: 0.25).combined(with: .opacity) }
    var type: Font { isHolo ? Holo.body : .old(16, .bold) }
}

/// Android 4's own sounds, from its open source (see AndroidArt). They are short system sounds: the silent switch quiets
/// them, and they leave a game's music and the player's alone. The iPhone look has none: Apple's are not free to use.
@MainActor
enum AndroidSound: String, CaseIterable {
    case tick, lock, unlock, delete, space
    case letter = "key"
    case enter = "return"
    static let key = "device.holo.sounds"
    private static var loaded: [AndroidSound: SystemSoundID] = [:]
    static func file(_ sound: AndroidSound) -> URL? { Bundle.main.url(forResource: "android-" + sound.rawValue, withExtension: "wav") }

    func play(in era: DeviceEra) {
        guard era.isHolo, UserDefaults.standard.object(forKey: Self.key) as? Bool ?? true else { return }
        if Self.loaded[self] == nil, let file = Self.file(self) {
            var id: SystemSoundID = 0
            if AudioServicesCreateSystemSoundID(file as CFURL, &id) == noErr { Self.loaded[self] = id }
        }
        if let id = Self.loaded[self] { AudioServicesPlaySystemSound(id) }
    }
}

/// What the phone around the games shows now.
@MainActor @Observable
final class DeviceDesk {
    /// Android's places on Home. iOS has its recent games under the dock.
    enum Panel { case home, drawer, recents, search }

    var era = DeviceEra.classic
    let choices = ThemeChoices()
    let tones = TonePlayer()
    var current: DeskApp?
    var panel = Panel.home
    var page = 0
    var shade = false
    var locked = false { didSet { if locked != oldValue { (locked ? AndroidSound.lock : .unlock).play(in: era) } } }
    var recent: [DeskApp] = []
    var notices: [String] = []
    var toast: String?
    /// The library shows its Home screen, not one of its pages.
    var onHome = true
    /// Goes up when the Home key is pressed.
    var wentHome = 0
    /// Goes up when the player boots into Android (AndroidPhoneView).
    private(set) var boots = 0
    /// The library, whatever tab is open.
    @ObservationIgnored var toLibrary: () -> Void = {}
    @ObservationIgnored private var toastTimer: Task<Void, Never>?

    var phone = ""
    var math = PocketMath()
    var day = Date()
    var player: AVAudioPlayer?
    var track = ""

    /// Android's click, and the small knock under the finger for those who switched it on.
    func tick(_ sound: AndroidSound = .tick) {
        sound.play(in: era)
        if era.isHolo && UserDefaults.standard.bool(forKey: "device.holo.haptics") {
            UIImpactFeedbackGenerator(style: .light).impactOccurred(intensity: 0.55)
        }
    }
    func select(_ theme: DeviceEra) {
        choices.load(theme)
        guard era != theme else { return }
        era = theme
        panel = .home
        page = 0
    }
    func replace(_ part: ThemePart, with data: Data?, for theme: DeviceEra) throws {
        try choices.update(part, data: data, era: theme)
    }
    /// `rings`: with the notification sound, on Android.
    func notify(_ text: String, rings: Bool = false) {
        notices = [text] + notices.prefix(19)
        guard era.isHolo else { return }
        if rings { tones.play(UserDefaults.standard.string(forKey: AndroidTone.noticeKey) ?? AndroidTone.noticeFirst) }
        toast = text
        toastTimer?.cancel()
        toastTimer = Task { [weak self] in
            try? await Task.sleep(for: .seconds(2.4))
            if !Task.isCancelled { self?.toast = nil }
        }
    }
    func open(_ app: DeskApp) {
        tick()
        recent.removeAll { $0 == app }
        recent.insert(app, at: 0)
        shade = false
        current = app
    }

    // MARK: The three keys

    func home() {
        tick()
        (current, shade, panel, page) = (nil, false, .home, 0)
        wentHome += 1
        toLibrary()
    }
    /// The library opens it, so its page comes to the front first.
    func bootAndroid() {
        home()
        Task {
            try? await Task.sleep(for: .milliseconds(300))
            boots += 1
        }
    }
    func showRecents() {
        let again = panel == .recents && current == nil && !shade
        home()
        if !again { panel = .recents }
    }
    /// `inSettings`: the settings' first page leads back to Home.
    func back(inSettings: Bool) {
        tick()
        if shade { shade = false }
        else if current != nil { current = nil }
        else if PageStack.back() { return }
        else if inSettings { toLibrary() }
        else if panel != .home { panel = .home }
        else { page = 0 }
    }
}

/// The pages that lie on each other in the open tab. The Back key goes through them whatever put them there.
@MainActor
enum PageStack {
    static func back() -> Bool {
        let window = UIApplication.shared.connectedScenes.compactMap { ($0 as? UIWindowScene)?.keyWindow }.first
        guard let root = window?.rootViewController, let stack = open(in: root) else { return false }
        return stack.popViewController(animated: true) != nil
    }
    private static func open(in page: UIViewController) -> UINavigationController? {
        if let stack = page as? UINavigationController, stack.viewIfLoaded?.window != nil { return stack }
        if let tabs = page as? UITabBarController { return tabs.selectedViewController.flatMap(open(in:)) }
        for child in page.children { if let stack = open(in: child) { return stack } }
        return nil
    }
}

struct DeviceShell<Content: View>: View {
    let era: DeviceEra
    let atLibrary: Bool
    let library: () -> Void
    let settings: () -> Void
    @ViewBuilder let content: Content
    @State private var desk = DeviceDesk()
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @AppStorage("device.lockOnStart") private var lockOnStart = false
    @AppStorage("device.alarm") private var alarm = 0.0
    @AppStorage(Wallpaper.key) private var wallpaper = Wallpaper.ocean.rawValue
    @AppStorage("device.wallpaper.holo") private var sky = WallpaperStore.holoFirst
    @State private var started = false
    @State private var charging = false

    private func open(_ app: DeskApp) {
        if app == .settings { desk.current = nil; desk.shade = false; settings() } else { desk.open(app) }
    }

    var body: some View {
        let covered = desk.current != nil || desk.shade || desk.locked
        VStack(spacing: 0) {
            ZStack {
                // Up to the edges of the screen: the bars and lists inside know themselves what to keep free.
                content.ignoresSafeArea(.container).accessibilityHidden(covered).disabled(covered)
                if let current = desk.current {
                    PocketWindow(app: current).id(current).transition(era.applicationTransition).zIndex(2)
                        .accessibilityHidden(desk.shade || desk.locked)
                }
                if desk.shade { DeskShade(open: open).transition(.move(edge: .top)).zIndex(3) }
                if desk.locked { DeskLock().background { backdrop.ignoresSafeArea() }.transition(.opacity).zIndex(4) }
            }
            .frame(maxHeight: .infinity)
            if era.isHolo && !desk.locked {
                HoloKeys(back: { desk.back(inSettings: !atLibrary) }, home: desk.home, recents: desk.showRecents)
            }
        }
        .modifier(StatusRow(look: look, pull: desk.locked ? nil : { desk.shade.toggle() }))
        .overlay(alignment: .bottom) {
            if let toast = desk.toast, era.isHolo, !desk.locked {
                Text(toast).font(Holo.detail).foregroundStyle(.white)
                    .padding(.horizontal, 18).padding(.vertical, 10)
                    .background(Holo.panel.opacity(0.9), in: Capsule())
                    .padding(.bottom, 120).allowsHitTesting(false)
            }
        }
        .environment(desk)
        .environment(\.androidAppearance, era.isHolo)
        .animation(reduceMotion ? nil : era.motion, value: desk.current)
        .animation(reduceMotion ? nil : era.motion, value: desk.shade)
        .animation(reduceMotion ? nil : era.motion, value: desk.locked)
        .onChange(of: era, initial: true) { _, theme in desk.select(theme) }
        .onAppear {
            desk.toLibrary = library
            guard !started else { return }
            started = true
            desk.select(era)
            desk.locked = lockOnStart
            charging = UIDevice.current.batteryState == .charging
        }
        .onReceive(NotificationCenter.default.publisher(for: UIDevice.batteryStateDidChangeNotification)) { _ in
            let now = UIDevice.current.batteryState == .charging
            if now && !charging { desk.notify("Charging") }
            charging = now
        }
        .onChange(of: desk.locked) { _, value in
            if value { desk.shade = false }
        }
        .task(id: alarm) {
            guard alarm > 0 else { return }
            do { try await Task.sleep(for: .seconds(max(0, alarm-Date.now.timeIntervalSince1970))) }
            catch { return }
            guard !Task.isCancelled else { return }
            alarm = 0
            UINotificationFeedbackGenerator().notificationOccurred(.warning)
            desk.notify("Clock alarm")
            if era.isHolo { desk.tones.ring(UserDefaults.standard.string(forKey: AndroidTone.alarmKey) ?? AndroidTone.alarmFirst) } else { desk.shade = true }
        }
        .alert("Alarm", isPresented: Binding(get: { desk.tones.isRinging }, set: { if !$0 { desk.tones.stop() } })) {
            Button("Dismiss") { desk.tones.stop() }
        }
    }

    private var look: StatusBar6.Look {
        if era.isHolo || desk.shade { return .black }
        if desk.locked { return .glass }
        return desk.current == nil && atLibrary && desk.onHome ? .glass : .tinted
    }
    @ViewBuilder private var backdrop: some View {
        if era.isHolo && sky == "sky" { HoloSky() }
        else { WallpaperView(name: era.isHolo ? sky : wallpaper) }
    }
}

/// Blue light drifting through the dark, after the wallpapers that phones of that year came with.
struct HoloSky: View {
    var body: some View {
        Canvas { context, size in
            context.fill(Path(CGRect(origin: .zero, size: size)), with: .linearGradient(
                Gradient(colors: [Color(red: 0.01, green: 0.07, blue: 0.16), Color(red: 0.01, green: 0.28, blue: 0.47), Color(red: 0, green: 0.05, blue: 0.13)]),
                startPoint: CGPoint(x: size.width, y: 0), endPoint: CGPoint(x: 0, y: size.height)))
            // The same lights each time, without keeping a picture.
            var seed: UInt64 = 0x2012
            func next() -> CGFloat { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return CGFloat(seed >> 40) / CGFloat(1 << 24) }
            let long = max(size.width, size.height)
            context.blendMode = .plusLighter
            for _ in 0..<9 {   // beams from above
                let x = next() * size.width * 1.4 - size.width * 0.2, wide = 14 + next() * 60
                var beam = Path()
                beam.move(to: CGPoint(x: x, y: -10))
                beam.addLine(to: CGPoint(x: x + wide, y: -10))
                beam.addLine(to: CGPoint(x: x + wide * 1.8 - long * 0.35, y: size.height))
                beam.addLine(to: CGPoint(x: x - long * 0.35, y: size.height))
                context.fill(beam, with: .linearGradient(Gradient(colors: [Holo.blue.opacity(0.15), .clear]), startPoint: .zero, endPoint: CGPoint(x: 0, y: size.height * 0.9)))
            }
            for _ in 0..<70 {
                let across = 3 + next() * next() * long * 0.09, at = CGPoint(x: next() * size.width, y: next() * size.height)
                let spot = CGRect(x: at.x - across / 2, y: at.y - across / 2, width: across, height: across)
                context.fill(Path(ellipseIn: spot), with: .radialGradient(Gradient(colors: [Holo.blue.opacity(0.10 + 0.25 * next()), Holo.blue.opacity(0.03)]),
                                                                       center: at, startRadius: 0, endRadius: across / 2))
            }
        }
        .ignoresSafeArea()
        .accessibilityHidden(true)
    }
}

/// Bold hours and thin minutes, with the date in small capitals.
struct HoloClock: View {
    var size: CGFloat = 84
    var body: some View {
        TimelineView(.everyMinute) { tick in
            // 24 hours or AM and PM, as the phone has it.
            let parts = tick.date.formatted(date: .omitted, time: .shortened).split(whereSeparator: { !$0.isNumber })
            VStack(spacing: 0) {
                HStack(spacing: size * 0.05) {
                    Text(parts.first.map(String.init) ?? "").font(.custom("Roboto-Bold", fixedSize: size))
                    Text(parts.dropFirst().first.map(String.init) ?? "").font(.custom("Roboto-Thin", fixedSize: size))
                }.lineLimit(1).minimumScaleFactor(0.5)
                Text(tick.date.formatted(.dateTime.weekday(.abbreviated).month(.wide).day()).uppercased())
                    .font(.custom("Roboto-Regular", fixedSize: size * 0.17)).kerning(0.6).opacity(0.9)
            }
            .foregroundStyle(.white).shadow(color: .black.opacity(0.5), radius: 3, y: 1)
            .accessibilityElement(children: .ignore).accessibilityLabel(tick.date.formatted(date: .complete, time: .shortened))
        }
    }
}

// MARK: - Pulled down from the top

struct DeskShade: View {
    let open: (DeskApp) -> Void
    @Environment(DeviceDesk.self) private var desk

    var body: some View {
        VStack(spacing: 0) {
            if desk.era.isHolo { ice } else { classic }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .buttonStyle(.plain).environment(\.colorScheme, .dark).foregroundStyle(.white)
        .gesture(DragGesture(minimumDistance: 30).onEnded { if $0.translation.height < -40 { desk.shade = false } })
    }

    // MARK: Android 4: the date, two buttons, the messages, and a handle

    private var ice: some View {
        VStack(spacing: 0) {
            HStack(spacing: 18) {
                Text(Date.now.formatted(.dateTime.weekday(.wide).month(.wide).day()).uppercased()).font(.custom("Roboto-Regular", fixedSize: 13)).foregroundStyle(Color(white: 0.75))
                Spacer()
                Button { desk.shade = false; desk.locked = true } label: { Image(systemName: "lock.fill").frame(width: 34, height: 44) }.accessibilityLabel("Lock")
                Button { open(.settings) } label: { Image(systemName: "slider.vertical.3").frame(width: 34, height: 44) }.accessibilityLabel("Settings")
                Button { desk.notices.removeAll() } label: { HoloPicture("clear").frame(width: 32, height: 44) }.accessibilityLabel("Clear")
                    .opacity(desk.notices.isEmpty ? 0 : 1)
            }.padding(.horizontal, 14).background(Color(white: 0.06))
            Rectangle().fill(Color(white: 0.18)).frame(height: 1)
            ScrollView {
                LazyVStack(spacing: 0) {
                    ForEach(desk.notices.indices, id: \.self) { i in row("gamecontroller.fill", desk.notices[i]) {} }
                    ForEach(desk.recent.prefix(5)) { app in
                        Button { open(app) } label: { line { DeskArt(app: app, size: 38).frame(width: 64, height: 64).background(Color(white: 0.16)) } words: { app.title(.holo) } under: { "Recent" } }
                    }
                }
            }
            if desk.notices.isEmpty && desk.recent.isEmpty {
                Text("No notifications").font(Holo.body).foregroundStyle(Color(white: 0.5)).padding(.bottom, 60)
            }
            Button { desk.shade = false } label: {
                Rectangle().fill(Color(white: 0.10)).frame(height: 30)
                    .overlay(alignment: .bottom) { Rectangle().fill(Holo.blue).frame(height: 2) }
                    .overlay { Capsule().fill(Color(white: 0.45)).frame(width: 40, height: 3) }
            }.accessibilityLabel("Close")
        }.background(Color.black.opacity(0.94).ignoresSafeArea())
    }
    private func row(_ symbol: String, _ text: String, _ action: @escaping () -> Void) -> some View {
        line { Image(systemName: symbol).font(.system(size: 22)).frame(width: 64, height: 64).background(Color(white: 0.16)) } words: { text } under: { "HydrogenVM" }
    }
    private func line<Picture: View>(@ViewBuilder _ picture: () -> Picture, words: () -> String, under: () -> String) -> some View {
        HStack(spacing: 12) {
            picture()
            VStack(alignment: .leading, spacing: 2) {
                Text(words()).font(Holo.body).lineLimit(2)
                Text(under()).font(Holo.detail).foregroundStyle(Color(white: 0.6))
            }
            Spacer(minLength: 8)
        }
        .frame(minHeight: 64).background(Color(white: 0.07))
        .overlay(alignment: .bottom) { Rectangle().fill(Color(white: 0.2)).frame(height: 1) }
        .contentShape(.rect)
    }

    // MARK: iOS 6: linen, with a strip of glass over each part

    private var classic: some View {
        VStack(spacing: 0) {
            ScrollView {
                LazyVStack(spacing: 0) {
                    strip("Today", symbol: "calendar", clear: nil)
                    Text(Date.now.formatted(.dateTime.weekday(.wide).month(.wide).day())).font(.old(17, .bold))
                        .frame(maxWidth: .infinity, alignment: .leading).padding(14)
                    strip("HydrogenVM", symbol: "gamecontroller.fill", clear: desk.notices.isEmpty ? nil : { desk.notices.removeAll() })
                    if desk.notices.isEmpty { Text("No New Notifications").font(.old(16, .bold)).foregroundStyle(Color(white: 0.6)).padding(18) }
                    ForEach(desk.notices.indices, id: \.self) { i in
                        Text(desk.notices[i]).font(.old(15, .bold)).frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, 14).padding(.vertical, 12)
                            .overlay(alignment: .bottom) { Rectangle().fill(.black.opacity(0.4)).frame(height: 1).shadow(color: .white.opacity(0.18), radius: 0, y: 1) }
                    }
                    if !desk.recent.isEmpty {
                        strip("Recent apps", symbol: "clock.fill", clear: nil)
                        ScrollView(.horizontal) {
                            HStack(spacing: 6) { ForEach(desk.recent) { app in Button { open(app) } label: { DeskIcon(app: app, size: 54).frame(width: 78) } } }.padding(12)
                        }.scrollIndicators(.hidden)
                    }
                    HStack(spacing: 10) {
                        Button("Settings") { open(.settings) }.barButton()
                        Button("Lock") { desk.shade = false; desk.locked = true }.barButton()
                    }.padding(16)
                }
            }
            // The handle to push it up again.
            Button { desk.shade = false } label: {
                VStack(spacing: 3) { ForEach(0..<3, id: \.self) { _ in Capsule().fill(.white.opacity(0.45)).frame(width: 34, height: 2) } }
                    .frame(maxWidth: .infinity).frame(height: 32)
                    .background { LinearGradient(colors: [Color(white: 0.24), Color(white: 0.10)], startPoint: .top, endPoint: .bottom).ignoresSafeArea(edges: .bottom) }
                    .overlay(alignment: .top) { Rectangle().fill(.white.opacity(0.25)).frame(height: 1) }
            }.accessibilityLabel("Close")
        }.background { LinenView().ignoresSafeArea() }
    }
    private func strip(_ title: String, symbol: String, clear: (() -> Void)?) -> some View {
        HStack(spacing: 8) {
            Image(systemName: symbol).font(.system(size: 13, weight: .bold)).frame(width: 22)
            Text(title).font(.old(15, .bold))
            Spacer()
            if let clear { Button(action: clear) { Image(systemName: "xmark.circle.fill").font(.system(size: 17)).frame(width: 40, height: 28) }.accessibilityLabel("Clear") }
        }
        .shadow(color: .black.opacity(0.7), radius: 0, y: -1)
        .padding(.leading, 8).frame(height: 28)
        .background(LinearGradient(colors: [Color(white: 0.42).opacity(0.75), Color(white: 0.18).opacity(0.75)], startPoint: .top, endPoint: .bottom))
        .overlay(alignment: .top) { Rectangle().fill(.white.opacity(0.28)).frame(height: 1) }
        .overlay(alignment: .bottom) { Rectangle().fill(.black.opacity(0.6)).frame(height: 1) }
    }
}

/// The dark cloth under everything in iOS 5 and 6.
struct LinenView: View {
    var body: some View {
        Image(uiImage: SurfaceImage.tile(.linen)).resizable(resizingMode: .tile).accessibilityHidden(true)
    }
}

// MARK: - The lock screen

struct DeskLock: View {
    @Environment(DeviceDesk.self) private var desk
    @State private var drag = CGSize.zero
    @Environment(\.accessibilityReduceMotion) private var reduce
    private func unlock() { desk.locked = false }

    var body: some View {
        Group { if desk.era.isHolo { ice } else { classic } }
            .foregroundStyle(.white).frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private func slider(_ content: some View) -> some View {
        content.accessibilityElement(children: .ignore).accessibilityLabel("Unlock").accessibilityAddTraits(.isButton).accessibilityAction { unlock() }
    }

    private var classic: some View {
        VStack(spacing: 0) {
            TimelineView(.everyMinute) { tick in
                VStack(spacing: 2) {
                    Text(tick.date.formatted(date: .omitted, time: .shortened).filter { $0.isNumber || $0.isPunctuation })
                        .font(.custom("HelveticaNeue-Light", fixedSize: 66)).lineLimit(1).minimumScaleFactor(0.6)
                    Text(tick.date.formatted(.dateTime.weekday(.wide).month(.wide).day())).font(.old(fixed: 17))
                }
                .shadow(color: .black, radius: 0, y: -1)
                .padding(.vertical, 8).frame(maxWidth: .infinity).background { blackGlass }
            }
            if let latest = desk.notices.first {
                Text(latest).font(.old(16, .bold)).lineLimit(2).padding(12).frame(maxWidth: .infinity, alignment: .leading)
                    .background(.black.opacity(0.6), in: RoundedRectangle(cornerRadius: 8)).padding(14)
            }
            Spacer(minLength: 4)
            GeometryReader { place in
                let reach = max(1, place.size.width - 74)
                slider(ZStack(alignment: .leading) {
                    RoundedRectangle(cornerRadius: 12).fill(LinearGradient(colors: [.black.opacity(0.85), Color(white: 0.16).opacity(0.8)], startPoint: .top, endPoint: .bottom))
                        .overlay { RoundedRectangle(cornerRadius: 12).strokeBorder(.white.opacity(0.16)) }
                    SlideWords().padding(.leading, 70).frame(maxWidth: .infinity).opacity(1 - 2.2 * drag.width / reach)
                    RoundedRectangle(cornerRadius: 9).fill(LinearGradient(stops: [.init(color: .white, location: 0), .init(color: Color(white: 0.86), location: 0.5), .init(color: Color(white: 0.72), location: 0.5), .init(color: Color(white: 0.82), location: 1)], startPoint: .top, endPoint: .bottom))
                        .overlay { Image(systemName: "arrow.right").font(.system(size: 26, weight: .heavy)).foregroundStyle(Color(white: 0.45)).shadow(color: .white, radius: 0, y: 1) }
                        .frame(width: 68, height: 46).padding(3).offset(x: drag.width)
                        .gesture(DragGesture().onChanged { drag.width = min(reach, max(0, $0.translation.width)) }.onEnded { _ in
                            if drag.width > reach * 0.85 { unlock() }
                            withAnimation(reduce ? nil : .spring) { drag = .zero }
                        })
                })
            }
            .frame(height: 52).padding(.horizontal, 20).padding(.vertical, 22).background { blackGlass.ignoresSafeArea(edges: .bottom) }
        }
    }
    private var blackGlass: some View {
        LinearGradient(stops: [.init(color: .white.opacity(0.24), location: 0), .init(color: .white.opacity(0.10), location: 0.5), .init(color: .clear, location: 0.5)], startPoint: .top, endPoint: .bottom)
            .background(.black.opacity(0.55))
            .overlay(alignment: .top) { Rectangle().fill(.white.opacity(0.25)).frame(height: 1) }
            .overlay(alignment: .bottom) { Rectangle().fill(.black.opacity(0.7)).frame(height: 1) }
    }

    private var ice: some View {
        VStack(spacing: 0) {
            HoloClock(size: 96).padding(.top, 60)
            if let latest = desk.notices.first { Text(latest).font(Holo.body).lineLimit(2).padding(.top, 22).padding(.horizontal, 24) }
            Spacer(minLength: 4)
            slider(ZStack {
                let moving = drag != .zero
                Circle().strokeBorder(.white.opacity(moving ? 0.6 : 0.18), lineWidth: 2).frame(width: 236, height: 236)
                HoloPicture("lock-unlock").frame(width: 108, height: 108).opacity(moving ? 1 : 0.5).offset(x: 118)
                    .background { if moving { Circle().fill(.white.opacity(0.18)).frame(width: 62, height: 62).offset(x: 118) } }
                HoloPicture("lock-handle").frame(width: 108, height: 108).contentShape(.circle).offset(drag)
                    .gesture(DragGesture().onChanged { value in
                        let far = hypot(value.translation.width, value.translation.height), part = min(1, 118 / max(1, far))
                        drag = CGSize(width: value.translation.width * part, height: value.translation.height * part)
                    }.onEnded { _ in
                        if hypot(drag.width, drag.height) > 92 { unlock() }
                        withAnimation(reduce ? nil : .spring) { drag = .zero }
                    })
            }).padding(.bottom, 46)
        }
    }
}

/// "slide to unlock", with a light that runs over it.
private struct SlideWords: View {
    @Environment(\.accessibilityReduceMotion) private var reduce
    var body: some View {
        let words = Text("slide to unlock").font(.custom("HelveticaNeue-Light", fixedSize: 23)).lineLimit(1).minimumScaleFactor(0.6)
        TimelineView(.animation(minimumInterval: 1 / 30, paused: reduce)) { tick in
            let at = reduce ? 0.5 : tick.date.timeIntervalSinceReferenceDate.truncatingRemainder(dividingBy: 2.6) / 2.6 * 1.6 - 0.3
            words.foregroundStyle(LinearGradient(stops: [.init(color: Color(white: 0.36), location: max(0, min(1, at - 0.22))), .init(color: .white, location: max(0, min(1, at))),
                                                         .init(color: Color(white: 0.36), location: max(0, min(1, at + 0.22)))], startPoint: .leading, endPoint: .trailing))
        }
    }
}

// MARK: - Settings

struct DevicePreferences: View {
    @Environment(DeviceDesk.self) private var desk
    @AppStorage("device.lockOnStart") private var lock = false
    @AppStorage("device.overlayNavigation") private var navigation = false
    @AppStorage("device.holo.haptics") private var haptics = false
    @AppStorage(AndroidSound.key) private var sounds = true
    @AppStorage(HoloWidget.key) private var widget = HoloWidget.digital.rawValue
    var body: some View {
        GlossForm {
            GlossSection {
                NavigationLink("Wallpaper") { WallpaperPage(holo: desk.era.isHolo) }
                NavigationLink("App icons") { BuiltInIcons() }
                if desk.era.isHolo {
                    Picker("Clock on Home", selection: $widget) { ForEach(HoloWidget.allCases) { Text($0.title).tag($0.rawValue) } }
                }
                Toggle("Lock screen when the app starts", isOn: $lock).accessibilityIdentifier("device-lock-on-start")
                if desk.era.isHolo {
                    Toggle("Keys under Android games", isOn: $navigation)
                    Toggle("Touch and lock sounds", isOn: $sounds).accessibilityIdentifier("device-sounds")
                    Toggle("Vibrate on touch", isOn: $haptics)
                    NavigationLink("Alarm sound") { TonePage(title: "Alarm sound", key: AndroidTone.alarmKey, first: AndroidTone.alarmFirst, kinds: [.alarms, .ringtones]) }
                    NavigationLink("Notification sound") { TonePage(title: "Notification sound", key: AndroidTone.noticeKey, first: AndroidTone.noticeFirst, kinds: [.notifications]) }
                }
            } header: { Text("Home screen") } footer: {
                Text("Pull down from the top of the screen for messages and the lock. The lock is only for the looks: it protects nothing.")
            }
            .listRowBackground(GlossRow())
        }.glossList().navigationTitle("Home screen").navigationBarTitleDisplayMode(.inline).id(desk.era)
    }
}

/// The clock on Android's Home screen.
enum HoloWidget: String, CaseIterable, Identifiable {
    case digital, analog, none
    static let key = "device.widget.kind"
    var id: String { rawValue }
    var title: String {
        switch self {
        case .digital: "Digital"
        case .analog: "Analog"
        case .none: "None"
        }
    }
}

struct DeviceFields: ViewModifier {
    let era: DeviceEra
    func body(content: Content) -> some View {
        if era.isHolo { content.textFieldStyle(HoloInput()).toggleStyle(HoloSwitch()) }
        else { content.textFieldStyle(.roundedBorder).toggleStyle(GlossSwitchStyle()) }
    }
}
