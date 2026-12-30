import Network
import SwiftUI

/// The row at the very top: who, Wi-Fi, time and battery, as the two phones of 2012 had it. On an iPhone with a camera
/// cutout it stands beside the camera, where the phone keeps that room free anyway; elsewhere it is a strip of its own.
struct StatusBar6: View {
    enum Look { case glass, tinted, black }
    /// The camera's row, as high as it is. nil: a strip of its own.
    var beside: CGFloat?
    var look = Look.tinted
    @Environment(\.androidAppearance) private var holo
    @State private var level: Int?
    @State private var charging = false
    @State private var connection = ""
    @State private var monitor: NWPathMonitor?
    @State private var ownedBatteryMonitoring = false
    @Environment(\.scenePhase) private var phase

    static func height(holo: Bool) -> CGFloat { holo ? 25 : 20 }
    /// The older cutouts are so wide that only a little fits beside them.
    private var narrow: Bool { (beside ?? 100) < 52 }

    var body: some View {
        TimelineView(.everyMinute) { tick in
            let time = tick.date.formatted(date: .omitted, time: .shortened)
            Group { if holo { ice(time) } else { classic(time) } }
                .lineLimit(1).minimumScaleFactor(0.7)
                .padding(.leading, beside == nil ? 6 : narrow ? 20 : 28).padding(.trailing, beside == nil ? 6 : narrow ? 16 : 26)
                .frame(maxWidth: .infinity).frame(height: beside ?? Self.height(holo: holo))
                .background { ground.ignoresSafeArea(edges: [.top, .horizontal]) }
                .contentShape(.rect)
                .accessibilityElement(children: .ignore)
                .accessibilityIdentifier("device-status")
                .accessibilityLabel([time, connection, level.map { "Battery \($0) percent" } ?? "",
                                     charging ? "Charging" : ""].filter { !$0.isEmpty }.joined(separator: ", "))
        }
        .onAppear { if phase == .active { start() } }
        .onChange(of: phase) { _, value in
            if value == .active { start() } else { stop() }
        }
        .onDisappear { stop() }
        .onReceive(NotificationCenter.default.publisher(for: UIDevice.batteryLevelDidChangeNotification)) { _ in updateBattery() }
        .onReceive(NotificationCenter.default.publisher(for: UIDevice.batteryStateDidChangeNotification)) { _ in updateBattery() }
    }

    @ViewBuilder private var ground: some View {
        if holo || look == .black { Color.black }
        else if look == .glass { Color.black.opacity(0.42) }
        else {
            // iOS 6 gave the row the colour of the bar under it.
            LinearGradient(colors: [Color(red: 0.36, green: 0.46, blue: 0.58), Color(red: 0.27, green: 0.36, blue: 0.47)], startPoint: .top, endPoint: .bottom)
        }
    }

    // MARK: iOS 6

    private func classic(_ time: String) -> some View {
        let clock = Text(time)
        return HStack(spacing: 5) {
            if narrow { clock } else {
                Text("HydrogenVM")
                wireless
            }
            Spacer(minLength: 4)
            if narrow { wireless } else if beside != nil { clock }
            if charging { Image(systemName: "bolt.fill").font(.system(size: 9)) }
            if let level { battery(level) }
        }
        .overlay { if beside == nil { clock } }
        .font(.old(fixed: 13, .bold)).foregroundStyle(.white)
        .shadow(color: .black.opacity(0.45), radius: 0, x: 0, y: -0.5)
    }

    @ViewBuilder private var wireless: some View {
        if connection == "Wi-Fi" {
            Path { path in
                path.addEllipse(in: CGRect(x: 6.5, y: 8, width: 3, height: 3))
                for radius: CGFloat in [4.4, 8] {
                    path.addPath(Path { arc in
                        arc.addArc(center: CGPoint(x: 8, y: 10.4), radius: radius, startAngle: .degrees(225), endAngle: .degrees(315), clockwise: false)
                    }.strokedPath(StrokeStyle(lineWidth: 2)))
                }
            }.fill().frame(width: 16, height: 12)
        } else if !connection.isEmpty { Text(connection).font(.old(fixed: 11, .bold)) }
    }

    private func battery(_ level: Int) -> some View {
        HStack(spacing: 1) {
            RoundedRectangle(cornerRadius: 1.5).strokeBorder(lineWidth: 1).frame(width: 22, height: 10)
                .overlay(alignment: .leading) {
                    Rectangle().fill(level <= 20 ? Color(red: 0.95, green: 0.2, blue: 0.15) : charging ? Color(red: 0.35, green: 0.85, blue: 0.3) : .white)
                        .frame(width: max(1, 18 * CGFloat(level) / 100), height: 6).padding(.leading, 2)
                }
            Rectangle().frame(width: 1.5, height: 4)
        }
    }

