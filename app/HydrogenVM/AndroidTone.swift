import AVFoundation
import SwiftUI

/// One of Android 4's alarms, ringtones or notification sounds (AndroidArt/Tones).
struct AndroidTone: Identifiable, Hashable {
    enum Kind: String { case alarms, ringtones, notifications }
    let kind: Kind
    let name: String
    /// What a setting keeps, and the file's name.
    var id: String { "tone-" + kind.rawValue + "-" + name }
    /// "UrsaMinor" is shown as "Ursa Minor".
    var title: String { name.reduce(into: "") { $0 += $1.isUppercase && !$0.isEmpty ? " " + String($1) : String($1) } }
    var url: URL? { Bundle.main.url(forResource: id, withExtension: "m4a") }

    static let none = "none"
    static let alarmKey = "device.holo.alarmTone", alarmFirst = "tone-alarms-Cesium"
    static let noticeKey = "device.holo.noticeTone", noticeFirst = "tone-notifications-Proxima"

    init?(id: String) {
        let parts = id.split(separator: "-", maxSplits: 2).map(String.init)
        guard parts.count == 3, parts[0] == "tone", let kind = Kind(rawValue: parts[1]) else { return nil }
        (self.kind, name) = (kind, parts[2])
    }

    static func all(_ kind: Kind) -> [AndroidTone] {
        (Bundle.main.urls(forResourcesWithExtension: "m4a", subdirectory: nil) ?? [])
            .compactMap { AndroidTone(id: $0.deletingPathExtension().lastPathComponent) }
            .filter { $0.kind == kind }.sorted { $0.name < $1.name }
    }
}

/// Plays one tone at a time, through what the app plays its sound with: the silent switch quiets it.
@MainActor @Observable
final class TonePlayer {
    private(set) var isRinging = false
    @ObservationIgnored private var player: AVAudioPlayer?
    @ObservationIgnored private var end: Task<Void, Never>?

    func play(_ id: String, loops: Bool = false) {
        stop()
        guard let url = AndroidTone(id: id)?.url, let new = try? AVAudioPlayer(contentsOf: url) else { return }
        new.numberOfLoops = loops ? -1 : 0
        new.play()
        player = new
        // A ringtone is long; a taste of it will do.
        if !loops { finish(after: 8) }
    }

    /// Until the player stops it, for a minute at most.
    func ring(_ id: String) {
        play(id, loops: true)
        isRinging = true
        finish(after: 60)
    }

    func stop() {
        end?.cancel()
        player?.stop()
        (player, isRinging) = (nil, false)
    }

    private func finish(after seconds: Double) {
        end = Task { [weak self] in
            try? await Task.sleep(for: .seconds(seconds))
            if !Task.isCancelled { self?.stop() }
        }
    }
}

/// A list of tones; a touch plays and chooses one.
struct TonePage: View {
    let title: String
    let kinds: [AndroidTone.Kind]
    @AppStorage private var chosen: String
    @State private var player = TonePlayer()

    init(title: String, key: String, first: String, kinds: [AndroidTone.Kind]) {
        (self.title, self.kinds) = (title, kinds)
        _chosen = AppStorage(wrappedValue: first, key)
    }

    var body: some View {
        GlossForm {
            GlossSection { row("None", AndroidTone.none) }.listRowBackground(GlossRow())
            ForEach(kinds, id: \.self) { kind in
                GlossSection {
                    ForEach(AndroidTone.all(kind)) { tone in row(tone.title, tone.id) }
                } header: { Text(kind.rawValue.capitalized) }
                .listRowBackground(GlossRow())
            }
        }
        .glossList().navigationTitle(title).navigationBarTitleDisplayMode(.inline)
        .onDisappear { player.stop() }
    }

    private func row(_ name: String, _ id: String) -> some View {
        Button { chosen = id; player.play(id) } label: {
            HStack {
                Text(name).foregroundStyle(Gloss.ink)
                Spacer()
                if chosen == id { Image(systemName: "checkmark").foregroundStyle(Gloss.link) }
            }.contentShape(.rect)
        }
        .accessibilityAddTraits(chosen == id ? .isSelected : [])
        .accessibilityIdentifier(id)
    }
}
