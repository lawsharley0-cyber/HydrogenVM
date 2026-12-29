import SwiftUI
@preconcurrency import MultipeerConnectivity

// One guest per process. A second phone runs the other guest. The transport
// knows only three event types, never file paths, game assets or coordinates.
@MainActor @Observable
final class GameBridge {
    enum Signal: UInt8 { case action = 1, change, rebound }
    private(set) var status = "Disconnected"
    private(set) var connected = false
    private(set) var position: CGPoint?
    private(set) var active = false
    var shareActions = false
    var shareChanges = false
    var slowOnImpact = false
    var platform: CGRect?
    var visitor: Still?
    var gravity = 2.6
    var spring = 0.64
    private(set) var previewing = false
    var selectedRule: Int?
    var choosingPeer = false
    private(set) var slowing = false
    @ObservationIgnored private var transport: BridgeSession?
    @ObservationIgnored private var lastSent = Date.distantPast
    @ObservationIgnored private var lastReceived = Date.distantPast
    @ObservationIgnored private var motion: Task<Void, Never>?

    static var visitorURL: URL {
        URL.applicationSupportDirectory.appendingPathComponent("bridge-visitor.png")
    }
    func reloadVisitor() {
        if let image = UIImage(contentsOfFile: Self.visitorURL.path)?.cgImage { visitor = Still(image: image) }
        else { visitor = nil }
    }

    func start(host: Bool) {
        stop()
        active = true
        let session = BridgeSession()
        transport = session
        session.update = { [weak self, weak session] signal in
            guard let self, let session, self.transport === session else { return }
            self.connected = !session.session.connectedPeers.isEmpty
            self.status = self.connected ? "Connected" : "Waiting for a player"
            if let signal, self.connected { self.receive(signal) }
        }
        if host { session.advertise() } else { choosingPeer = true }
        status = (host ? "Hosting as " : "Joining as ") + session.session.myPeerID.displayName
    }

    var browser: BridgeBrowser? {
        guard let transport else { return nil }
        return BridgeBrowser(link: transport) { [weak self] in self?.choosingPeer = false }
    }

    func stop() {
        transport?.close()
        transport = nil
        choosingPeer = false
        connected = false
        active = false
        motion?.cancel()
        slowing = false
        position = nil
        status = "Disconnected"
    }

    func send(_ signal: Signal) {
        guard connected, let session = transport?.session, Date().timeIntervalSince(lastSent) >= 0.35 else { return }
        lastSent = Date()
        do { try session.send(Data([signal.rawValue]), toPeers: session.connectedPeers, with: .unreliable) }
        catch { status = "Signal could not be delivered" }
    }

    func receive(_ signal: Signal, preview: Bool = false) {
        guard Date().timeIntervalSince(lastReceived) >= 0.75 else { return }
        lastReceived = Date()
        previewing = preview
        motion?.cancel()
        slowing = false
        motion = Task { [weak self] in
            var x = signal == .rebound ? 0.9 : 0.1, y = 0.13
            var vx = signal == .rebound ? -0.52 : 0.52, vy = 0.0
            for frame in 0..<90 {
                guard !Task.isCancelled, let self else { return }
                let step = 1.0 / 30
                let before = y
                vy += self.gravity * step
                x += vx * step
                y += vy * step
                if x > 0.93 || x < 0.07 { vx = -vx }
                var floor = 0.9
                if let ledge = self.platform, x >= ledge.minX, x <= ledge.maxX,
                   before <= ledge.minY, vy > 0 { floor = min(floor, ledge.minY) }
                if y >= floor {
                    y = floor
                    vy *= -self.spring
                    if !preview && self.slowOnImpact && signal != .rebound { self.slowing = true }
                }
                if frame > 46 { self.slowing = false }
                self.position = CGPoint(x: x, y: y)
                try? await Task.sleep(for: .milliseconds(33))
            }
            if !Task.isCancelled { self?.position = nil; self?.slowing = false }
        }
    }
}

