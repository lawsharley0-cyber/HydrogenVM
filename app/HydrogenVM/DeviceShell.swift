import SwiftUI
import AVFoundation

enum DeskApp: String, Identifiable, CaseIterable, Sendable {
    case phone, messages, contacts, calendar, photos, camera, weather, clock, calculator, notes, browser, music, settings
    var id: String { rawValue }
    func title(_ era: DeviceEra) -> String {
        if self == .photos && era.isHolo { return "Gallery" }
        return rawValue.capitalized
    }
    var art: (String, Color) {
        switch self {
        case .phone: ("phone.fill", .green)
        case .messages: ("message.fill", Color(red: 0.28, green: 0.82, blue: 0.14))
        case .contacts: ("person.crop.rectangle.fill", .orange)
        case .calendar: ("calendar", .red)
        case .photos: ("camera.macro", .yellow)
        case .camera: ("camera.fill", .gray)
        case .weather: ("cloud.sun.fill", .blue)
        case .clock: ("clock.fill", .black)
        case .calculator: ("plus.forwardslash.minus", .orange)
        case .notes: ("note.text", .yellow)
        case .browser: ("globe.americas.fill", .cyan)
        case .music: ("music.note", .orange)
        case .settings: ("gearshape.fill", .gray)
        }
    }
}

extension DeviceEra {
    var accent: Color { isHolo ? Holo.blue : Color(red: 0.19, green: 0.35, blue: 0.57) }
    var bar: LinearGradient {
        LinearGradient(colors: isHolo ? [Color(white: 0.2), Color(white: 0.14)] :
            [Color(white: 0.78), Color(red: 0.48, green: 0.58, blue: 0.71), accent], startPoint: .top, endPoint: .bottom)
    }
    var radius: CGFloat { isHolo ? 1 : 10 }
    var motion: Animation { isHolo ? .easeOut(duration: 0.19) : .spring(duration: 0.36, bounce: 0.1) }
    var applicationTransition: AnyTransition { isHolo ? .move(edge: .trailing).combined(with: .opacity) : .scale(scale: 0.45).combined(with: .opacity) }
    var type: Font { isHolo ? Holo.body : .old(16, .bold) }
}

@MainActor @Observable
final class DeviceDesk {
    var era = DeviceEra.classic
    let choices = ThemeChoices()
    var current: DeskApp?
    var launcher = false
    var shade = false
    var locked = false
    var recent: [DeskApp] = []
    var notices: [String] = []
    var toast: String?
    @ObservationIgnored private var toastTimer: Task<Void, Never>?
    func tick() {
        if era.isHolo && UserDefaults.standard.bool(forKey: "device.holo.haptics") {
            UIImpactFeedbackGenerator(style: .light).impactOccurred(intensity: 0.55)
        }
        sound(.button)
    }
    var phone = ""
    var math = PocketMath()
    var day = Date()
    var player: AVAudioPlayer?
    var track = ""
    @ObservationIgnored private var sounds: [DeviceCue: AVAudioPlayer] = [:]

    func select(_ theme: DeviceEra) {
        choices.load(theme)
        guard era != theme else { return }
        for player in sounds.values { player.stop() }
        sounds.removeAll()
        era = theme
    }
    func replace(_ part: ThemePart, with data: Data?, for theme: DeviceEra) throws {
        try choices.update(part, data: data, era: theme)
        guard era == theme else { return }
        if case .effect(let cue) = part {
            sounds.removeValue(forKey: cue)?.stop()
            sound(cue, preview: true)
        }
    }

