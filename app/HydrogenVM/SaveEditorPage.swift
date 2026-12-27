import SwiftUI

// "Save editor": what is in a game's save, by name, to change it with a tap. SaveValues.swift reads and changes the files,
// and SaveFileStore.swift writes them, with the earlier versions kept.

/// A game that is slow to end can write its own save over a change: the player is told once, and decides.
@MainActor
@Observable
final class ChangeGate {
    fileprivate(set) var waiting: (@MainActor () -> Void)?
    @ObservationIgnored private var isKnown = false

    func pass(_ work: @escaping @MainActor () -> Void) {
        if !isKnown, HVMEngine.liveGuestArenaCount() > 0 { waiting = work } else { work() }
    }
    fileprivate func open() {
        isKnown = true
        waiting?()
        waiting = nil
    }
}
/// `isActive`: only the page on top can ask.
private struct GateQuestion: ViewModifier {
    let gate: ChangeGate
    let isActive: Bool
    func body(content: Content) -> some View {
        content.alert("A game is still closing", isPresented: Binding(get: { gate.waiting != nil && isActive }, set: { if !$0 { gate.waiting = nil } })) {
            Button("Change it anyway") { gate.open() }
            Button("Cancel", role: .cancel) { gate.waiting = nil }
        } message: { Text("It is still in memory and can write its own save over this change. Wait a moment, and it lasts.") }
    }
}

/// What the save editor shows, and the work behind it.
@MainActor
@Observable
final class SaveEditorModel {
    struct Problem { let title: String; let text: String }

    let app: InstalledApp
    let gate = ChangeGate()
    /// The one that is shown. A game with mods has a save of its own for them.
    private(set) var save: GameSave
    private(set) var modded: GameSave?
    /// nil: still reading.
    private(set) var values: SaveValues?
    /// What was changed on this page, and what it was before, by file and value.
    private(set) var before: [String: ValueFile.Value] = [:]
    private(set) var isBusy = false
    private(set) var hunt: SaveHunt?
    /// How many places were right each time. nil: only one number was given yet.
    private(set) var places: Int?
    var problem: Problem?
    /// The save as it was is among the backups.
    private(set) var backedUp = false
    @ObservationIgnored private var reads = 0

    init(app: InstalledApp) {
        self.app = app
        // What the game goes on with when it starts now.
        save = app.modStore.launch?.save ?? app.save
        modded = app.modStore.moddedSave
    }

    /// The normal save and the one with mods, if there are both.
    var saves: [(name: String, save: GameSave)] { [("Normal", app.save)] + (modded.map { [("With mods", $0)] } ?? []) }

    func choose(_ other: GameSave) {
        guard other != save, !isBusy else { return }
        save = other
        (values, before, backedUp, hunt, places) = (nil, [:], false, nil, nil)
        Task { await load() }
    }

    func load() async {
        reads += 1
        let turn = reads, home = save.home, huntFile = huntFile, store = app.modStore
        let (new, kept, places, modded) = await Task.detached(priority: .userInitiated) {
            let kept = SaveHunt.kept(in: huntFile, home: home)
            return (SaveValues.read(home: home), kept, kept?.found(home: home)?.count, store.moddedSave)
        }.value
        guard turn == reads else { return }
        (values, hunt, self.places, self.modded) = (new, kept, places, modded)
    }

    func set(_ one: SaveValues.Found, to new: ValueFile.Value) {
        guard !isBusy, new != one.value.value else { return }
        let id = one.value.id, url = one.file.url, type = url.pathExtension, key = one.id, home = save.home
        write { backUp in
            guard let path = FolderWalk.path(of: url, below: home), let old = FileSwap.read(path, below: home, most: SaveValues.largest) else { throw SaveValues.Failure.gone }
            let changed = try SaveValues.changed(old, type: type, id: id, to: new)
            try backUp()
            try SaveFileStore.save([.init(home: home, path: path, old: old, new: changed.data)])
            return changed
        } then: { [self] changed in
            let first = before[key] ?? changed.was
            before[key] = first == new ? nil : first
            // With another name, everything that belongs to it is found under that.
            let keys = Dictionary(uniqueKeysWithValues: changed.renamed.map { (SaveValues.Found.id(url, $0.key), SaveValues.Found.id(url, $0.value)) })
            if !keys.isEmpty { before = Dictionary(before.map { (keys[$0.key] ?? $0.key, $0.value) }) { one, _ in one } }
        }
    }

