import Network
import SwiftUI
import UIKit

/// The bar at the very top as it was in 2012: the time, the network and the battery, all drawn here. It only says what the
/// phone tells an app. How strong Wi-Fi is, and who the carrier is, it doesn't tell, so there are no such bars to see.
///
/// A phone without a notch keeps its own bar, which still looks like the old one: with that hidden, there is no room at the top.
struct OldStatusBar: View {
    /// A long screen has a notch or an island in the middle of the bar.
    static let isUsed = UIScreen.main.bounds.height / UIScreen.main.bounds.width > 1.9 || UIScreen.main.bounds.width / UIScreen.main.bounds.height > 1.9
    /// What the notch and the island take of the middle.
    private static let gap: CGFloat = 132

    private enum Link: String { case none = "No connection", wifi = "Wi-Fi", mobile = "Mobile data" }
    @State private var link = Link.none
    /// 0 to 1, or less than 0 where the phone doesn't say.
    @State private var level: Float = -1
    @State private var isCharging = false

    var body: some View {
        // Turned on its side, a phone has no bar and no room for one.
        GeometryReader { screen in
            let high = screen.safeAreaInsets.top
            ZStack {
                Color.black.opacity(0.5)
                if Self.isUsed && high > 30 { words.padding(.top, high * 0.08) }
            }
            .frame(width: screen.size.width + screen.safeAreaInsets.leading + screen.safeAreaInsets.trailing, height: high)
            .offset(x: -screen.safeAreaInsets.leading, y: -high)
        }
        .allowsHitTesting(false)
        .statusBarHidden(Self.isUsed)
        .task {
            for await path in NWPathMonitor() {
                link = path.status != .satisfied ? .none : path.usesInterfaceType(.cellular) ? .mobile : .wifi
            }
        }
        .onAppear { UIDevice.current.isBatteryMonitoringEnabled = true; look() }
        .onReceive(NotificationCenter.default.publisher(for: UIDevice.batteryLevelDidChangeNotification)) { _ in look() }
        .onReceive(NotificationCenter.default.publisher(for: UIDevice.batteryStateDidChangeNotification)) { _ in look() }
    }

    private func look() {
        level = UIDevice.current.batteryLevel
        isCharging = [.charging, .full].contains(UIDevice.current.batteryState)
    }

    private var words: some View {
        TimelineView(.everyMinute) { now in
            let time = now.date.formatted(date: .omitted, time: .shortened)
            HStack(spacing: 0) {
                Text(time).font(.old(fixed: 14, .bold)).lineLimit(1).minimumScaleFactor(0.8).frame(maxWidth: .infinity)
                Color.clear.frame(width: Self.gap, height: 1)
                HStack(spacing: 5) {
                    switch link {
                    case .none: EmptyView()
                    case .wifi: WiFiSign().frame(width: 16, height: 12)
                    case .mobile: Text("Data").font(.old(fixed: 11, .bold))
                    }
                    if level >= 0 {
                        Text("\(Int((level * 100).rounded()))%").font(.old(fixed: 12, .bold)).lineLimit(1)
                        BatterySign(level: CGFloat(level), isCharging: isCharging).frame(width: 25, height: 11)
                    }
                }
                .frame(maxWidth: .infinity)
            }
            .foregroundStyle(.white)
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(spoken(time))
            .accessibilityIdentifier("status-bar")
        }
    }

    private func spoken(_ time: String) -> String {
        var parts = [time, link.rawValue]
        if level >= 0 { parts.append("battery \(Int((level * 100).rounded())) percent" + (isCharging ? ", charging" : "")) }
        return parts.joined(separator: ", ")
    }
}

/// A dot with two arcs over it.
private struct WiFiSign: View {
    var body: some View {
        Canvas { paper, size in
            let foot = CGPoint(x: size.width / 2, y: size.height - 1), thick = size.height * 0.2
            for part in [0.42, 0.78] {
                var arc = Path()
                arc.addArc(center: foot, radius: size.height * part, startAngle: .degrees(-137), endAngle: .degrees(-43), clockwise: false)
                paper.stroke(arc, with: .color(.white), style: StrokeStyle(lineWidth: thick))
            }
            paper.fill(Path(ellipseIn: CGRect(x: foot.x - thick * 0.8, y: foot.y - thick, width: thick * 1.6, height: thick * 1.6)), with: .color(.white))
        }
    }
}

/// A battery on its side, as full as the phone's: green on the charger, and red when it is nearly empty.
private struct BatterySign: View {
    let level: CGFloat
    let isCharging: Bool

    var body: some View {
        Canvas { paper, size in
            let box = CGRect(x: 0.75, y: 0.75, width: size.width - 4, height: size.height - 1.5)
            paper.stroke(Path(roundedRect: box, cornerRadius: 1.5), with: .color(.white), lineWidth: 1.2)
            paper.fill(Path(CGRect(x: box.maxX + 1, y: size.height * 0.3, width: 2, height: size.height * 0.4)), with: .color(.white))
            let inside = box.insetBy(dx: 1.8, dy: 1.8)
            let full = CGRect(x: inside.minX, y: inside.minY, width: inside.width * min(max(level, 0.04), 1), height: inside.height)
            let color = isCharging ? Color(red: 0.45, green: 0.86, blue: 0.27) : level <= 0.2 ? Color(red: 1, green: 0.3, blue: 0.25) : .white
            paper.fill(Path(full), with: .color(color))
        }
    }
}

/// Left to themselves, these controllers show the phone's bar as well.
extension UINavigationController {
    open override var prefersStatusBarHidden: Bool { OldStatusBar.isUsed }
}
