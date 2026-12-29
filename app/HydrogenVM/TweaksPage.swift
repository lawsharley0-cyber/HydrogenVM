import SwiftUI

// "Game tweaks": how hard things hit, how fast they are, what they cost. GameTweaks.swift finds the numbers in the game's
// files and makes the mod.

extension ValueKind {
    var title: String {
        switch self {
        case .money: "Money"
        case .lives: "Lives"
        case .progress: "Progress"
        case .score: "Scores"
        case .items: "Items"
        case .damage: "Damage and strength"
        case .blast: "Blasts and reach"
        case .health: "Health and armor"
        case .speed: "Speed, jumps and gravity"
        case .time: "How long things take"
        case .price: "Prices"
        case .reward: "Rewards"
        case .amount: "How many"
        case .chance: "Luck"
        case .size: "Size"
        }
    }
    var symbol: String {
        switch self {
        case .damage: "bolt.fill"
        case .blast: "burst.fill"
        case .health, .lives: "heart.fill"
        case .speed: "hare.fill"
        case .time: "timer"
        case .price: "tag.fill"
        case .reward, .money: "gift.fill"
        case .amount, .items: "square.stack.3d.up.fill"
        case .chance: "dice.fill"
        case .size: "arrow.up.left.and.arrow.down.right"
        case .progress, .score: "flag.fill"
        }
    }
}

@MainActor
@Observable
final class TweaksModel {
    let app: InstalledApp
    /// nil: still reading.
    private(set) var rules: GameRules?
    /// What the mod does now, and what the page shows.
    private(set) var made = Tweaks()
    var wanted = Tweaks()
    /// The mod is from an earlier version of the game.
    private(set) var isOutdated = false
    private(set) var isWorking = false
    var problem: String?
    var isDone = false

    init(app: InstalledApp) {
        self.app = app
        let maker = TweakMaker(store: app.modStore)
        made = maker.tweaks ?? Tweaks()
        wanted = made
        isOutdated = maker.isOutdated
    }

    func load() async {
        let bundle = app.bundleDir
        // Leaving the page stops it.
        let stop = Stop()
        rules = await withTaskCancellationHandler {
            await Task.detached(priority: .userInitiated) { GameRules.read(bundle) { !stop.isSet } }.value
        } onCancel: { stop.set() }
    }

    func make(_ tweaks: Tweaks) {
        guard !isWorking, let rules else { return }
        isWorking = true
        let maker = TweakMaker(store: app.modStore)
        Task {
            // A phone that locks would stop in the middle.
            UIApplication.shared.isIdleTimerDisabled = true
            let failure = await Task.detached(priority: .userInitiated) { () -> String? in
                do { try maker.make(tweaks, rules: rules) } catch { return error.localizedDescription }
                return nil
            }.value
            UIApplication.shared.isIdleTimerDisabled = false
            isWorking = false
            if let failure { problem = failure; return }
            (made, wanted, isOutdated) = (tweaks, tweaks, false)
            isDone = !tweaks.isNothing
        }
    }

    private final class Stop: @unchecked Sendable {
        private let lock = NSLock()
        private var value = false
        var isSet: Bool { lock.withLock { value } }
        func set() { lock.withLock { value = true } }
    }
}

struct TweaksPage: View {
    @State private var model: TweaksModel
    @State private var query: String
    @State private var items: [GameRules.Item] = []
    @State private var edited: GameValue?
    @State private var selected: GameRules.Item?
    @State private var comparison: GameRules.Item?
    @State private var delta: Double?
    init(app: InstalledApp, itemQuery: String = "", delta: Double? = nil) {
        _delta = State(initialValue: delta)
        _query = State(initialValue: itemQuery)
        _model = State(initialValue: TweaksModel(app: app))
    }

