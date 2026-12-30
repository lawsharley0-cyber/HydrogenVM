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
                Path { path in
                    path.move(to: CGPoint(x: 8, y: 13))
                    path.addArc(center: CGPoint(x: 8, y: 13), radius: 12, startAngle: .degrees(228), endAngle: .degrees(312), clockwise: false)
                    path.closeSubpath()
                }.fill().frame(width: 16, height: 14)
            } else if !connection.isEmpty { Text("3G").font(.system(size: 10, weight: .bold)) }
            if let level {
                // It stands upright, and what is left fills it from below.
                VStack(spacing: 0) {
                    Rectangle().frame(width: 4, height: 1.5)
                    Rectangle().opacity(0.3).frame(width: 8, height: 12)
                        .overlay(alignment: .bottom) { Rectangle().fill(level <= 15 ? Color.red : Holo.blue).frame(height: 12 * CGFloat(level) / 100) }
                }
                .overlay { if charging { Image(systemName: "bolt.fill").font(.system(size: 8)).foregroundStyle(.white) } }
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
            key("Back", .back, back)
            key("Home", .home, home)
            key(recentName, .recents, recents)
        }
        .padding(.horizontal, 18)
        .frame(maxWidth: .infinity).frame(height: 46)
        .background { Color.black.ignoresSafeArea(edges: [.bottom, .horizontal]) }
    }
    private func key(_ name: String, _ kind: HoloKeyShape.Kind, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HoloKeyShape(kind: kind).stroke(style: StrokeStyle(lineWidth: 2.4, lineCap: .round, lineJoin: .round)).frame(width: 26, height: 20)
        }
        .buttonStyle(NavKey()).accessibilityLabel(name)
    }
}

struct HoloKeyShape: Shape {
    enum Kind { case back, home, recents }
    let kind: Kind
    func path(in area: CGRect) -> Path {
        func at(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: area.minX + area.width * x, y: area.minY + area.height * y) }
        return Path { path in
            switch kind {
            case .back:   // an arrow that turns around
                path.move(to: at(0.28, 0.02)); path.addLine(to: at(0.04, 0.30)); path.addLine(to: at(0.28, 0.58))
                path.move(to: at(0.04, 0.30)); path.addLine(to: at(0.66, 0.30))
                path.addCurve(to: at(0.66, 0.98), control1: at(1.08, 0.30), control2: at(1.08, 0.98))
                path.addLine(to: at(0.24, 0.98))
            case .home:   // a roof on a house
                path.move(to: at(0.02, 0.52)); path.addLine(to: at(0.5, 0.02)); path.addLine(to: at(0.98, 0.52))
                path.addLine(to: at(0.82, 0.52)); path.addLine(to: at(0.82, 0.98)); path.addLine(to: at(0.18, 0.98)); path.addLine(to: at(0.18, 0.52))
                path.closeSubpath()
            case .recents:   // one window on another
                path.addRect(CGRect(x: area.minX, y: area.minY + area.height * 0.34, width: area.width * 0.74, height: area.height * 0.64))
                path.move(to: at(0.22, 0.12)); path.addLine(to: at(0.22, 0.02)); path.addLine(to: at(0.98, 0.02)); path.addLine(to: at(0.98, 0.66)); path.addLine(to: at(0.90, 0.66))
            }
        }
    }
}

struct NavKey: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label.frame(maxWidth: .infinity, minHeight: 44)
            .foregroundStyle(Color(white: 0.78))
            .background { Capsule().fill(Holo.blue.opacity(configuration.isPressed ? 0.55 : 0)).blur(radius: 8).padding(.horizontal, 10) }
            .contentShape(.rect)
    }
}
