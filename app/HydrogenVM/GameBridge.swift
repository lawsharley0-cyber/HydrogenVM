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
    var selectedRule: Int?
    var choosingPeer = false
    private(set) var slowing = false
    @ObservationIgnored private var transport: BridgeSession?
    @ObservationIgnored private var lastSent = Date.distantPast
    @ObservationIgnored private var lastReceived = Date.distantPast
    @ObservationIgnored private var motion: Task<Void, Never>?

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

    func receive(_ signal: Signal) {
        guard Date().timeIntervalSince(lastReceived) >= 0.75 else { return }
        lastReceived = Date()
        motion?.cancel()
        slowing = false
        motion = Task { [weak self] in
            var x = signal == .rebound ? 0.9 : 0.1, y = 0.13
            var vx = signal == .rebound ? -0.52 : 0.52, vy = 0.0
            for frame in 0..<90 {
                guard !Task.isCancelled, let self else { return }
                let step = 1.0 / 30
                vy += 2.6 * step
                x += vx * step
                y += vy * step
                if x > 0.93 || x < 0.07 { vx = -vx }
                if y >= 0.9 {
                    y = 0.9
                    vy *= -0.64
                    if self.slowOnImpact && signal != .rebound { self.slowing = true }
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
    var body: some View {
        Section("Game Bridge · Experimental") {
            Text(bridge.status)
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
        }.sheet(isPresented: $bridge.choosingPeer) { bridge.browser }
    }
}