    private var inspector: some View {
        Section("Item inspector") {
            if let delta {
                Text("Suggestions match the observed change of " + String(abs(delta)) + ". Check the item and file before changing it.")
                Button("Show all items") { self.delta = nil; selected = nil; items = model.rules?.items ?? [] }
            }
            TextField("Search items, files or properties", text: $query)
                .autocorrectionDisabled()
                .onChange(of: query) { _, _ in selected = nil }
            if let comparison {
                Text("Comparing with " + comparison.name).font(.subheadline)
                Text(comparison.id.file).font(.caption)
                Button("Clear comparison") { self.comparison = nil }
            }
            if let item = selected {
                Button("Compare with another item") { comparison = item; selected = nil; query = "" }
                Button("Choose another item") { selected = nil }
                Text(item.name).bold()
                Text(item.id.file).font(.caption)
                ForEach(item.fields) { field in
                    let changed = model.wanted.single[item.id.file]?[field.id]
                    Button { edited = field } label: {
                        LabeledContent(field.title, value: (changed ?? field.value).shown)
                    }
                    if let source = comparison, source.id != item.id, let other = source.counterpart(for: field) {
                        let donor = model.wanted.single[source.id.file]?[other.id] ?? other.value
                        Button("Copy " + other.title + " · " + donor.shown + " from " + source.name) {
                            model.wanted.single[item.id.file, default: [:]][field.id] = donor
                        }.font(.subheadline)
                    }
                    if changed != nil {
                        Button("Reset " + field.title) { model.wanted.single[item.id.file]?[field.id] = nil }
                    }
                }
            } else {
                let terms = ValueName.words(query)
                let matches = items.lazy.filter { item in
                    let text = item.name + " " + item.id.file + " " + item.fields.map(\.title).joined(separator: " ")
                    return terms.allSatisfy { text.localizedCaseInsensitiveContains($0) }
                }.prefix(31)
                if matches.isEmpty { Text("No matching item. Try a shorter name or a property like damage.") }
                ForEach(Array(matches.prefix(30))) { item in
                    Button { selected = item } label: {
                        VStack(alignment: .leading) {
                            Text(item.name)
                            Text(item.id.file + " · " + item.fields.prefix(4).map(\.title).joined(separator: ", ")).font(.caption)
                        }
                    }
                }
                if matches.count > 30 { Text("More items available. Narrow your search.") }
            }
        }
        .sheet(item: $edited) { value in
            if let item = selected {
                ValueSheet(value: value, place: item.name) { model.wanted.single[item.id.file, default: [:]][value.id] = $0 }
            }
        }
    }