    /// `work` gets what makes a backup of the save as it was, before the first change on this page.
    private func write<Made: Sendable>(_ work: @escaping @Sendable (_ backUp: () throws -> Void) throws -> Made, then done: @escaping @MainActor (Made) -> Void) {
        guard !isBusy else { return }
        isBusy = true
        let save = save, isFirst = !backedUp
        SaveSnapshotStore.inTurn({ () -> (made: Made?, failure: String, backedUp: Bool) in
            var isKept = false
            do {
                let made = try work {
                    guard isFirst else { return }
                    try SaveBackup.create(of: save, label: "Before editing")
                    isKept = true
                }
                return (made, "", isKept)
            } catch { return (nil, error.localizedDescription, isKept) }
        }, then: { [self] answer in
            isBusy = false
            if answer.backedUp { backedUp = true }
            if let made = answer.made { done(made) } else { problem = Problem(title: "That didn't work", text: answer.failure) }
            LibraryStore.shared.savesChanged += 1
            BackupFolder.shared.run()
            Task { await load() }
        })
    }

    // MARK: A number in files that only the game can read

    /// Kept while the player plays, for each save.
    private var huntFile: URL {
        let name = app.recentsID(save).map { $0.isLetter || $0.isNumber || ".-_+".contains($0) ? String($0) : "_" }.joined()
        return app.keptDir.appending(path: "Number searches/\(name).json", directoryHint: .notDirectory)
    }
    private func show(_ new: SaveHunt?) { (hunt, places) = (new, new?.found(home: save.home)?.count) }
    private func keep(_ new: SaveHunt?) {
        show(new)
        let file = huntFile
        guard let new else { try? FileManager.default.removeItem(at: file); return }
        do { try new.keep(in: file) } catch {
            problem = Problem(title: "The app can't remember this number", text: "Leave this page open, or you have to start over with the search. \(error.localizedDescription)")
        }
    }
    func forgetHunt() { keep(nil) }

    func look(for number: Int) {
        guard !isBusy, let values else { return }
        isBusy = true
        let home = save.home, unread = values.unread, last = hunt
        Task {
            let found = await Task.detached(priority: .userInitiated) { Result { try last.map { try $0.narrowed(number, home: home) } ?? SaveHunt.start(number, in: unread, home: home) } }.value
            isBusy = false
            switch found {
            case .success(let new): keep(new)
            case .failure(let error): problem = Problem(title: "Not found", text: error.localizedDescription)
            }
        }
    }
    func change(foundTo number: Int) {
        guard let hunt else { return }
        let home = save.home, record = huntFile
        write { backUp in
            try hunt.change(to: number, home: home, record: record, backUp: backUp) { try SaveFileStore.save($0) }
        } then: { [self] new in   // the search goes on from here
            show(new)
            try? new.keep(in: record)   // it knows both numbers already
        }
    }
}

struct SaveEditorPage: View {
    @State private var model: SaveEditorModel
    @State private var query = ""
    @State private var showsAll = false
    @State private var edited: SaveValues.Found?
    @State private var isHunting = false

    init(app: InstalledApp) { _model = State(initialValue: SaveEditorModel(app: app)) }