    func sound(_ cue: DeviceCue, preview: Bool = false) {
        let prefs = UserDefaults.standard
        let key = era.soundKey
        guard !prefs.bool(forKey: key + ".mute"),
              preview || !prefs.bool(forKey: key + ".off." + cue.id) else { return }
        if sounds[cue] == nil {
            let part = ThemePart.effect(cue)
            if choices.custom.contains(part),
               let data = try? ThemeFiles.read(era.files.location(for: part.id), limit: part.limit) {
                sounds[cue] = try? AVAudioPlayer(data: data)
            }
            if sounds[cue] == nil { sounds[cue] = try? AVAudioPlayer(data: cue.wave(era)) }
        }
        guard let audio = sounds[cue] else { return }
        audio.volume = (prefs.object(forKey: key + ".level") as? NSNumber)?.floatValue ?? 0.55
        audio.currentTime = 0
        audio.play()
    }
    func notify(_ text: String, cue: DeviceCue = .notification) {
        notices = [text] + notices.prefix(19)
        sound(cue)
        if era.isHolo {
            toast = text
            toastTimer?.cancel()
            toastTimer = Task { [weak self] in
                try? await Task.sleep(for: .seconds(2.4))
                if !Task.isCancelled { self?.toast = nil }
            }
        }
    }
    func open(_ app: DeskApp) {
        tick()
        recent.removeAll { $0 == app }
        recent.insert(app, at: 0)
        shade = false
        current = app
    }
    func home() {
        current = nil
        shade = false
        launcher = false
        sound(.button)
    }
}

struct DeviceShell<Content: View>: View {
    let era: DeviceEra
    let settings: () -> Void
    @ViewBuilder let content: Content
    @State private var desk = DeviceDesk()
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @AppStorage("device.lockOnStart") private var lockOnStart = false
    @AppStorage("device.alarm") private var alarm = 0.0
    @AppStorage(Wallpaper.key) private var wallpaper = Wallpaper.ocean.rawValue
    @AppStorage("device.wallpaper.holo") private var sky = "sky"
    @State private var started = false
    @State private var charging = false

    private func open(_ app: DeskApp) {
        if app == .settings { desk.home(); settings() } else { desk.open(app) }
    }

    var body: some View {
        VStack(spacing: 0) {
            if !desk.locked {
                StatusBar6()
                    .contentShape(.rect)
                    .onTapGesture { desk.shade.toggle() }
                    .gesture(DragGesture(minimumDistance: 6).onEnded { if $0.translation.height > 0 { desk.shade = true } })
                    .accessibilityAddTraits(.isButton)
                    .accessibilityHint("Open notifications and quick settings")
            }
            ZStack {
                content.frame(maxHeight: .infinity)
                    .accessibilityHidden(desk.current != nil || desk.launcher || desk.shade || desk.locked)
                    .disabled(desk.current != nil || desk.launcher || desk.shade || desk.locked)
                if desk.launcher {
                    VStack(spacing: 0) {
                        DeskTitle(title: era.isHolo ? "APPS" : "Applications", back: desk.home)
                        DeskGrid(open: open)
                    }.background { backdrop }.transition(era.applicationTransition).zIndex(1)
                    .accessibilityHidden(desk.shade || desk.locked || desk.current != nil)
                }
                if let current = desk.current {
                    PocketWindow(app: current).id(current).transition(era.applicationTransition).zIndex(2)
                        .accessibilityHidden(desk.shade || desk.locked)
                }
                if desk.shade {
                    DeskShade(open: open).transition(.move(edge: .top)).zIndex(3)
                }
                if desk.locked {
                    DeskLock().background { backdrop }.transition(.opacity).zIndex(4)
                }
            }.clipped()
        }
        .overlay(alignment: .bottom) {
            if let toast = desk.toast, era.isHolo, !desk.locked {
                Text(toast).font(Holo.detail).foregroundStyle(.white)
                    .padding(.horizontal, 18).padding(.vertical, 10)
                    .background(Holo.panel.opacity(0.8), in: Capsule())
                    .padding(.bottom, 55).allowsHitTesting(false)
            }
        }
        .environment(desk)
        .environment(\.androidAppearance, era.isHolo)
        .statusBarHidden()
        .animation(reduceMotion ? nil : era.motion, value: desk.current)
        .animation(reduceMotion ? nil : era.motion, value: desk.launcher)
        .animation(reduceMotion ? nil : era.motion, value: desk.shade)
        .animation(reduceMotion ? nil : era.motion, value: desk.locked)
        .onChange(of: era, initial: true) { _, theme in desk.select(theme) }
        .onAppear {
            guard !started else { return }
            started = true
            desk.select(era)
            desk.locked = lockOnStart
            desk.sound(.startup)
            charging = UIDevice.current.batteryState == .charging
        }
        .onReceive(NotificationCenter.default.publisher(for: UIDevice.batteryStateDidChangeNotification)) { _ in
            let now = UIDevice.current.batteryState == .charging
            if now && !charging { desk.notify("Charging", cue: .charging) }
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
            desk.notify("Clock alarm", cue: .ringtone)
            desk.shade = true
        }
    }
    @ViewBuilder private var backdrop: some View {
        if era.isHolo && sky == "sky" { HoloSky() }
        else { WallpaperView(name: era.isHolo ? sky : wallpaper) }
    }
}