    // MARK: Android 4

    private func ice(_ time: String) -> some View {
        HStack(spacing: 6) {
            if narrow { Text(time) } else { Image(systemName: "gamecontroller.fill").font(.system(size: 11)).foregroundStyle(Color(white: 0.75)) }
            Spacer(minLength: 4)
            if connection == "Wi-Fi" {
                HoloPicture("wifi").frame(width: 19, height: 18)
            } else if !connection.isEmpty { Text("3G").font(.system(size: 10, weight: .bold)) }
            if let level {
                HoloPicture((charging ? "charge-" : "battery-") + String([100, 85, 71, 57, 43, 28, 15, 0].first { level >= $0 - 7 } ?? 0)).frame(width: 12, height: 18)
            }
            if !narrow { Text(time) }
        }
        .font(.custom("Roboto-Regular", fixedSize: 14)).foregroundStyle(Holo.blue)
    }

    // MARK: What it knows

    private func updateBattery() {
        let device = UIDevice.current
        level = device.batteryLevel < 0 ? nil : Int((device.batteryLevel * 100).rounded())
        charging = device.batteryState == .charging
    }

    private func start() {
        guard monitor == nil else { return }
        ownedBatteryMonitoring = !UIDevice.current.isBatteryMonitoringEnabled
        UIDevice.current.isBatteryMonitoringEnabled = true
        updateBattery()
        let watcher = NWPathMonitor()
        monitor = watcher
        watcher.pathUpdateHandler = { path in
            let label = path.status != .satisfied ? "" : path.usesInterfaceType(.wifi) ? "Wi-Fi"
                : path.usesInterfaceType(.cellular) ? "Mobile" : ""
            Task { @MainActor in connection = label }
        }
        watcher.start(queue: DispatchQueue(label: "HydrogenVM.status"))
    }

    private func stop() {
        monitor?.cancel()
        monitor = nil
        if ownedBatteryMonitoring { UIDevice.current.isBatteryMonitoringEnabled = false }
        ownedBatteryMonitoring = false
    }
}

/// Puts the row over a page: beside the camera, or above the page where there is none.
struct StatusRow: ViewModifier {
    var look = StatusBar6.Look.tinted
    /// A tap on it, or a pull down from it.
    var pull: (() -> Void)?
    @State private var top: CGFloat = 0

    func body(content: Content) -> some View {
        let beside = top >= 30
        VStack(spacing: 0) {
            if !beside { row(nil) }
            content.frame(maxHeight: .infinity)
        }
            .overlay(alignment: .top) { if beside { row(top).offset(y: -top) } }
            .onGeometryChange(for: CGFloat.self) { $0.safeAreaInsets.top } action: { top = $0 }
            .statusBarHidden()
    }

    @ViewBuilder private func row(_ height: CGFloat?) -> some View {
        let bar = StatusBar6(beside: height, look: look)
        if let pull {
            bar.onTapGesture(perform: pull)
                .gesture(DragGesture(minimumDistance: 6).onEnded { if $0.translation.height > 0 { pull() } })
                .accessibilityAddTraits(.isButton)
                .accessibilityHint("Open notifications and quick settings")
        } else { bar }
    }
}

// MARK: - Android's keys

/// Back, Home and Recent apps, as the line drawings that sat at the bottom of every screen.
struct HoloKeys: View {
    var recentName = "Recent apps"
    let back, home, recents: () -> Void
    var body: some View {
        HStack(spacing: 0) {
            key("Back", "key-back", back)
            key("Home", "key-home", home)
            key(recentName, "key-recent", recents)
        }
        .padding(.horizontal, 18)
        .frame(maxWidth: .infinity).frame(height: 48)
        .background { Color.black.ignoresSafeArea(edges: [.bottom, .horizontal]) }
    }
    private func key(_ name: String, _ picture: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HoloPicture(picture).frame(width: 80, height: 48)
        }
        .buttonStyle(NavKey()).accessibilityLabel(name)
    }
}

/// One of Android 4's own pictures, from its open source (AndroidArt).
struct HoloPicture: View {
    private let picture: UIImage?
    init(_ name: String) { picture = UIImage(named: "holo-" + name) }
    var body: some View { if let picture { Image(uiImage: picture).resizable().scaledToFit() } }
}

struct NavKey: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label.frame(maxWidth: .infinity, minHeight: 44)
            .foregroundStyle(Color(white: 0.78))
            .background { Capsule().fill(Holo.blue.opacity(configuration.isPressed ? 0.55 : 0)).blur(radius: 8).padding(.horizontal, 10) }
            .contentShape(.rect)
    }
}