    var body: some View {
        List {
            if model.saves.count > 1 { which }
            if let values = model.values {
                if values.files.isEmpty && values.unread.isEmpty { nothing }
                else if query.isEmpty {
                    likely(values)
                    files(values)
                    if !values.unread.isEmpty { hidden(values) }
                    safety
                } else { results(values) }
            } else {
                GlossSection { HStack(spacing: 12) { ProgressView(); Text("Reading the save…").font(.old(15)).foregroundStyle(Gloss.inkSoft) } }.listRowBackground(Gloss.card)
            }
        }
        .glossList()
        .navigationTitle("Save editor")
        .navigationBarTitleDisplayMode(.inline)
        .glossSearch($query, "A name, or the number you see in the game")
        .autocorrectionDisabled()
        .navigationDestination(for: URL.self) { url in SaveFileValues(model: model, url: url) { edited = $0 } }
        .task(id: LibraryStore.shared.savesChanged) { if !model.isBusy { await model.load() } }
        .sheet(item: $edited) { one in ValueSheet(value: one.value, place: one.place) { new in model.gate.pass { model.set(one, to: new) } } }
        .sheet(isPresented: $isHunting) { SaveHuntSheet(model: model) }
        .modifier(GateQuestion(gate: model.gate, isActive: !isHunting))
        .alert(model.problem?.title ?? "", isPresented: Binding(get: { model.problem != nil && !isHunting }, set: { if !$0 { model.problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(model.problem?.text ?? "") }
    }

    private var which: some View {
        GlossSection {
            Picker("Save", selection: Binding(get: { model.save }, set: { model.choose($0) })) {
                ForEach(model.saves, id: \.save) { Text($0.name).tag($0.save) }
            }
            .pickerStyle(.segmented)
            .accessibilityIdentifier("save-which")
        } footer: { Text("With mods on, the game has a save of its own.") }
        .listRowBackground(Gloss.card)
    }

    private var nothing: some View {
        GlossSection {
            Text("No save yet. Play \(model.app.title) once, close it, and what it saved shows up here.").font(.old(15)).foregroundStyle(Gloss.inkSoft)
        }
        .listRowBackground(Gloss.card)
    }

    private static let few = 8
    @ViewBuilder private func likely(_ values: SaveValues) -> some View {
        let all = values.likely
        if !all.isEmpty {
            GlossSection {
                ForEach(all.prefix(showsAll ? 200 : Self.few)) { row($0) }
                if all.count > Self.few, !showsAll { Button("Show all \(min(all.count, 200))") { withAnimation { showsAll = true } } }
            } header: { Text("Most likely") } footer: { Text("Tap a number to change it.") }
            .listRowBackground(Gloss.card)
        }
    }

    @ViewBuilder private func files(_ values: SaveValues) -> some View {
        if !values.files.isEmpty {
            GlossSection("Everything in the save") {
                ForEach(values.files) { file in
                    NavigationLink(value: file.url) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(file.shownName).foregroundStyle(Gloss.ink)
                            let count = file.values.count { !$0.isNoise }
                            Text("\(count) value\(count == 1 ? "" : "s")").font(.old(13)).foregroundStyle(Gloss.inkSoft)
                        }
                    }
                    .accessibilityIdentifier("save-file-\(file.name)")
                }
            }
            .listRowBackground(Gloss.card)
        }
    }

    private func hidden(_ values: SaveValues) -> some View {
        GlossSection {
            Button { isHunting = true } label: {
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("Find it by its number").foregroundStyle(Gloss.ink)
                        Text(model.hunt.map { "Looking for what was \($0.numbers.map { $0.formatted() }.joined(separator: ", then "))" } ?? "Tell the app a number that the game shows").font(.old(13)).foregroundStyle(Gloss.inkSoft)
                    }
                    Spacer()
                    Image(systemName: "magnifyingglass").foregroundStyle(Gloss.link)
                }
                .contentShape(.rect)
            }
            .buttonStyle(.plain)
            .accessibilityIdentifier("save-hunt")
        } header: { Text("In the game's own language") } footer: {
            Text("\(values.unread.count) file\(values.unread.count == 1 ? " has" : "s have") no names in \(values.unread.count == 1 ? "it" : "them") that the app could read.")
        }
        .listRowBackground(Gloss.card)
    }

    private var safety: some View {
        GlossSection {} footer: {
            Text(model.backedUp ? "Your save as it was is under Files & Saves, as the backup \u{201C}Before editing\u{201D}."
                                : "Before the first change, the app makes a backup of the whole save. What says whether something was bought isn't shown here.")
                .accessibilityIdentifier("save-safety")
        }
    }

    @ViewBuilder private func results(_ values: SaveValues) -> some View {
        let words = query.trimmingCharacters(in: .whitespaces), plain = words.filter(\.isNumber)
        let found = values.all { $0.fits(words, digits: plain) }
        if found.isEmpty { ContentUnavailableView.search(text: query).listRowBackground(Color.clear) } else {
            GlossSection("\(found.count) found") { ForEach(found.prefix(200)) { row($0) } }.listRowBackground(Gloss.card)
        }
    }

    private func row(_ one: SaveValues.Found) -> some View {
        ValueRow(value: one.value, place: one.place, before: model.before[one.id], edit: { edited = one }, set: { new in model.gate.pass { model.set(one, to: new) } })
            .disabled(model.isBusy)
    }
}