struct HoloSky: View {
    var body: some View {
        LinearGradient(colors: [Color(red: 0.04, green: 0.19, blue: 0.34), Color(red: 0, green: 0.49, blue: 0.74), Color(red: 0.01, green: 0.13, blue: 0.31)], startPoint: .topTrailing, endPoint: .bottomLeading)
            .overlay { RadialGradient(colors: [.cyan.opacity(0.53), .clear], center: UnitPoint(x: 0.21, y: 0.33), startRadius: 0, endRadius: 350) }
            .ignoresSafeArea()
    }
}

struct DeskTitle: View {
    let title: String
    var icon: String = "square.grid.3x3.fill"
    let back: () -> Void
    @Environment(DeviceDesk.self) private var desk
    var body: some View {
        HStack {
            Button(action: back) {
                Label("Back", systemImage: "chevron.left").labelStyle(.iconOnly).frame(width: 46, height: 46)
            }.accessibilityIdentifier("desk-back")
            if desk.era.isHolo {
                if let app = desk.current, let image = desk.choices.icons[app] {
                    Image(uiImage: image).resizable().scaledToFit().frame(width: 32, height: 32)
                } else {
                    Image(systemName: icon).frame(width: 32, height: 32)
                        .background(Holo.blue.opacity(0.4), in: RoundedRectangle(cornerRadius: 3))
                }
            } else { Spacer() }
            Text(title).font(desk.era.isHolo ? Holo.title : .old(19,.bold))
                .shadow(color: .black.opacity(0.6), radius: 1, y: 1).lineLimit(1)
            Spacer()
            if desk.era.isHolo {
                Menu {
                    Button("Notifications") { desk.shade = true }
                    Button("Applications") { desk.home(); desk.launcher = true }
                    Button("Home") { desk.home() }
                } label: { Text("⋮").font(.title).frame(width: 46, height: 46) }
                .accessibilityLabel("More options")
            } else {
                Button { desk.shade = true } label: {
                    Image(systemName: "line.3.horizontal").frame(width: 46, height: 46)
                }.accessibilityLabel("Notifications")
            }
        }.buttonStyle(.plain).foregroundStyle(.white).background(desk.era.bar)
        .overlay(alignment: .bottom) { Rectangle().fill(desk.era.isHolo ? desk.era.accent : .black.opacity(0.5)).frame(height: 2) }
    }
}

struct DeskGrid: View {
    let open: (DeskApp) -> Void
    @Environment(DeviceDesk.self) private var desk
    var body: some View {
        ScrollView {
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 0), count: 4), spacing: 17) {
                ForEach(DeskApp.allCases) { app in
                    Button { open(app) } label: { DeskIcon(app: app) }
                        .accessibilityIdentifier("desk-" + app.id)
                }
            }.frame(maxWidth: 580).padding(.vertical, 18)
        }.scrollBounceBehavior(.basedOnSize).buttonStyle(.plain)
    }
}

