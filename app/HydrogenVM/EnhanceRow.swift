import Combine
import SwiftUI

extension Enhancement {
    @MainActor static func current(_ bundleID: String) -> Setup {
        current(bundleID, higherResolution: RunModel.higherResolution(for: bundleID), fills: GuestScreenSettings.virtualScreen(bundleID: bundleID),
                unlocked: RunModel.unlocksFrameRate(for: bundleID))
    }

    @MainActor static func valid(_ bundleID: String) -> Enhancement? { valid(bundleID, now: current(bundleID)) }

    @MainActor static func use(_ setup: Setup, _ bundleID: String) {
        let defaults = UserDefaults.standard
        defaults.set(setup.scale > 1, forKey: RunModel.higherResolutionKey(bundleID))
        defaults.set(setup.scale == 2 ? 2 : 3, forKey: PlaySettings.key(.scale, bundleID))
        defaults.set(setup.sharp, forKey: PlaySettings.key(.sharp2D, bundleID))
        defaults.set(setup.unlocked, forKey: RunModel.unlockFPSKey(bundleID))
        GuestScreenSettings.setVirtualScreen(setup.fills, bundleID: bundleID)
    }

    /// Call once, when the app starts.
    @MainActor static func takeBackFirstVersion() { takeBackFirstVersion(now: { current($0) }, restore: { use($0, $1) }) }

    /// Keeps it, and the next start goes by it.
    @MainActor func use(for bundleID: String) {
        Self.keep(setup, after: Self.current(bundleID)) { Self.save(self, bundleID) } settings: { Self.use(setup, bundleID) }
    }
}

/// "Enhance for me" on a game's page, with the question after a visit.
struct EnhanceRow: View {
    let app: InstalledApp
    /// The settings changed, so the switches below show something else.
    let changed: () -> Void
    @State private var one: Enhancement?
    @State private var asking = false
    @State private var choosing = false
    private var bundleID: String { app.info.bundleIdentifier }

    var body: some View {
        GlossLinkRow(title: "Enhance for me", systemImage: "sparkles",
                     detail: one?.detail ?? "Finds the best picture that this iPhone draws smoothly, while you play") {
            one = Enhancement.valid(bundleID)
            if one?.question != nil { asking = true } else if one == nil { start() } else { choosing = true }
        }
        .accessibilityIdentifier("game-enhance")
        .task(id: LibraryStore.shared.savesChanged) {
            one = Enhancement.valid(bundleID)
            // After a visit, and not while the player's page still closes.
            guard one?.question != nil else { return }
            try? await Task.sleep(for: .milliseconds(600))
            if !Task.isCancelled { asking = true }
        }
        // A switch below was moved by hand. After all of a change is made, not in the middle of it.
        .onReceive(NotificationCenter.default.publisher(for: UserDefaults.didChangeNotification).receive(on: RunLoop.main)) { _ in
            let now = Enhancement.valid(bundleID)
            if now != one { one = now }
        }
        .alert(one?.question?.title ?? "", isPresented: $asking, presenting: one?.question) { question in
            Button(question.yes) { answer(.right) }
            Button(question.no) { answer(.wrong) }
            Button("Ask me next time", role: .cancel) {}
        } message: { question in
            Text(question.message(one?.setup ?? .init()))
        }
        .confirmationDialog("Enhance for me", isPresented: $choosing) {
            Button("Start again") { start() }
            Button("Undo") { undo() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("\(one?.detail ?? ""). Undo brings back \(one?.before.words ?? "").")
        }
    }

    private func start() {
        // Trying again goes on from what the player had in the first place.
        let new = Enhancement(before: one?.before ?? Enhancement.current(bundleID), drawsWithGPU: !RunModel.softwareRendering(for: bundleID),
                              canUnlock: !app.info.isAndroid && RunModel.compatFallback(for: bundleID) != "frame-rate-cap",
                              canFill: !app.playsAsTablet && !GuestScreenSettings.oldPhone(bundleID: bundleID) && GuestScreenSettings.record(bundleID: bundleID) != .broken,
                              known: Enhancement.known(bundleID))
        new.use(for: bundleID)
        one = new
        changed()
    }

    private func answer(_ answer: Enhancement.Answer) {
        let now = Enhancement.valid(bundleID)
        guard let new = one?.answered(answer, now: now) else { one = now; return }
        new.use(for: bundleID)
        one = new
        changed()
        // It has something to offer now. The question before has to be gone first.
        guard new.question != nil else { return }
        Task {
            try? await Task.sleep(for: .milliseconds(500))
            if one?.question != nil { asking = true }
        }
    }

    private func undo() {
        guard let old = one?.before else { return }
        Enhancement.use(old, bundleID)
        Enhancement.save(nil, bundleID)
        one = nil
        changed()
    }
}
