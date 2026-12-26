import Combine
import SwiftUI

extension Enhancement {
    @MainActor static func current(_ bundleID: String) -> Setup {
        current(bundleID, higherResolution: RunModel.higherResolution(for: bundleID), fills: GuestScreenSettings.virtualScreen(bundleID: bundleID))
    }

    /// The one for this game, as long as nobody moved a switch by hand since: then the player knows better.
    @MainActor static func valid(_ bundleID: String) -> Enhancement? { load(bundleID).flatMap { $0.setup == current(bundleID) ? $0 : nil } }

    @MainActor static func use(_ setup: Setup, _ bundleID: String) {
        let defaults = UserDefaults.standard
        defaults.set(setup.scale > 1, forKey: RunModel.higherResolutionKey(bundleID))
        defaults.set(setup.scale == 2 ? 2 : 3, forKey: PlaySettings.key(.scale, bundleID))
        defaults.set(setup.sharp, forKey: PlaySettings.key(.sharp2D, bundleID))
        GuestScreenSettings.setVirtualScreen(setup.fills, bundleID: bundleID)
    }

    /// Keeps it, and the next start goes by it.
    @MainActor func use(for bundleID: String) {
        Self.save(self, bundleID)
        Self.use(setup, bundleID)
    }
}

/// "Enhance for me" on a game's page, with the question after a visit.
struct EnhanceRow: View {
    let bundleID: String
    /// The settings changed, so the switches below show something else.
    let changed: () -> Void
    @State private var one: Enhancement?
    @State private var asking = false
    @State private var choosing = false

    var body: some View {
        GlossLinkRow(title: "Enhance for me", systemImage: "sparkles",
                     detail: one?.detail ?? "Finds the best picture that this iPhone draws smoothly, while you play") {
            one = Enhancement.valid(bundleID)
            if one?.asks == true { asking = true } else if one == nil { start() } else { choosing = true }
        }
        .accessibilityIdentifier("game-enhance")
        .task(id: LibraryStore.shared.savesChanged) {
            one = Enhancement.valid(bundleID)
            // After a visit, and not while the player's page still closes.
            guard one?.asks == true else { return }
            try? await Task.sleep(for: .milliseconds(600))
            if !Task.isCancelled { asking = true }
        }
        // A switch below was moved by hand. After all of a change is made, not in the middle of it.
        .onReceive(NotificationCenter.default.publisher(for: UserDefaults.didChangeNotification).receive(on: RunLoop.main)) { _ in
            let now = Enhancement.valid(bundleID)
            if now != one { one = now }
        }
        .alert("Did everything look right?", isPresented: $asking) {
            Button("Yes") { answer(.right) }
            Button("No, something was off") { answer(.wrong) }
            Button("Ask me next time", role: .cancel) {}
        } message: {
            Text("The game ran with \(one?.setup.words ?? ""). A black strip, buttons in the wrong place or a broken picture mean no. Speed is measured, so don't mind that.")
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
                              canFill: !GuestScreenSettings.oldPhone(bundleID: bundleID) && GuestScreenSettings.record(bundleID: bundleID) != .broken)
        new.use(for: bundleID)
        one = new
        changed()
    }

    private func answer(_ answer: Enhancement.Answer) {
        // The question was about settings that may be others by now. Those the player chose stay.
        guard var new = one, new == Enhancement.valid(bundleID) else { one = Enhancement.valid(bundleID); return }
        new.answer(answer)
        new.use(for: bundleID)
        one = new
        changed()
    }

    private func undo() {
        guard let old = one?.before else { return }
        Enhancement.use(old, bundleID)
        Enhancement.save(nil, bundleID)
        one = nil
        changed()
    }
}