struct DeskIcon: View {
    let app: DeskApp
    @Environment(DeviceDesk.self) private var desk
    var body: some View {
        let holo = desk.era.isHolo
        let color = app.art.1
        let shape = RoundedRectangle(cornerRadius: holo ? 4 : 12)
        VStack(spacing: 5) {
            ZStack {
                if let picture = desk.choices.icons[app] {
                    Image(uiImage: picture).resizable().scaledToFit()
                } else if app == .calendar {
                    shape.fill(.white)
                    VStack(spacing: 0) {
                        Text(Date.now, format: .dateTime.weekday(.abbreviated)).font(.caption2.bold())
                            .frame(maxWidth: .infinity).background(holo ? Color.green : Color.red)
                        Text(Date.now, format: .dateTime.day()).font(.system(size: 31, weight: .semibold)).foregroundStyle(.black)
                    }.clipShape(shape)
                } else if holo {
                    Image(systemName: app.art.0).resizable().scaledToFit().symbolRenderingMode(.palette)
                        .foregroundStyle(color == .black ? .white : color, .white).padding(3)
                } else {
                    shape.fill(LinearGradient(colors: [color, color, .black.opacity(0.63)], startPoint: .top, endPoint: .bottom))
                        .background(color, in: shape)
                    Image(systemName: app.art.0).font(.system(size: 32, weight: .medium))
                        .foregroundStyle(app == .notes ? Color.brown : Color.white)
                    Ellipse().fill(.white.opacity(0.27)).frame(width: 88, height: 51).offset(y: -22)
                        .frame(width: 56, height: 56).clipShape(shape)
                }
            }.frame(width: 56, height: 56)
            .overlay { if !holo && desk.choices.icons[app] == nil { shape.strokeBorder(.white.opacity(0.44)) } }
            .shadow(color: .black.opacity(0.56), radius: 2, y: 3)
            Text(app.title(desk.era)).font(.system(size: 12, weight: holo ? .regular : .bold))
                .lineLimit(1).minimumScaleFactor(0.75).shadow(color: .black, radius: 2, y: 1)
        }.foregroundStyle(.white).frame(maxWidth: .infinity).contentShape(.rect)
    }
}

struct DeskShade: View {
    let open: (DeskApp) -> Void
    @Environment(DeviceDesk.self) private var desk
    @AppStorage("device.widget") private var widget = true
    var body: some View {
        let era = desk.era
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                HStack {
                    Text(Date.now, format: .dateTime.weekday(.wide).month().day()).font(.headline)
                    Spacer()
                    Button("Close") { desk.shade = false }.frame(minHeight: 44)
                }
                HStack {
                    Button("Apps") { desk.current = nil; desk.launcher = true; desk.shade = false }
                    Spacer()
                    Button("Settings") { open(.settings) }
                    Spacer()
                    Button("Lock", systemImage: "lock.fill") { desk.sound(.lock); desk.shade = false; desk.locked = true }
                }.frame(minHeight: 44).padding(.horizontal, 10).background(.black.opacity(0.45))
                AudioLevels(era: era)
                if era.isHolo { Toggle("Clock widget", isOn: $widget) }
                if !desk.recent.isEmpty {
                    Text("Recent apps").font(.headline)
                    if era.isHolo {
                        ForEach(desk.recent) { app in
                            Button { open(app) } label: {
                                Label(app.title(era), systemImage: app.art.0).frame(maxWidth: .infinity, minHeight: 52, alignment: .leading)
                                    .padding(.horizontal).background(Color(white: 0.18))
                            }
                        }
                    } else {
                        ScrollView(.horizontal) {
                            HStack { ForEach(desk.recent) { app in Button { open(app) } label: { DeskIcon(app: app).frame(width: 78) } } }
                        }
                    }
                }
                HStack {
                    Text("Notifications").bold()
                    Spacer()
                    if !desk.notices.isEmpty { Button("Clear") { desk.notices.removeAll() }.frame(minHeight: 44) }
                }
                if desk.notices.isEmpty { Text("No new notifications").foregroundStyle(.secondary) }
                ForEach(desk.notices.indices, id: \.self) { i in
                    Text(desk.notices[i]).padding().frame(maxWidth: .infinity, alignment: .leading)
                        .background(.black.opacity(0.38), in: RoundedRectangle(cornerRadius: era.radius))
                }
            }.padding().frame(maxWidth: 600)
        }.frame(maxWidth: .infinity, maxHeight: .infinity)
        .background { if era.isHolo { Color(white: 0.07) } else { GroundView(.leather) } }
        .buttonStyle(.plain).environment(\.colorScheme, .dark).foregroundStyle(.white).tint(era.isHolo ? era.accent : .blue)
    }
}

