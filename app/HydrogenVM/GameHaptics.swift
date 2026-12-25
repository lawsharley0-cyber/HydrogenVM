import AudioToolbox
import CoreHaptics
import GameController

/// Makes the phone buzz when the game asks for it, or the controller, if one with a motor is connected.
@MainActor
final class GameHaptics {
    private var engine: CHHapticEngine?
    /// The controller that `engine` belongs to; nil: the phone.
    private var controller: ObjectIdentifier?
    private var playing: [any CHHapticPatternPlayer] = []

    func play(_ vibration: HVMVibration) {
        stop()
        let inHands = GCController.current.flatMap { $0.haptics == nil ? nil : $0 }
        if vibration.classic && inHands == nil {
            AudioServicesPlaySystemSound(kSystemSoundID_Vibrate)   // the very buzz that those games had
            return
        }
        let pattern = vibration.classic ? BuzzPattern(milliseconds: [0, 400], repeatFrom: -1)
                                        : BuzzPattern(milliseconds: vibration.pattern.map(\.intValue), repeatFrom: vibration.repeatFrom)
        guard !pattern.once.isEmpty || !pattern.again.isEmpty else { return }
        do {
            guard let engine = try ready(for: inHands) else { return }
            try engine.start()
            if !pattern.once.isEmpty {
                let player = try engine.makePlayer(with: Self.haptic(pattern.once))
                try player.start(atTime: CHHapticTimeImmediate)
                playing.append(player)
            }
            if !pattern.again.isEmpty {
                let player = try engine.makeAdvancedPlayer(with: Self.haptic(pattern.again))
                player.loopEnabled = true
                player.loopEnd = pattern.againLength
                try player.start(atTime: pattern.onceLength > 0 ? engine.currentTime + pattern.onceLength : CHHapticTimeImmediate)
                playing.append(player)
            }
        } catch {
            RunModel.console("[vibration] \(error.localizedDescription)")
            engine = nil
        }
    }

    func stop() {
        for player in playing { try? player.stop(atTime: CHHapticTimeImmediate) }
        playing.removeAll()
    }

    /// The game is over.
    func end() {
        stop()
        engine?.stop()
        engine = nil
    }

    private static func haptic(_ buzzes: [BuzzPattern.Buzz]) throws -> CHHapticPattern {
        // An old motor had one strength and a dull feel.
        let feel = [CHHapticEventParameter(parameterID: .hapticIntensity, value: 1), CHHapticEventParameter(parameterID: .hapticSharpness, value: 0.3)]
        return try CHHapticPattern(events: buzzes.map { CHHapticEvent(eventType: .hapticContinuous, parameters: feel, relativeTime: $0.start, duration: $0.length) },
                                   parameters: [])
    }

    private func ready(for inHands: GCController?) throws -> CHHapticEngine? {
        let id = inHands.map { ObjectIdentifier($0) }
        if let engine, controller == id { return engine }
        engine?.stop()
        engine = nil
        let made: CHHapticEngine?
        if let inHands { made = inHands.haptics?.createEngine(withLocality: .default) }
        else { made = CHHapticEngine.capabilitiesForHardware().supportsHaptics ? try CHHapticEngine() : nil }
        guard let made else { return nil }
        made.playsHapticsOnly = true   // it stays away from the game's sound
        made.isAutoShutdownEnabled = true
        // iOS ends it when the app goes away or a controller is switched off. The next buzz starts a new one.
        let which = ObjectIdentifier(made)
        made.stoppedHandler = { [weak self] _ in Task { @MainActor in self?.forget(which) } }
        made.resetHandler = { [weak self] in Task { @MainActor in self?.forget(which) } }
        engine = made
        controller = id
        return made
    }

    private func forget(_ which: ObjectIdentifier) {
        guard let engine, ObjectIdentifier(engine) == which else { return }
        self.engine = nil
        playing.removeAll()
    }
}