extension SaveValues.File {
    /// Most games keep their preferences under their own long name.
    var shownName: String { folder.hasPrefix("Library/Preferences") || folder.contains("shared_prefs") ? "Preferences" : name }
}
private extension SaveValues.Found {
    /// "Weapons, Sword · slot1.json"
    var place: String { [value.place, file.shownName].filter { !$0.isEmpty }.joined(separator: " · ") }
}
private extension GameValue {
    func fits(_ words: String, digits: String) -> Bool {
        title.localizedCaseInsensitiveContains(words) || place.localizedCaseInsensitiveContains(words) || value.shown.localizedCaseInsensitiveContains(words)
            || (!digits.isEmpty && digits.count == words.filter { !$0.isWhitespace && $0 != "," }.count && value.text == digits)
    }
}

/// All values of one file, by what they are in.
private struct SaveFileValues: View {
    let model: SaveEditorModel
    let url: URL
    let edit: (SaveValues.Found) -> Void
    @State private var query = ""
    @State private var showsNoise = false

    private static let most = 400

    var body: some View {
        List {
            if let file = model.values?.files.first(where: { $0.url == url }) {
                let shown = file.values.filter { (showsNoise || !$0.isNoise) && (query.isEmpty || $0.title.localizedCaseInsensitiveContains(query) || $0.place.localizedCaseInsensitiveContains(query) || $0.value.shown.localizedCaseInsensitiveContains(query)) }
                let places = groups(shown.prefix(Self.most))
                ForEach(places.indices, id: \.self) { index in
                    GlossSection(places[index].place) {
                        ForEach(places[index].values) { value in
                            let one = SaveValues.Found(file: file, value: value)
                            ValueRow(value: value, place: "", before: model.before[one.id], edit: { edit(one) }, set: { new in model.gate.pass { model.set(one, to: new) } }).disabled(model.isBusy)
                        }
                    }
                    .listRowBackground(Gloss.card)
                }
                if shown.count > Self.most { GlossSection {} footer: { Text("\(shown.count - Self.most) more. Search for the one you want.") } }
                if file.values.contains(where: \.isNoise) {
                    GlossSection { Toggle("Show technical values too", isOn: $showsNoise) }.listRowBackground(Gloss.card)
                }
            } else {
                Text("The game has removed this file since.").font(.old(15)).foregroundStyle(Gloss.inkSoft).listRowBackground(Gloss.card)
            }
        }
        .glossList()
        .navigationTitle(model.values?.files.first { $0.url == url }?.shownName ?? url.lastPathComponent)
        .navigationBarTitleDisplayMode(.inline)
        .glossSearch($query, "Find a value")
        .autocorrectionDisabled()
    }

    private func groups(_ values: ArraySlice<GameValue>) -> [(place: String, values: [GameValue])] {
        var all: [(place: String, values: [GameValue])] = []
        for value in values {
            if all.last?.place == value.place { all[all.count - 1].values.append(value) } else { all.append((value.place, [value])) }
        }
        return all
    }
}

