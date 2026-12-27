import SwiftUI

/// "Trophy room": the achievements and high scores that the game handed over, for the save that is played now: a player's,
/// or the one that the game has with mods.
struct TrophiesView: View {
    let app: InstalledApp
    @AppStorage private var keeps: Bool
    @State private var title = "Trophies"
    @State private var isModded = false
    @State private var trophies: HVMTrophies?

    init(app: InstalledApp) {
        self.app = app
        _keeps = AppStorage(wrappedValue: false, PlaySettings.key(.trophies, app.info.bundleIdentifier))
    }

    var body: some View {
        List {
            GlossSection {
                Toggle("Keep trophies and scores", isOn: $keeps)
                    .accessibilityIdentifier("trophies-keep")
            } footer: {
                Text("The game finds you signed in, as it did with Game Center, and what it sends stays on this iPhone. Nothing goes to the internet. If a game waits at the start because of it, switch it off.\(isModded ? "\n\nThis is what you earned with mods. What you earned without them comes back when they are off." : "")")
            }
            .listRowBackground(Gloss.card)
            if let trophies, !trophies.achievements.isEmpty { achievements(trophies.achievements) }
            if let trophies, !trophies.scores.isEmpty { scores(trophies.scores) }
            if let trophies, trophies.achievements.isEmpty && trophies.scores.isEmpty { nothing }
        }
        .glossList(.felt)
        .navigationTitle(title)
        .navigationBarTitleDisplayMode(.inline)
        .task(id: LibraryStore.shared.savesChanged) { await load() }
    }

    private func achievements(_ all: [HVMAchievement]) -> some View {
        let done = all.filter { $0.earned != nil }.count
        return GlossSection(done == 0 ? "Achievements" : "Achievements, \(done) earned") {
            ForEach(all, id: \.identifier) { one in
                HStack(spacing: 12) {
                    Image(systemName: one.earned == nil ? "circle.dotted" : "trophy.fill")
                        .foregroundStyle(one.earned == nil ? Gloss.chevron : Color(red: 0.80, green: 0.60, blue: 0.13)).frame(width: 28)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(one.name).foregroundStyle(Gloss.ink)
                        if let earned = one.earned {
                            Text(earned.formatted(date: .abbreviated, time: .omitted)).font(.old(13)).foregroundStyle(Gloss.inkSoft)
                        } else {
                            ProgressView(value: one.percent, total: 100).tint(Gloss.link)
                        }
                    }
                    Spacer(minLength: 0)
                    if one.earned == nil { Text("\(Int(one.percent)) %").font(.old(13).monospacedDigit()).foregroundStyle(Gloss.inkSoft) }
                }
                .accessibilityElement(children: .combine)
            }
        }
        .listRowBackground(Gloss.card)
    }

    private func scores(_ all: [HVMHighScore]) -> some View {
        GlossSection {
            ForEach(all, id: \.identifier) { one in
                HStack(alignment: .firstTextBaseline) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(one.name).foregroundStyle(Gloss.ink)
                        Text(Self.detail(one)).font(.old(13)).foregroundStyle(Gloss.inkSoft)
                    }
                    Spacer(minLength: 8)
                    Text(one.highest.formatted()).font(.old(20, .semibold).monospacedDigit()).foregroundStyle(Gloss.ink)
                }
                .accessibilityElement(children: .combine)
            }
        } header: {
            Text("Scores")
        } footer: {
            Text("The large number is the highest. In a race against the clock the lowest is the best.")
        }
        .listRowBackground(Gloss.card)
    }

    private static func detail(_ one: HVMHighScore) -> String {
        let when = one.latestDate.formatted(date: .abbreviated, time: .omitted)
        return one.count < 2 ? when : "Lowest \(one.lowest.formatted()) · last \(one.latest.formatted()), \(when)"
    }

    private var nothing: some View {
        GlossSection {
            Text(keeps ? "Nothing yet. Play \(app.title), and what it sends shows up here. Not every game has trophies." : "Nothing yet.")
                .foregroundStyle(Gloss.inkSoft)
        }
        .listRowBackground(Gloss.card)
    }

    private func load() async {
        let saves = app.saves, mods = app.modStore, id = app.info.bundleIdentifier
        let (modded, player, file) = await Task.detached { () -> (Bool, String?, String) in
            if let launch = mods.launch { return (true, nil, launch.save.trophies.path(percentEncoded: false)) }
            let current = saves.current
            return (false, saves.all.count > 1 ? current.name : nil, current.save.trophies.path(percentEncoded: false))
        }.value
        isModded = modded
        title = modded ? "Trophies with mods" : player.map { "Trophies of \($0)" } ?? "Trophies"
        trophies = HVMTrophies(file: file, bundleIdentifier: id)   // a small file
    }
}