    var body: some View {
        List {
            if let rules = model.rules {
                if rules.families.isEmpty { nothing } else {
                    inspector
                    kinds(rules)
                    make
                }
            } else {
                GlossSection { HStack(spacing: 12) { ProgressView(); Text("Reading the game's rules…").font(.old(15)).foregroundStyle(Gloss.inkSoft) } }.listRowBackground(Gloss.card)
            }
        }
        .glossList()
        .disabled(model.isWorking)
        .navigationTitle("Game tweaks")
        .navigationBarTitleDisplayMode(.inline)
        .navigationDestination(for: ValueKind.self) { KindTweaks(model: model, kind: $0) }
        .navigationDestination(for: FamilyID.self) { FamilyTweaks(model: model, id: $0.id) }
        .task { if model.rules == nil { await model.load(); items = delta.flatMap { model.rules?.candidates(delta: $0) } ?? model.rules?.items ?? [] } }
        .alert("That didn't work", isPresented: Binding(get: { model.problem != nil }, set: { if !$0 { model.problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(model.problem ?? "") }
        .alert("The tweaks are on", isPresented: $model.isDone) {
            Button("OK", role: .cancel) {}
        } message: { Text("Play \(model.app.title) to feel them. They are a mod, so you can switch them off under Mods, and your normal save stays as it is.") }
    }

    struct FamilyID: Hashable { let id: String }

    private var nothing: some View {
        GlossSection {
            Text("No editable files found").font(.old(17, .bold)).foregroundStyle(Gloss.ink)
            Text("\(model.app.title) keeps its numbers inside its program, or packed in a way that the app can't read yet. Open Game tweaks in the controls while playing to capture a changing number instead.").font(.old(15)).foregroundStyle(Gloss.inkSoft)
        }
        .listRowBackground(Gloss.card)
    }

    private func kinds(_ rules: GameRules) -> some View {
        GlossSection {
            ForEach(rules.kinds) { kind in
                HStack(spacing: 12) {
                    Image(systemName: kind.symbol).foregroundStyle(Gloss.link).frame(width: 24)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(kind.title).foregroundStyle(Gloss.ink)
                        Text(examples(rules.families(of: kind))).font(.old(13)).foregroundStyle(Gloss.inkSoft).lineLimit(2)
                    }
                    Spacer(minLength: 4)
                    ChangeMenu(change: Binding(get: { model.wanted.kinds[kind.rawValue] }, set: { model.wanted.kinds[kind.rawValue] = $0 }), id: kind.rawValue)
                }
            }
        } header: { Text("What should be different?") } footer: { Text("Everything of a kind changes together. For one thing alone, open Fine-tune.") }
        .listRowBackground(Gloss.card)
    }

    /// "Sword, Axe and 22 more"
    private func examples(_ families: [GameRules.Family]) -> String {
        var names: [String] = []
        let values = families.flatMap(\.values)
        for value in values {
            let name = value.place.components(separatedBy: ", ").last.flatMap { $0.isEmpty ? nil : $0 } ?? value.title
            if !names.contains(name) { names.append(name) }
            if names.count == 2 { break }
        }
        let more = values.count - names.count
        return names.joined(separator: ", ") + (more > 0 ? " and \(more) more" : "")
    }

    @ViewBuilder private var make: some View {
        GlossSection {
            ForEach(model.rules?.kinds ?? []) { kind in
                NavigationLink(value: kind) { LabeledContent(kind.title) { let count = own(kind); if count > 0 { Text("\(count) changed") } } }
                    .accessibilityIdentifier("tweaks-fine-\(kind.rawValue)")
            }
        } header: { Text("Fine-tune") }
        .listRowBackground(Gloss.card)
        GlossSection {
            Button { model.make(model.wanted) } label: {
                HStack {
                    Label(model.made.isNothing ? "Make the tweaks" : "Make them again", systemImage: "slider.horizontal.3")
                    if model.isWorking { Spacer(); ProgressView() }
                }
            }
            .fontWeight(.semibold)
            .disabled((model.wanted == model.made && !model.isOutdated) || model.wanted.isNothing)
            .accessibilityIdentifier("tweaks-make")
            if !model.made.isNothing { Button("Back to normal", role: .destructive) { model.make(Tweaks()) }.accessibilityIdentifier("tweaks-remove") }
        } footer: {
            Text((model.isOutdated ? "The game was updated since. Make the tweaks again, and they fit the new version.\n\n" : "") + "The game itself is never changed: the tweaks are a mod. Some games keep a rule in their program too, and don't listen to all of them.")
        }
        .listRowBackground(Gloss.card)
    }
    private func own(_ kind: ValueKind) -> Int {
        (model.rules?.families(of: kind) ?? []).reduce(0) { sum, family in
            sum + (model.wanted.families[family.id] == nil ? 0 : 1) + family.values.count { model.wanted.single[family.file]?[$0.id] != nil }
        }
    }
}

/// "Normal", "×2", "Mixed up"
private struct ChangeMenu: View {
    @Binding var change: Tweaks.Change?
    let id: String
    /// What stands there when nothing is chosen.
    var normal = "Normal"

    static let factors: [Double] = [0.25, 0.5, 1.5, 2, 3, 5, 10]
    var body: some View {
        Menu {
            Picker("Change", selection: $change) {
                Text(normal).tag(Tweaks.Change?.none)
                ForEach(Self.factors, id: \.self) { Text(Tweaks.Change.times($0).text).tag(Tweaks.Change?.some(.times($0))) }
                Label("Mixed up", systemImage: "dice").tag(Tweaks.Change?.some(.random))
            }
        } label: {
            HStack(spacing: 4) {
                Text(change.map { $0 == .random ? "Mixed up" : $0.text } ?? normal).fontWeight(change == nil ? .regular : .bold)
                Image(systemName: "chevron.up.chevron.down").font(.caption)
            }
            .foregroundStyle(change == nil ? Gloss.inkSoft : Gloss.link)
            .frame(minHeight: 36)
            .contentShape(.rect)
        }
        .accessibilityIdentifier("tweak-\(id)")
    }
}

/// The lists of one kind: "Damage, in weapons.csv".
private struct KindTweaks: View {
    @Bindable var model: TweaksModel
    let kind: ValueKind

    var body: some View {
        List {
            GlossSection {
                ForEach(model.rules?.families(of: kind) ?? []) { family in
                    NavigationLink(value: TweaksPage.FamilyID(id: family.id)) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(family.title).foregroundStyle(Gloss.ink)
                            Text("\((family.file as NSString).lastPathComponent) · \(family.values.count) value\(family.values.count == 1 ? "" : "s")").font(.old(13)).foregroundStyle(Gloss.inkSoft)
                        }
                    }
                    .accessibilityIdentifier("tweaks-family-\(family.title)")
                }
            }
            .listRowBackground(Gloss.card)
        }
        .glossList()
        .navigationTitle(kind.title)
        .navigationBarTitleDisplayMode(.inline)
    }
}