/// "Coins        1,250": a switch, or a button that asks for something else.
struct ValueRow: View {
    let value: GameValue
    let place: String
    /// What it was before it was changed here.
    let before: ValueFile.Value?
    let edit: () -> Void
    let set: (ValueFile.Value) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            if case .flag(let isOn) = value.value {
                Toggle(isOn: Binding(get: { isOn }, set: { set(.flag($0)) })) { name }
            } else {
                Button(action: edit) {
                    HStack(spacing: 12) {
                        name
                        Spacer(minLength: 8)
                        Text(value.value.shown).foregroundStyle(before == nil ? Gloss.link : Gloss.ok).fontWeight(.semibold).monospacedDigit().lineLimit(1)
                    }
                    .contentShape(.rect)
                }
                .buttonStyle(.plain)
            }
            if let before {
                HStack {
                    Text("Was \(before.shown)").font(.old(13)).foregroundStyle(Gloss.inkSoft).lineLimit(1)
                    Spacer()
                    Button("Put back") { set(before) }.font(.old(13, .semibold)).buttonStyle(.borderless).accessibilityIdentifier("value-undo-\(value.title)")
                }
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("value-\(value.title)")
    }

    private var name: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(value.title).foregroundStyle(Gloss.ink)
            if !place.isEmpty { Text(place).font(.old(13)).foregroundStyle(Gloss.inkSoft).lineLimit(1) }
        }
    }
}

/// Another number, or other words, for one value.
struct ValueSheet: View {
    let value: GameValue
    let place: String
    let done: (ValueFile.Value) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var text: String
    @FocusState private var isTyping: Bool

    init(value: GameValue, place: String, done: @escaping (ValueFile.Value) -> Void) {
        (self.value, self.place, self.done) = (value, place, done)
        _text = State(initialValue: value.value.text)
    }

    private var new: ValueFile.Value? { value.value.typed(text) }
    /// Twice as much, ten times, and what games mostly allow.
    private var ideas: [(name: String, value: ValueFile.Value)] {
        guard let now = value.value.number else { return [] }
        var all: [(String, Double)] = now > 0 ? [("×2", now * 2), ("×10", now * 10)] : []
        all += [999, 9999, 999_999].filter { $0 > now }.map { ($0.formatted(.number.locale(Locale(identifier: "en_US"))), $0) }
        return all.compactMap { name, number in
            guard number < Double(Int32.max) else { return nil }
            if case .whole = value.value { return (name, .whole(Int64(number.rounded()))) }
            return (name, .broken(number))
        }
    }

    var body: some View {
        NavigationStack {
            List {
                GlossSection {
                    TextField(value.title, text: $text)
                        .font(value.value.isWords ? .body : .title2.weight(.semibold))
                        .keyboardType(keyboard)
                        .autocorrectionDisabled()
                        .textInputAutocapitalization(.never)
                        .focused($isTyping)
                        .submitLabel(.done)
                        .onSubmit(use)
                        .accessibilityIdentifier("value-field")
                    if !ideas.isEmpty {
                        ScrollView(.horizontal) {
                            HStack(spacing: 8) {
                                ForEach(ideas, id: \.name) { idea in
                                    Button(idea.name) { text = idea.value.text }.glassChip(isOn: true).accessibilityIdentifier("value-idea-\(idea.name)")
                                }
                            }
                        }
                        .scrollIndicators(.hidden)
                    }
                } header: { Text(place) } footer: {
                    Text(new == nil ? (value.value.isWholeNumber ? "Type a whole number." : "Type a number.") : "It is \(value.value.shown) now. Very large numbers can confuse a game.")
                }
                .listRowBackground(Gloss.card)
            }
            .glossList()
            .navigationTitle(value.title)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() }.barButton() }
                ToolbarItem(placement: .confirmationAction) { Button("Change", action: use).barButton(.done).disabled(new == nil || new == value.value).accessibilityIdentifier("value-change") }
            }
        }
        .presentationDetents([.medium, .large])
        .onAppear { isTyping = true }
    }

    private var keyboard: UIKeyboardType {
        // The number pads have no minus.
        if value.value.isWords || (value.value.number ?? 0) < 0 { return .default }
        return value.value.isWholeNumber ? .numberPad : .decimalPad
    }
    private func use() {
        guard let new, new != value.value else { return }
        dismiss()
        done(new)
    }
}
private extension ValueFile.Value {
    var isWholeNumber: Bool { if case .whole = self { true } else { false } }
}

