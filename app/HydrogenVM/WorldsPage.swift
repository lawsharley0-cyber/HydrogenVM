import SwiftUI

/// "Worlds that connect": something done in one game rewards the player in another. All on this phone.
struct WorldsPage: View {
    let app: InstalledApp
    @State private var map = WorldMap()
    @State private var edited: WorldLink?
    @State private var problem: String?
    private var games: [InstalledApp] { LibraryStore.shared.apps.filter(\.info.runnable) }
    private var id: String { app.info.bundleIdentifier }

    var body: some View {
        List {
            let waiting = map.waiting(for: id)
            if !waiting.isEmpty {
                GlossSection("Waiting for you here") {
                    ForEach(waiting) { one in
                        Label("From \(PlayDirector.title(one.from)): \(text(one.reward, in: one.to))\(one.count > 1 ? ", \(one.count) times" : "")", systemImage: "gift.fill").foregroundStyle(Gloss.ink)
                    }
                }
                .listRowBackground(Gloss.card)
            }
            GlossSection {
                ForEach(map.links.filter { $0.from == id || $0.to == id }) { link in
                    Toggle(isOn: Binding { link.isOn } set: { var new = link; new.isOn = $0; save(new) }) {
                        Button { edited = link } label: { Text(text(link)).foregroundStyle(Gloss.ink).frame(maxWidth: .infinity, alignment: .leading).contentShape(.rect) }.buttonStyle(.plain)
                    }
                    .accessibilityIdentifier("worlds-link")
                    .swipeActions { Button("Delete", role: .destructive) { change { map in map.links.removeAll { $0.id == link.id } } } }
                }
                if games.count > 1 {
                    Button("Connect two games", systemImage: "plus") {
                        edited = WorldLink(from: id, when: .trophy, to: games.first { $0.id != app.id }?.info.bundleIdentifier ?? id, reward: .effect(.rainbow, seconds: 20))
                    }
                    .accessibilityIdentifier("worlds-add")
                }
            } header: { Text("Connected") } footer: {
                Text(games.count > 1 ? "The present waits until you play the other game. Coins and other numbers need a rule in that game: play it, open Change a number, find the number, and choose Change its rule. Nothing goes over the internet."
                     : "This needs a second game in your library.")
            }
            .listRowBackground(Gloss.card)
        }
        .glossList()
        .navigationTitle("Worlds that connect")
        .navigationBarTitleDisplayMode(.inline)
        .onAppear { map = PlayRuleStore().worlds() }
        .sheet(item: $edited) { link in NavigationStack { WorldEditor(games: games, link: link) { save($0) } } }
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) { Button("OK", role: .cancel) {} } message: { Text(problem ?? "") }
    }

    private func text(_ reward: WorldLink.Reward, in game: String) -> String {
        switch reward {
        case .give(let rule, let much): PlayDeed.give(rule: rule, much).text(PlayRuleStore().book(game).rules)
        case .effect(let effect, let seconds): PlayDeed.effect(effect, seconds: seconds).text([])
        }
    }
    private func text(_ link: WorldLink) -> String {
        "When \(link.when.text(PlayRuleStore().book(link.from).rules)) in \(PlayDirector.title(link.from)): \(text(link.reward, in: link.to)) in \(PlayDirector.title(link.to))"
    }
    private func save(_ link: WorldLink) {
        change { map in if let at = map.links.firstIndex(where: { $0.id == link.id }) { map.links[at] = link } else { map.links.append(link) } }
    }
    private func change(_ work: (inout WorldMap) -> Void) {
        let store = PlayRuleStore()
        var new = store.worlds()
        work(&new)
        do { try store.save(new); map = new } catch { problem = error.localizedDescription }
    }
}

private struct WorldEditor: View {
    let games: [InstalledApp]
    @State var link: WorldLink
    let save: (WorldLink) -> Void
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        let from = PlayRuleStore().book(link.from).rules, to = PlayRuleStore().book(link.to).rules
        List {
            GlossSection("When in") {
                game("Game", Binding { link.from } set: { link.from = $0; if link.when.rule != nil { link.when = .trophy } })
                MomentFields(rules: from, moment: $link.when)
            }
            .listRowBackground(Gloss.card)
            GlossSection {
                game("Game", Binding { link.to } set: { link.to = $0; if link.reward.rule != nil { link.reward = .effect(.rainbow, seconds: 20) } })
                if let first = to.first {
                    GlossChoiceRow(title: "Present", shown: link.reward.rule == nil ? "A surprise" : "More of a number", choice: Binding { link.reward.rule != nil } set: { link.reward = $0 ? .give(rule: first.id, 100) : .effect(.rainbow, seconds: 20) }) {
                        Text("More of a number").tag(true)
                        Text("A surprise").tag(false)
                    }
                }
                switch link.reward {
                case .give(let rule, let much):
                    NumberChoice(rules: to, rule: Binding { rule } set: { link.reward = .give(rule: $0, much) })
                    AmountField(amount: Binding { much } set: { link.reward = .give(rule: rule, $0) })
                case .effect(let effect, let seconds):
                    EffectFields(effect: Binding { effect } set: { link.reward = .effect($0, seconds: seconds) }, seconds: Binding { seconds } set: { link.reward = .effect(effect, seconds: $0) })
                }
            } header: { Text("Then in") } footer: { if to.isEmpty { Text("This game has no rules yet, so it can only get a surprise: an effect for some seconds.") } }
            .listRowBackground(Gloss.card)
        }
        .glossList()
        .navigationTitle("Connect")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() }.barButton() }
            ToolbarItem(placement: .confirmationAction) { Button("Use it") { save(link); dismiss() }.barButton(.done).disabled(link.from == link.to).accessibilityIdentifier("world-save") }
        }
    }
    private func game(_ title: String, _ chosen: Binding<String>) -> some View {
        GlossChoiceRow(title: title, shown: games.first { $0.info.bundleIdentifier == chosen.wrappedValue }?.title ?? "Choose", choice: chosen) { ForEach(games) { Text($0.title).tag($0.info.bundleIdentifier) } }
    }
}