/// All values of one name in one file, together or one by one.
private struct FamilyTweaks: View {
    @Bindable var model: TweaksModel
    let id: String
    @State private var edited: GameValue?
    @State private var query = ""
    private static let most = 300

    var body: some View {
        List {
            if let family = model.rules?.families.first(where: { $0.id == id }) {
                GlossSection {
                    HStack {
                        Text("All of them").foregroundStyle(Gloss.ink)
                        Spacer()
                        ChangeMenu(change: Binding(get: { model.wanted.families[family.id] }, set: { model.wanted.families[family.id] = $0 }), id: "all", normal: model.wanted.kinds[family.kind.rawValue]?.text ?? "Normal")
                    }
                } footer: { Text("Then go back and tap Make.") }
                .listRowBackground(Gloss.card)
                let shown = family.values.filter { query.isEmpty || $0.place.localizedCaseInsensitiveContains(query) || $0.title.localizedCaseInsensitiveContains(query) }
                GlossSection {
                    ForEach(shown.prefix(Self.most)) { value in row(value, family) }
                } footer: { if shown.count > Self.most { Text("\(shown.count - Self.most) more. Search for the one you want.") } }
                .listRowBackground(Gloss.card)
            }
        }
        .glossList()
        .navigationTitle(model.rules?.families.first { $0.id == id }?.title ?? "")
        .navigationBarTitleDisplayMode(.inline)
        .glossSearch($query, "Find one")
        .autocorrectionDisabled()
        .sheet(item: $edited) { value in
            if let family = model.rules?.families.first(where: { $0.id == id }) {
                ValueSheet(value: value, place: value.place) { model.wanted.single[family.file, default: [:]][value.id] = $0 }
            }
        }
    }

    private func row(_ value: GameValue, _ family: GameRules.Family) -> some View {
        let new = model.wanted.new(value, in: family), isOwn = model.wanted.single[family.file]?[value.id] != nil
        return HStack(spacing: 8) {
            Button { edited = value } label: {
                HStack {
                    Text(value.place.isEmpty ? value.title : value.place).foregroundStyle(Gloss.ink)
                    Spacer(minLength: 8)
                    if let new {
                        Text(value.value.shown).strikethrough().font(.old(15)).foregroundStyle(Gloss.inkSoft)
                        Text(new.shown).fontWeight(.semibold).foregroundStyle(Gloss.ok)
                    } else { Text(value.value.shown).foregroundStyle(Gloss.link) }
                }
                .monospacedDigit()
                .contentShape(.rect)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("tweak-value-\(value.place.isEmpty ? value.title : value.place)")
            if isOwn {
                Button("Put back", systemImage: "arrow.uturn.backward") {
                    model.wanted.single[family.file]?[value.id] = nil
                    if model.wanted.single[family.file]?.isEmpty == true { model.wanted.single[family.file] = nil }
                }
                .labelStyle(.iconOnly)
                .buttonStyle(.borderless)
            }
        }
    }
}