/// The player says what the game shows, plays, and says it again, until the app knows where the number is.
private struct SaveHuntSheet: View {
    let model: SaveEditorModel
    @Environment(\.dismiss) private var dismiss
    @State private var text = ""
    @State private var wanted = ""
    @FocusState private var isTyping: Bool

    private var number: Int? { Int(text.filter(\.isNumber)) }
    private var goal: Int? { Int(wanted.filter(\.isNumber)) }
    private var places: Int? { model.places }
    private func stillFit(_ hunt: SaveHunt) -> String {
        if let places { return "\(places) places still fit." }
        return "Many places have \(hunt.numbers[0].formatted())."
    }
    /// So few that they are most likely all the same number.
    private var isFound: Bool { places.map { $0 <= 6 } ?? false }

    var body: some View {
        NavigationStack {
            List {
                if isFound, let places { found(places) }
                ask
                if model.hunt != nil {
                    GlossSection { Button("Start over", role: .destructive) { model.forgetHunt(); text = "" }.accessibilityIdentifier("hunt-over") }.listRowBackground(Gloss.card)
                }
            }
            .glossList()
            .navigationTitle("Find it by its number")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Done") { dismiss() }.barButton() } }
            .disabled(model.isBusy)
        }
        .modifier(GateQuestion(gate: model.gate, isActive: true))
        .alert(model.problem?.title ?? "", isPresented: Binding(get: { model.problem != nil }, set: { if !$0 { model.problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(model.problem?.text ?? "") }
    }

    private func found(_ places: Int) -> some View {
        GlossSection {
            TextField("New number", text: $wanted).keyboardType(.numberPad).font(.old(22, .semibold)).accessibilityIdentifier("hunt-wanted")
            Button("Change it") {
                guard let goal else { return }
                model.gate.pass { model.change(foundTo: goal) }
                wanted = ""
            }
            .fontWeight(.semibold)
            .disabled(goal == nil || goal == model.hunt?.numbers.last)
            .accessibilityIdentifier("hunt-change")
        } header: { Text("Found") } footer: {
            Text("\(places == 1 ? "One place in the save has" : "\(places) places in the save have") had the right number every time. It is \(model.hunt?.numbers.last?.formatted() ?? "") now. If the game starts over or doesn't like the change, go back to the backup \u{201C}Before editing\u{201D} under Files & Saves.")
        }
        .listRowBackground(Gloss.card)
    }

    private var ask: some View {
        GlossSection {
            TextField("Number", text: $text).keyboardType(.numberPad).font(.old(22, .semibold)).focused($isTyping).accessibilityIdentifier("hunt-number")
            Button(model.hunt == nil ? "Look for it" : "Look again") {
                guard let number else { return }
                isTyping = false
                text = ""
                model.look(for: number)
            }
            .fontWeight(.semibold)
            .disabled(number == nil)
            .accessibilityIdentifier("hunt-look")
        } header: {
            Text(model.hunt == nil ? "Step 1: what does the game show?" : "Step 2: play until it has changed")
        } footer: {
            if let hunt = model.hunt {
                Text("\(stillFit(hunt)) Play until the number is another one, close the game, and come back to this page. Then type what it showed last.")
            } else {
                Text("Your coins, for example. Close the game first, so that it saves. 100 or more works best.")
            }
        }
        .listRowBackground(Gloss.card)
    }
}
