import Network
import SwiftUI

/// The inset starts below any camera cutout. Extend only the black background into it.
struct StatusBar6: View {
    @Environment(\.androidAppearance) private var holo
    @State private var level: Int?
    @State private var charging = false
    @State private var connection = ""
    @State private var monitor: NWPathMonitor?
    @State private var ownedBatteryMonitoring = false
    @Environment(\.scenePhase) private var phase

    var body: some View {
        TimelineView(.everyMinute) { tick in
            let time = tick.date.formatted(date: .omitted, time: .shortened)
            HStack(spacing: 5) {
                if holo { Image(systemName: "line.3.horizontal"); Spacer() } else { Text("HydrogenVM") }
                if connection == "Wi-Fi" {
                    Path { path in
                        for radius: CGFloat in [3, 6, 9] {
                            path.move(to: CGPoint(x: 9 - radius * 0.707, y: 11 - radius * 0.707))
                            path.addArc(center: CGPoint(x: 9, y: 11), radius: radius,
                                        startAngle: .degrees(225), endAngle: .degrees(315), clockwise: false)
                        }
                    }.stroke(lineWidth: 2).frame(width: 18, height: 12)
                } else { Text(connection) }
                if !holo { Spacer() }
                if let level {
                    Text("\(level)%")
                    HStack(spacing: 1) {
                        RoundedRectangle(cornerRadius: 2).strokeBorder(lineWidth: 1)
                            .frame(width: 23, height: 11)
                            .overlay(alignment: .leading) {
                                Rectangle().fill(level <= 20 ? Color.red : .white)
                                    .frame(width: 19 * CGFloat(level) / 100, height: 7).padding(.leading, 2)
                            }
                        Rectangle().frame(width: 2, height: 5)
                    }
                    if charging { Text("ϟ") } else if level <= 20 { Text("!") }
                }
                if holo { Text(time) }
            }
            .overlay { if !holo { Text(time) } }
            .font(.system(size: 12, weight: .bold).monospacedDigit())
            .foregroundStyle(holo ? Color.cyan : .white).padding(.horizontal, 8).frame(height: holo ? 26 : 22)
            .background {
                LinearGradient(colors: [Color(white: 0.18), Color(white: 0.025)], startPoint: .top, endPoint: .bottom)
                    .ignoresSafeArea(edges: [.top, .horizontal])
            }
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
