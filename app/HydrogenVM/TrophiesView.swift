import SwiftUI

/// "Trophy room": the achievements and high scores that the game handed over, for the save that is played now.
struct TrophiesView: View {
    let app: InstalledApp
    @AppStorage private var keeps: Bool
    @State private var player = ""
    @State private var trophies: HVMTrophies?

    init(app: InstalledApp) {
        self.app = app
        _keeps = AppStorage(wrappedValue: false, PlaySettings.key(.trophies, app.info.bundleIdentifier))
    }

    var body: some View {
        List {
            Section {
                Toggle("Keep trophies and scores", isOn: $keeps)
                    .accessibilityIdentifier("trophies-keep")
            } footer: {
                Text("The game finds you signed in, as it did with Game Center, and what it sends stays on this iPhone. Nothing goes to the internet. If a game waits at the start because of it, switch it off.")
            }
            .listRowBackground(Gloss.card)
            if let trophies, !trophies.achievements.isEmpty { achievements(trophies.achievements) }
            if let trophies, !trophies.scores.isEmpty { scores(trophies.scores) }
            if let trophies, trophies.achievements.isEmpty && trophies.scores.isEmpty { nothing }
        }
        .glossList()
        .navigationTitle(player.isEmpty ? "Trophies" : "Trophies of \(player)")
        .navigationBarTitleDisplayMode(.inline)
        .task(id: LibraryStore.shared.savesChanged) { await load() }
    }

    private func achievements(_ all: [HVMAchievement]) -> some View {
        let done = all.filter { $0.earned != nil }.count
        return Section(done == 0 ? "Achievements" : "Achievements, \(done) earned") {
            ForEach(all, id: \.identifier) { one in
                HStack(spacing: 12) {
                    Image(systemName: one.earned == nil ? "circle.dotted" : "trophy.fill")
                        .foregroundStyle(one.earned == nil ? Gloss.chevron : Color(red: 0.80, green: 0.60, blue: 0.13)).frame(width: 28)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(one.name).foregroundStyle(Gloss.ink)
                        if let earned = one.earned {
                            Text(earned.formatted(date: .abbreviated, time: .omitted)).font(.footnote).foregroundStyle(Gloss.inkSoft)
                        } else {
                            ProgressView(value: one.percent, total: 100).tint(Gloss.link)
                        }
                    }
                    Spacer(minLength: 0)
                    if one.earned == nil { Text("\(Int(one.percent)) %").font(.footnote.monospacedDigit()).foregroundStyle(Gloss.inkSoft) }
                }
                .accessibilityElement(children: .combine)
            }
        }
        .listRowBackground(Gloss.card)
    }

    private func scores(_ all: [HVMHighScore]) -> some View {
        Section {
            ForEach(all, id: \.identifier) { one in
                HStack(alignment: .firstTextBaseline) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(one.name).foregroundStyle(Gloss.ink)
                        Text(Self.detail(one)).font(.footnote).foregroundStyle(Gloss.inkSoft)
                    }
                    Spacer(minLength: 8)
                    Text(one.highest.formatted()).font(.title3.monospacedDigit().weight(.semibold)).foregroundStyle(Gloss.ink)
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
        Section {
            Text(keeps ? "Nothing yet. Play \(app.title), and what it sends shows up here. Not every game has trophies." : "Nothing yet.")
                .foregroundStyle(Gloss.inkSoft)
        }
        .listRowBackground(Gloss.card)
    }

    private func load() async {
        let saves = app.saves, id = app.info.bundleIdentifier
        let (name, file) = await Task.detached { () -> (String, String) in
            let current = saves.current
            return (saves.all.count > 1 ? current.name : "", current.save.trophies.path(percentEncoded: false))
        }.value
        player = name
        trophies = HVMTrophies(file: file, bundleIdentifier: id)   // a small file
    }
}