struct DeskLock: View {
    @Environment(DeviceDesk.self) private var desk
    @State private var drag = CGSize.zero
    @Environment(\.accessibilityReduceMotion) private var reduce
    private func unlock() { desk.locked = false; desk.sound(.unlock) }
    var body: some View {
        let holo = desk.era.isHolo
        VStack {
            TimelineView(.everyMinute) { tick in
                VStack {
                    Text(tick.date, style: .time).font(.system(size: 61, weight: .thin)).minimumScaleFactor(0.5).lineLimit(1)
                    Text(tick.date, format: .dateTime.weekday(.wide).month(.wide).day())
                }.frame(maxWidth: .infinity, alignment: holo ? .leading : .center)
                .padding().background(.black.opacity(holo ? 0.08 : 0.49))
            }
            if let latest = desk.notices.first { Text(latest).lineLimit(2).padding(8).background(.black.opacity(0.55)) }
            Spacer(minLength: 4)
            GeometryReader { proxy in
                let reach = max(1, proxy.size.width - 62)
                ZStack(alignment: holo ? .center : .leading) {
                    if holo {
                        Circle().stroke(.white.opacity(0.45), lineWidth: 2)
                        Image(systemName: "lock.open").offset(x: 58)
                    } else {
                        RoundedRectangle(cornerRadius: 13).fill(.black.opacity(0.65)).frame(height: 60)
                        Text("slide to unlock").padding(.leading, 66).frame(maxWidth: .infinity).opacity(1 - drag.width/reach)
                    }
                    Image(systemName: holo ? "lock.fill" : "arrow.right").font(.title)
                        .frame(width: 58, height: 54).foregroundStyle(holo ? .white : .gray)
                        .background(holo ? desk.era.accent : Color(white: 0.94), in: RoundedRectangle(cornerRadius: holo ? 27 : 10))
                        .offset(drag)
                        .gesture(DragGesture().onChanged { value in
                            let d = value.translation
                            let scale = min(1, 60 / max(1, hypot(d.width,d.height)))
                            drag = holo ? CGSize(width: d.width*scale, height: d.height*scale) : CGSize(width: min(reach,max(0,d.width)), height: 0)
                        }.onEnded { _ in
                            if holo ? hypot(drag.width,drag.height) > 42 : drag.width > reach*0.72 { unlock() }
                            withAnimation(reduce ? nil : .spring) { drag = .zero }
                        })
                }.frame(maxWidth: .infinity, maxHeight: .infinity)
            }.frame(height: holo ? 124 : 64).padding(14).background(.black.opacity(holo ? 0 : 0.4))
            .accessibilityElement(children: .ignore).accessibilityLabel("Unlock").accessibilityAddTraits(.isButton)
            .accessibilityAction { unlock() }
        }.foregroundStyle(.white).frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

struct AudioLevels: View {
    @AppStorage private var muted: Bool
    @AppStorage private var level: Double
    @Environment(DeviceDesk.self) private var desk
    init(era: DeviceEra) {
        _muted = AppStorage(wrappedValue: false, era.soundKey + ".mute")
        _level = AppStorage(wrappedValue: 0.55, era.soundKey + ".level")
    }
    var body: some View {
        Toggle("Mute system sounds", isOn: $muted)
        if desk.era.isHolo {
            DeviceVolume(level: $level) { desk.sound(.button, preview: true) }.disabled(muted)
        } else {
            Slider(value: $level, in: 0...1) {
                Text("System volume")
            } minimumValueLabel: {
                Image(systemName: "speaker.fill")
            } maximumValueLabel: {
                Image(systemName: "speaker.wave.3.fill")
            } onEditingChanged: { editing in
                if !editing { desk.sound(.button, preview: true) }
            }
            .disabled(muted)
        }
    }
}

struct DevicePreferences: View {
    @Environment(DeviceDesk.self) private var desk
    @AppStorage("device.lockOnStart") private var lock = false
    @AppStorage("device.overlayNavigation") private var navigation = false
    @AppStorage("device.holo.haptics") private var haptics = false
    @AppStorage("device.widget") private var widget = true
    var body: some View {
        Form {
            GlossSection {
                Toggle("Lock screen on startup", isOn: $lock)
                if desk.era.isHolo {
                    Toggle("Clock widget", isOn: $widget)
                    Toggle("Navigation bar in Android games", isOn: $navigation)
                    Toggle("Haptic feedback", isOn: $haptics)
                }
                NavigationLink("Wallpaper") { WallpaperPage(holo: desk.era.isHolo) }
                NavigationLink("App icons") { BuiltInIcons() }
                Text("Tap the status bar for notifications, applications and the screen lock. This lock is for appearance only.").font(.footnote)
            } header: { Text("Home") }
            GlossSection { AudioLevels(era: desk.era) } header: {
                Text(desk.era.isHolo ? "Holo audio" : "Classic audio")
            }
            GlossSection {
                ForEach(DeviceCue.allCases) { cue in CueRow(era: desk.era, cue: cue) }
            } footer: { Text("Tap a folder to choose your own sound. Clips can be up to 2 MB and 5 seconds, 1 second for clicks or 15 seconds for the ringtone. Preview respects mute. Ringtone plays for in-app alarms. Calls and messages use your phone’s own alerts.") }
        }.glossList().navigationTitle("Sounds & Home").id(desk.era)
    }
}

private struct CueRow: View {
    let cue: DeviceCue
    @AppStorage private var off: Bool
    @Environment(DeviceDesk.self) private var desk
    init(era: DeviceEra, cue: DeviceCue) {
        self.cue = cue
        _off = AppStorage(wrappedValue: false, era.soundKey + ".off." + cue.id)
    }
    var body: some View {
        HStack {
            Button { desk.sound(cue, preview: true) } label: {
                Image(systemName: "play.fill").frame(width: 44, height: 44)
            }.buttonStyle(.borderless).accessibilityLabel("Preview " + cue.label)
            Toggle(cue.label, isOn: Binding(get: { !off }, set: { off = !$0 }))
            ThemePicker(part: .effect(cue), title: cue.label)
        }
    }
}

struct HoloTabs: View {
    let titles: [String]
    let active: Int
    let select: (Int) -> Void
    var body: some View {
        HStack(spacing: 0) {
            ForEach(titles.indices, id: \.self) { i in
                Button { select(i) } label: {
                    Text(titles[i].uppercased()).font(Holo.section)
                        .lineLimit(1).minimumScaleFactor(0.7)
                        .frame(maxWidth: .infinity,minHeight: 44)
                        .overlay(alignment: .bottom) {
                            Rectangle().fill(Holo.blue).frame(height: i == active ? 4 : 1)
                        }
                }.accessibilityAddTraits(i == active ? .isSelected : [])
            }
        }.buttonStyle(HoloPress()).background(Holo.bar)
    }
}

struct DeviceFields: ViewModifier {
    let era: DeviceEra
    func body(content: Content) -> some View {
        if era.isHolo { content.textFieldStyle(HoloInput()).toggleStyle(HoloSwitch()) }
        else { content.textFieldStyle(.roundedBorder).toggleStyle(GlossSwitchStyle()) }
    }
}

struct DeviceVolume: View {
    @Binding var level: Double
    let preview: () -> Void
    var body: some View {
        GeometryReader { proxy in
            let span = max(1, proxy.size.width - 32)
            let x = level * span
            ZStack(alignment: .leading) {
                Rectangle().fill(Holo.edge).frame(width: span, height: 2).offset(x: 16)
                Rectangle().fill(Holo.blue).frame(width: x, height: 3).offset(x: 16)
                Circle().fill(Holo.blue.opacity(0.3)).frame(width: 32,height: 32)
                    .overlay { Circle().fill(Holo.blue).frame(width: 13,height: 13).shadow(color: Holo.blue,radius: 5) }
                    .offset(x: x)
            }.frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading).contentShape(.rect)
            .gesture(DragGesture(minimumDistance: 0).onChanged { point in
                level = min(1, max(0, (point.location.x-16)/span))
            }.onEnded { _ in preview() })
        }.frame(height: 44)
        .accessibilityElement(children: .ignore).accessibilityLabel("System volume")
        .accessibilityValue(level.formatted(.percent))
        .accessibilityAdjustableAction { direction in
            level = min(1, max(0,level + (direction == .increment ? 0.05 : -0.05)))
            preview()
        }
    }
}