final class BridgeSession: NSObject, MCSessionDelegate, @unchecked Sendable {
    let session = MCSession(peer: MCPeerID(displayName: "Player " + String(UUID().uuidString.prefix(6))), securityIdentity: nil, encryptionPreference: .required)
    @MainActor var update: ((GameBridge.Signal?) -> Void)?
    @MainActor private var host: MCAdvertiserAssistant?
    override init() { super.init(); session.delegate = self }
    @MainActor func advertise() {
        host = MCAdvertiserAssistant(serviceType: "hvm-play", discoveryInfo: nil, session: session)
        host?.start()
    }
    @MainActor func close() {
        host?.stop()
        session.disconnect()
        update = nil
    }
    func session(_ session: MCSession, peer peerID: MCPeerID, didChange state: MCSessionState) {
        Task { @MainActor [weak self] in
            if state == .connected { self?.host?.stop() }
            self?.update?(nil)
        }
    }
    func session(_ session: MCSession, didReceive data: Data, fromPeer peerID: MCPeerID) {
        guard data.count == 1, let signal = GameBridge.Signal(rawValue: data[data.startIndex]) else { return }
        Task { @MainActor [weak self] in self?.update?(signal) }
    }
    func session(_ session: MCSession, didReceive stream: InputStream, withName streamName: String, fromPeer peerID: MCPeerID) { stream.close() }
    func session(_ session: MCSession, didStartReceivingResourceWithName name: String, fromPeer peerID: MCPeerID, with progress: Progress) { progress.cancel() }
    func session(_ session: MCSession, didFinishReceivingResourceWithName name: String, fromPeer peerID: MCPeerID, at localURL: URL?, withError error: Error?) {}
}

struct BridgeBrowser: UIViewControllerRepresentable {
    let link: BridgeSession
    let done: @MainActor () -> Void
    func makeCoordinator() -> Coordinator { Coordinator(done) }
    func makeUIViewController(context: Context) -> MCBrowserViewController {
        let browser = MCBrowserViewController(serviceType: "hvm-play", session: link.session)
        browser.maximumNumberOfPeers = 2
        browser.delegate = context.coordinator
        return browser
    }
    func updateUIViewController(_ controller: MCBrowserViewController, context: Context) {}
    final class Coordinator: NSObject, MCBrowserViewControllerDelegate {
        let done: @MainActor () -> Void
        init(_ done: @escaping @MainActor () -> Void) { self.done = done }
        func browserViewControllerDidFinish(_ browserViewController: MCBrowserViewController) { Task { @MainActor [done] in done() } }
        func browserViewControllerWasCancelled(_ browserViewController: MCBrowserViewController) { Task { @MainActor [done] in done() } }
    }
}

struct BridgeControls: View {
    @Bindable var bridge: GameBridge
    let rules: [GameRule]
    let still: Still?
    let close: () -> Void
    @State private var select = false
    var body: some View {
        Section("Game Bridge · Experimental") {
            Text(bridge.status)
            DisclosureGroup("Visitor physics") {
                LabeledContent("Gravity", value: bridge.gravity.formatted(.number.precision(.fractionLength(1))))
                Slider(value: $bridge.gravity, in: 1...6, step: 0.2)
                LabeledContent("Bounce", value: bridge.spring.formatted(.percent))
                Slider(value: $bridge.spring, in: 0.1...0.9, step: 0.05)
                if still != nil {
                    Button("Mark a platform on the screen") { select = true }
                }
                if bridge.platform != nil { Button("Remove platform") { bridge.platform = nil } }
                if bridge.visitor != nil { Button("Use the default orb") { try? FileManager.default.removeItem(at: GameBridge.visitorURL); bridge.visitor = nil } }
                Button("Preview in my game") {
                    close()
                    bridge.receive(.action, preview: true)
                }
                Text("Select a sprite in the Museum to change the visitor. Platform coordinates stay on screen when the camera moves. No game files are sent.")
            }
            if bridge.active {
                Toggle("Send a pulse when I tap", isOn: $bridge.shareActions)
                if !rules.isEmpty {
                    Toggle("Send traced changes", isOn: $bridge.shareChanges)
                    if bridge.shareChanges {
                        Picker("Behavior", selection: $bridge.selectedRule) {
                            Text("Any enabled rule").tag(nil as Int?)
                            ForEach(rules) { Text($0.name).tag(Optional($0.id)) }
                        }
                    }
                }
                Toggle("Slow my game on impact", isOn: $bridge.slowOnImpact)
                Button("Send test pulse") { bridge.send(.action) }.disabled(!bridge.connected)
                Button("Disconnect") { bridge.stop() }
            } else {
                Text("Run a game on each device. Host on one and join on the other. Accept only the player you recognize. Tap a visiting orb to send it back. Only pulses are shared.")
                Button("Host nearby") { bridge.start(host: true) }
                Button("Join nearby") { bridge.start(host: false) }
            }
        }
        .sheet(isPresented: $select) {
            if let still {
                TraceSelection(still: still, platform: true) { area in
                    select = false
                    if let area { bridge.platform = area }
                }
            }
        }
        .sheet(isPresented: $bridge.choosingPeer) { bridge.browser }
    }
}
