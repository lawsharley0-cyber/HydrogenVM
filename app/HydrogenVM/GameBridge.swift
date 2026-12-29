import SwiftUI
@preconcurrency import MultipeerConnectivity

// The optional nearby transport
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

    @ObservationIgnored weak var primary: HVMSession?
    private(set) var second: HVMSession?
    private(set) var frame: Still?
    private(set) var title = ""
    private(set) var stopping = false
    var notice = ""
    var primaryTarget: NormalizedTargetPoint?
    var secondTarget: NormalizedTargetPoint?
    var left = false
    private(set) var insetRules: [GameRule] = []
    var insetTrigger: Int?
    @ObservationIgnored private var generation = UUID()
    private nonisolated static func cleanup(_ home: URL) -> @Sendable () -> Void {
        { try? FileManager.default.removeItem(at: home) }
    }
    @ObservationIgnored private var lastFrame = Date.distantPast
    @ObservationIgnored private var dragging = false
    @ObservationIgnored private var playing = false
    @ObservationIgnored private var lastReturn = Date.distantPast

    func launch(_ game: InstalledApp) -> Bool {
        guard second == nil, !active else { return false }
        guard FreeMemory.now > 512 << 20 else {
            notice = "Not enough free memory to start a second game."
            return false
        }
        let home = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
        do { try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true) }
        catch { notice = error.localizedDescription; return false }
        let guest = HVMSession(bundlePath: game.info.bundlePath, homePath: home.path(percentEncoded: false))
        let token = UUID()
        generation = token
        guest.afterExit = Self.cleanup(home)
        guest.keepGoing = true
        insetRules = PlayRuleStore().book(game.info.bundleIdentifier).rules.filter(\.isOn)
        guest.firstRules = insetRules.map { rule in
            var observer = rule
            observer.does = .nothing
            return observer.dictionary
        }
        guest.useGPU = false
        guest.allowInternet = false
        guest.useBlockCache = false
        guest.outputVolume = 0
        guest.memoryBudgetBytes = 384 << 20
        title = game.title
        notice = ""
        second = guest
        shareActions = false
        shareChanges = false
        selectedRule = nil
        guest.onFrame = { [weak self] image in
            MainActor.assumeIsolated {
                guard let self, self.generation == token, let guest = self.second, !self.stopping,
                      Date().timeIntervalSince(self.lastFrame) >= 1.0 / 24 else { return }
                self.lastFrame = Date()
                let turns = GuestOrientation(rawValue: guest.interfaceOrientation)?.quarterTurns ?? 0
                let raw = Still(image: image)
                self.frame = turns == 0 ? raw : raw.turned(-turns)
                self.syncLocal(playing: self.playing)
            }
        }
        guest.onExit = { [weak self] code, _ in
            MainActor.assumeIsolated {
                guard let self, self.generation == token else { return }
                if !self.stopping { self.notice = "\(self.title) stopped (\(code)). Try a smaller game." }
                self.second = nil
                self.frame = nil
                self.stopping = false
                self.resetLinks()
            }
        }
        guest.start()
        return true
    }

    private func resetLinks() {
        insetTrigger = nil
        insetRules = []
        primaryTarget = nil
        secondTarget = nil
        shareChanges = false
        shareActions = false
        dragging = false
    }

    func syncLocal(playing: Bool) {
        self.playing = playing
        guard let second, !stopping else { return }
        if !insetRules.isEmpty {
            let events = second.takeRuleEvents()
            if playing, !shareChanges, let insetTrigger, events.contains(where: { $0.rule == insetTrigger }) {
                triggerPrimary()
            }
        }
        if FreeMemory.now < 140 << 20 {
            notice = "Stopped the second game to free memory."
            stop()
        } else if frame != nil, playing == second.isBackgrounded {
            if playing { second.enterForeground() }
            else { cancelDrag(); second.enterBackground() }
        }
    }

    func cancelDrag() {
        if dragging { second?.touch(.cancelled, x: 0, y: 0, finger: 0); dragging = false }
    }

    private func point(_ target: NormalizedTargetPoint, in guest: HVMSession) -> CGPoint {
        target.guestPoint(guestSize: guest.screenSize, orientation: GuestOrientation(rawValue: guest.interfaceOrientation) ?? .portrait)
    }

    func direct(_ location: CGPoint, size: CGSize, end: Bool) {
        guard let second, !stopping, playing, size.width > 0, size.height > 0 else { return }
        let p = point(NormalizedTargetPoint(u: location.x / size.width, v: location.y / size.height, margin: 0), in: second)
        second.touch(end ? .ended : dragging ? .moved : .began, x: Float(p.x), y: Float(p.y), finger: 0)
        dragging = !end
        if end, insetTrigger == nil { triggerPrimary() }
    }

    private func triggerPrimary() {
        if let primary, let primaryTarget, Date().timeIntervalSince(lastReturn) >= 0.25 {
            lastReturn = Date()
            pulse(primaryTarget, in: primary)
        }
    }

    // Inject directly so a linked tap cannot echo through RunModel.touch.
    private func pulse(_ target: NormalizedTargetPoint, in guest: HVMSession) {
        let p = point(target, in: guest)
        guest.touch(.began, x: Float(p.x), y: Float(p.y), finger: 101)
        Task { @MainActor [weak guest] in
            try? await Task.sleep(for: .milliseconds(80))
            guest?.touch(.ended, x: Float(p.x), y: Float(p.y), finger: 101)
        }
    }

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
        if let second, !stopping {
            stopping = true
            cancelDrag()
            frame = nil
            second.stopNow()
        }
        resetLinks()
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
        if let second {
            guard playing, !stopping, frame != nil, let secondTarget, Date().timeIntervalSince(lastSent) >= 0.25 else { return }
            lastSent = Date()
            pulse(secondTarget, in: second)
            return
        }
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
    let currentID: String
    @State private var marking = 0
    let rules: [GameRule]
    let still: Still?
    let close: () -> Void
    @State private var select = false
    var body: some View {
        Section("Game Bridge · This phone · Experimental") {
            if !bridge.notice.isEmpty { Text(bridge.notice) }
            if bridge.second != nil {
                Text(bridge.stopping ? "Stopping…" : bridge.title)
                Toggle("Inset on the left", isOn: $bridge.left)
                if bridge.frame != nil {
                    Button("Mark a control in the second game") { marking = 2 }
                    if bridge.secondTarget != nil {
                        Toggle("Trigger when I touch the main game", isOn: $bridge.shareActions)
                        Button("Unlink second control") {
                            bridge.secondTarget = nil
                            bridge.shareActions = false
                            bridge.shareChanges = false
                        }
                        if !rules.isEmpty {
                            Toggle("Trigger on traced changes", isOn: $bridge.shareChanges)
                                .onChange(of: bridge.shareChanges) { _, enabled in if enabled { bridge.insetTrigger = nil } }
                            if bridge.shareChanges {
                                Picker("Behavior", selection: $bridge.selectedRule) {
                                    Text("Any enabled rule").tag(nil as Int?)
                                    ForEach(rules) { Text($0.name).tag(Optional($0.id)) }
                                }
                            }
                        }
                    }
                    if still != nil { Button("Mark a main game control for inset taps") { marking = 1 } }
                    if bridge.primaryTarget != nil {
                        if !bridge.insetRules.isEmpty {
                            Picker("Trigger main control", selection: $bridge.insetTrigger) {
                                Text("Touch in inset").tag(nil as Int?)
                                ForEach(bridge.insetRules) { Text($0.name).tag(Optional($0.id)) }
                            }
                            .disabled(bridge.shareChanges)
                            if bridge.shareChanges { Text("Turn off traced changes above to reverse the direction.") }
                        }
                        Button("Unlink main control") { bridge.primaryTarget = nil; bridge.insetTrigger = nil }
                    }
                    Text("Linked taps hit the marked screen position even when menus change. Unlink before leaving gameplay.")
                }
                Button("Stop second game") { bridge.stop() }.disabled(bridge.stopping)
            } else if bridge.active {
                Text("Disconnect nearby play to start a second game here.")
            } else {
                #if !HVM_DISABLE_ENGINE
                let games = LibraryStore.shared.apps.filter { $0.info.runnable && !$0.info.isAndroid && $0.info.bundleIdentifier != currentID }
                if games.isEmpty { Text("Install another playable iPhone game to link it.") }
                else {
                    Menu("Start a second game") {
                        ForEach(games) { game in
                            Button(game.title) { if bridge.launch(game) { close() } }
                        }
                    }
                }
                #endif
                Text("Play both games at once. The inset runs offline and muted with a temporary save that disappears when it stops. Two games need extra memory.")
            }
        }
        .sheet(isPresented: Binding(get: { marking != 0 }, set: { if !$0 { marking = 0 } })) {
            if let picture = marking == 1 ? still : bridge.frame {
                TraceSelection(still: picture, control: true) { area in
                    if let area {
                        let target = NormalizedTargetPoint(u: area.midX, v: area.midY, margin: 0)
                        if marking == 1 { bridge.primaryTarget = target }
                        else { bridge.secondTarget = target; bridge.shareActions = true }
                    }
                    marking = 0
                }
            }
        }
        if bridge.second == nil {
        Section("Nearby play") {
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
}

struct LocalBridgePane: View {
    let bridge: GameBridge
    var body: some View {
        if let frame = bridge.frame {
            Image(decorative: frame.image, scale: 1).resizable().scaledToFit()
                .overlay {
                    GeometryReader { proxy in
                        Color.clear.contentShape(.rect)
                            .gesture(DragGesture(minimumDistance: 0)
                                .onChanged { bridge.direct($0.location, size: proxy.size, end: false) }
                                .onEnded { bridge.direct($0.location, size: proxy.size, end: true) })
                    }
                }
                .overlay { Rectangle().stroke(.cyan, lineWidth: 2).allowsHitTesting(false) }
                .onDisappear { bridge.cancelDrag() }
                .accessibilityLabel(bridge.title)
        } else if !bridge.stopping {
            ProgressView(bridge.title).padding().background(.regularMaterial)
        }
    }
}
