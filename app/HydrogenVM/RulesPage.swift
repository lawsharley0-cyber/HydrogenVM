import SwiftUI
import UniformTypeIdentifiers

// "My rules": lines of the game that the rule hunter found, and "When this, then that". Over the running game, and on its page
// in the library. PlayRules.swift has the thinking, PlayDirector.swift does it while the game runs.

struct RulesPage: View {
    let game: String
    /// nil: the game doesn't run.
    var director: PlayDirector?
    var close: (() -> Void)?
    @State private var book = PlayBook()
    @State private var edited: Edited?
    @State private var problem: String?

    private enum Edited: Identifiable {
        case rule(GameRule), clue(PlayDirector.Clue, String), happening(Happening, isNew: Bool)
        var id: String { switch self { case .rule(let rule): "rule\(rule.id)"; case .clue(let clue, _): "clue\(clue.id)"; case .happening(let one, _): one.id.uuidString } }
    }

    var body: some View {
        List {
            if let director { found(director) }
            rules
            happenings
        }
        .glossList()
        .navigationTitle("My rules")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar { if let close { ToolbarItem(placement: .cancellationAction) { Button("Done", action: close).barButton().accessibilityIdentifier("rules-close") } } }
        .onAppear { book = director?.book ?? PlayRuleStore().book(game) }
        .task { await director?.takeClues() }
        .sheet(item: $edited) { one in
            NavigationStack {
                switch one {
                case .rule(let rule): RuleEditor(rule: rule) { save($0) }
                case .clue(let clue, let name):
                    RuleEditor(rule: GameRule(id: 0, name: name, line: clue.line, way: clue.down >= clue.up ? .down : .up, does: clue.down >= clue.up ? .times(0.5) : .times(2))) { new in
                        var next = book
                        _ = next.add(new.line, name: new.name, way: new.way, does: new.does)
                        save(next)
                        director?.endHunt()
                    }
                case .happening(let happening, let isNew): HappeningEditor(game: game, rules: book.rules, happening: happening, isNew: isNew, mayRecord: director == nil) { save($0) }
                }
            }
        }
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(problem ?? "") }
    }

    private func save(_ new: PlayBook) {
        let gone = Set(book.rules.map(\.id)).subtracting(new.rules.map(\.id))
        book = new
        if let director {
            do { try director.change(new) } catch { problem = "It works now, but it couldn\u{2019}t be saved for the next time: \(error.localizedDescription)" }
            return
        }
        let store = PlayRuleStore()
        do {
            try store.save(new, game)
            if !gone.isEmpty {
                var worlds = store.worlds()
                for rule in gone { worlds.forget(game: game, rule: rule) }
                try store.save(worlds)
            }
        } catch { problem = error.localizedDescription }
    }
    private func save(_ rule: GameRule) {
        guard let at = book.rules.firstIndex(where: { $0.id == rule.id }) else { return }
        var new = book
        new.rules[at] = rule
        save(new)
    }
    private func save(_ one: Happening) {
        var new = book
        if let at = new.happenings.firstIndex(where: { $0.id == one.id }) { new.happenings[at] = one } else { new.happenings.append(one) }
        save(new)
    }

    // MARK: What the rule hunter found

    @ViewBuilder private func found(_ director: PlayDirector) -> some View {
        switch director.hunt {
        case .none: EmptyView()
        case .watching: GlossSection { ProgressView("Looking at what changed it\u{2026}") }.listRowBackground(Gloss.card)
        case .nothing(let name):
            GlossSection {
                Text("\(name) didn't change, or not by the game itself. Look for the number again, choose Change its rule, and let it change in the game before you come back.")
                Button("OK") { director.endHunt() }
            } header: { Text("Nothing found") }
            .listRowBackground(Gloss.card)
        case .found(let name, let clues):
            GlossSection {
                ForEach(clues) { clue in
                    if clue.fit == .yes {
                        Button { edited = .clue(clue, name) } label: { ClueRow(clue: clue) }.buttonStyle(.plain).accessibilityIdentifier("rules-clue-\(clue.id)")
                    } else { ClueRow(clue: clue) }
                }
                Button("Leave it as it is") { director.endHunt() }
            } header: { Text("What changes \(name)") } footer: {
                Text(clues.contains { $0.fit == .yes } ? "Tap the one that fits what happened, and say what it should do from now on. Enemies may share a line with you: then your rule is for them too."
                     : "The app found what changes it, but can\u{2019}t make a rule of that.")
            }
            .listRowBackground(Gloss.card)
        }
    }

    // MARK: Lists

    private var rules: some View {
        GlossSection {
            if book.rules.isEmpty { Text("None yet").foregroundStyle(Gloss.inkSoft) }
            ForEach(book.rules) { rule in
                Row(title: rule.text, detail: director?.strangers.contains(rule.id) == true ? "Another version of the game: hunt it again" : nil,
                    isOn: Binding { rule.isOn } set: { var new = rule; new.isOn = $0; save(new) }, id: "rule-\(rule.id)") { edited = .rule(rule) }
            }
            .onDelete { places in
                var new = book
                for id in places.map({ book.rules[$0].id }) { new.remove(rule: id) }
                save(new)
            }
        } header: { Text("Rules of the game") } footer: {
            Text("To get one: play, open Change a number, find the number (health, ammo, coins), and choose Change its rule. A rule fits one version of a game.")
        }
        .listRowBackground(Gloss.card)
    }

    private var happenings: some View {
        GlossSection {
            ForEach(book.happenings) { one in
                Row(title: one.text(book.rules), detail: nil, isOn: Binding { one.isOn } set: { var new = one; new.isOn = $0; save(new) }, id: "happening") { edited = .happening(one, isNew: false) }
            }
            .onDelete { places in
                var new = book
                new.happenings.remove(atOffsets: places)
                save(new)
            }
            Button("Add one", systemImage: "plus") {
                edited = .happening(Happening(when: book.rules.first.map { .less(rule: $0.id) } ?? .minutes(1), then: [.effect(.slow, seconds: 5)]), isNew: true)
            }
            .accessibilityIdentifier("rules-add-happening")
        } header: { Text("When this, then that") } footer: {
            Text("When my health drops below 20: slow motion, and my own scream. Moments that need a number work with the rules above.")
        }
        .listRowBackground(Gloss.card)
    }

    private struct Row: View {
        let title: String
        let detail: String?
        @Binding var isOn: Bool
        let id: String
        let open: () -> Void
        var body: some View {
            Toggle(isOn: $isOn) {
                Button(action: open) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(title).foregroundStyle(Gloss.ink)
                        if let detail { Text(detail).font(.old(13)).foregroundStyle(Gloss.inkSoft) }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading).contentShape(.rect)
                }
                .buttonStyle(.plain)
            }
            .accessibilityIdentifier("rules-\(id)")
        }
    }
}

private struct ClueRow: View {
    let clue: PlayDirector.Clue
    private var what: String {
        let times = { (count: Int) in count == 1 ? "once" : "\(count) times" }
        return [clue.down > 0 ? "Took away \(times(clue.down))" : nil, clue.up > 0 ? "\(clue.down > 0 ? "a" : "A")dded \(times(clue.up))" : nil].compactMap { $0 }.joined(separator: ", ")
    }
    private var why: String {
        let last = "The last time from \(GameRule.short(clue.before)) to \(GameRule.short(clue.after))"
        return switch clue.fit {
        case .ourOwn: "Done by iOS for the game, not by the game itself"
        case .several: last + ". It writes several numbers at once, so no rule fits"
        case .nowhere: last + ". It\u{2019}s in none of the game\u{2019}s files"
        case .everyone: last + ". It does everything in this game, so a rule would break it"
        default: last
        }
    }
    var body: some View {
        HStack {
            VStack(alignment: .leading, spacing: 2) {
                Text(what.isEmpty ? "Changed it" : what).foregroundStyle(Gloss.ink)
                Text(why).font(.old(13)).foregroundStyle(Gloss.inkSoft)
            }
            Spacer(minLength: 0)
            if clue.fit == .yes { Image(systemName: "chevron.right").foregroundStyle(Gloss.inkSoft).accessibilityHidden(true) }
        }
        .contentShape(.rect)
    }
}

// MARK: One rule

private struct RuleEditor: View {
    @State var rule: GameRule
    let save: (GameRule) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var amount = ""

    private static let names = ["Health", "Damage", "Ammo", "Coins", "Time", "Speed", "Energy"]

    var body: some View {
        List {
            GlossSection("Name") {
                TextField("Name", text: $rule.name).accessibilityIdentifier("rule-name")
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack { ForEach(Self.names, id: \.self) { name in Button(name) { rule.name = name }.buttonStyle(.bordered) } }
                }
            }
            .listRowBackground(Gloss.card)
            GlossSection("Each time the game changes it") {
                Picker("Which way", selection: $rule.way) {
                    Text("Down").tag(GameRule.Way.down)
                    Text("Up").tag(GameRule.Way.up)
                    Text("Both").tag(GameRule.Way.both)
                }
                .pickerStyle(.segmented)
                choice("As the game wants", .nothing)
                ForEach(GameRule.factors, id: \.self) { much in
                    choice(much == 0 ? "Not at all" : much == 0.5 ? "Half as much" : "\(GameRule.short(much)) times as much", .times(much))
                }
                HStack {
                    choice("Always by", .exactly(Double(amount.replacingOccurrences(of: ",", with: ".")) ?? 1))
                    TextField("1", text: $amount).keyboardType(.decimalPad).multilineTextAlignment(.trailing).frame(width: 90)
                        .onChange(of: amount) { _, typed in
                            if let much = Double(typed.replacingOccurrences(of: ",", with: ".")), much.isFinite, much >= 0 { rule.does = .exactly(much) }
                        }
                        .accessibilityLabel("By how much")
                }
            }
            .listRowBackground(Gloss.card)
        }
        .glossList()
        .navigationTitle(rule.name.isEmpty ? "Rule" : rule.name)
        .navigationBarTitleDisplayMode(.inline)
        .onAppear { if case .exactly(let much) = rule.does { amount = GameRule.short(much) } }
        .toolbar {
            ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() }.barButton() }
            ToolbarItem(placement: .confirmationAction) {
                Button("Use it") {
                    rule.name = String(rule.name.trimmingCharacters(in: .whitespacesAndNewlines).prefix(24))
                    if rule.name.isEmpty { rule.name = "Number" }
                    save(rule)
                    dismiss()
                }
                .barButton(.done).accessibilityIdentifier("rule-save")
            }
        }
    }

    private func choice(_ title: String, _ does: GameRule.Does) -> some View {
        Button { rule.does = does } label: {
            HStack {
                Text(title).foregroundStyle(Gloss.ink)
                Spacer()
                if rule.does == does { Image(systemName: "checkmark").fontWeight(.bold).foregroundStyle(Gloss.link) }
            }
            .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(rule.does == does ? .isSelected : [])
    }
}

// MARK: When this, then that

/// "When": the same for the player's own rules and for worlds that connect.
struct MomentFields: View {
    let rules: [GameRule]
    @Binding var moment: PlayMoment
    @State private var value = ""

    private enum Kind: String, CaseIterable { case less, more, below, reaches, trophy, minutes }
    private var kind: Kind {
        switch moment { case .less: .less; case .more: .more; case .below: .below; case .reaches: .reaches; case .trophy: .trophy; case .minutes: .minutes }
    }
    private func title(_ kind: Kind) -> String {
        switch kind {
        case .less: "A number goes down"
        case .more: "A number goes up"
        case .below: "A number drops below"
        case .reaches: "A number reaches"
        case .trophy: "I earn a trophy"
        case .minutes: "Minutes have passed"
        }
    }
    private var typed: Double { Double(value.replacingOccurrences(of: ",", with: ".")).flatMap { $0.isFinite ? $0 : nil } ?? 0 }
    private func set(_ kind: Kind, rule: Int?) {
        let rule = rule ?? moment.rule ?? rules.first?.id ?? 0
        moment = switch kind {
        case .less: .less(rule: rule)
        case .more: .more(rule: rule)
        case .below: .below(rule: rule, typed)
        case .reaches: .reaches(rule: rule, typed)
        case .trophy: .trophy
        case .minutes: .minutes(Int(max(1, min(typed, 600))))
        }
    }

    var body: some View {
        GlossChoiceRow(title: "What happens", shown: title(kind), choice: Binding { kind } set: { set($0, rule: nil) }) {
            ForEach(Kind.allCases.filter { !rules.isEmpty || $0 == .trophy || $0 == .minutes }, id: \.self) { Text(title($0)).tag($0) }
        }
        .accessibilityIdentifier("moment-kind")
        if let rule = moment.rule {
            NumberChoice(rules: rules, rule: Binding { rule } set: { set(kind, rule: $0) })
        }
        if [.below, .reaches, .minutes].contains(kind) {
            HStack {
                Text(kind == .minutes ? "How many" : "Which value")
                TextField("1", text: $value).keyboardType(.decimalPad).multilineTextAlignment(.trailing)
                    .onChange(of: value) { set(kind, rule: nil) }
                    .accessibilityIdentifier("moment-value")
            }
            .onAppear {
                switch moment { case .below(_, let much), .reaches(_, let much): value = GameRule.short(much); case .minutes(let count): value = String(count); default: break }
            }
        }
    }
}

/// Which effect, and for how long.
struct EffectFields: View {
    @Binding var effect: PlayEffect
    @Binding var seconds: Int
    var body: some View {
        GlossChoiceRow(title: "Effect", shown: effect.title, symbol: effect.symbol, choice: $effect) { ForEach(PlayEffect.allCases) { Label($0.title, systemImage: $0.symbol).tag($0) } }
        GlossChoiceRow(title: "For", shown: "\(seconds) seconds", choice: $seconds) { ForEach(PlayDeed.seconds, id: \.self) { Text("\($0) seconds").tag($0) } }
    }
}

/// Which of the numbers that the player has rules for.
struct NumberChoice: View {
    let rules: [GameRule]
    @Binding var rule: Int
    var body: some View {
        GlossChoiceRow(title: "Which number", shown: rules.first { $0.id == rule }?.name ?? "Choose", choice: $rule) { ForEach(rules) { Text($0.name).tag($0.id) } }
    }
}

private struct HappeningEditor: View {
    let game: String
    let rules: [GameRule]
    @State var happening: Happening
    let isNew: Bool
    /// Not while the game runs: it would have to be silent.
    let mayRecord: Bool
    let save: (Happening) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var recorder = SoundRecorder()
    @State private var picksSound = false
    @State private var problem: String?

    var body: some View {
        List {
            GlossSection("When") { MomentFields(rules: rules, moment: $happening.when) }.listRowBackground(Gloss.card)
            ForEach(happening.then.indices, id: \.self) { index in
                GlossSection(index == 0 ? "Then" : "And") {
                    fields(index)
                    if happening.then.count > 1 { Button("Take it out", role: .destructive) { happening.then.remove(at: index) } }
                }
                .listRowBackground(Gloss.card)
            }
            if happening.then.count < 4 { more }
        }
        .glossList()
        .navigationTitle("When this, then that")
        .navigationBarTitleDisplayMode(.inline)
        .fileImporter(isPresented: $picksSound, allowedContentTypes: [.audio]) { answer in if case .success(let url) = answer { take(url) } }
        .onChange(of: recorder.finished) { _, file in if let file { take(file) } }
        .onDisappear { recorder.cancel() }
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) { Button("OK", role: .cancel) {} } message: { Text(problem ?? "") }
        .toolbar {
            ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() }.barButton() }
            ToolbarItem(placement: .confirmationAction) {
                Button("Use it") { save(happening); dismiss() }.barButton(.done).disabled(happening.then.isEmpty || recorder.isRecording).accessibilityIdentifier("happening-save")
            }
        }
    }

    @ViewBuilder private func fields(_ index: Int) -> some View {
        // The list may have become shorter under a view that is on its way out.
        if happening.then.indices.contains(index) {
            switch happening.then[index] {
            case .effect(let effect, let seconds):
                EffectFields(effect: Binding { effect } set: { put(.effect($0, seconds: seconds), index) }, seconds: Binding { seconds } set: { put(.effect(effect, seconds: $0), index) })
            case .buzz: Text("The phone shakes")
            case .say(let text): TextField("What it says", text: Binding { text } set: { put(.say(String($0.prefix(60))), index) }).accessibilityIdentifier("deed-say")
            case .sound: Label("Your own sound", systemImage: "waveform")
            case .give(let rule, let much):
                NumberChoice(rules: rules, rule: Binding { rule } set: { put(.give(rule: $0, much), index) })
                AmountField(amount: Binding { much } set: { put(.give(rule: rule, $0), index) })
            }
        }
    }
    private func put(_ deed: PlayDeed, _ index: Int) { if happening.then.indices.contains(index) { happening.then[index] = deed } }

    private var more: some View {
        GlossSection {
            Button("An effect", systemImage: "sparkles") { happening.then.append(.effect(.shaking, seconds: 3)) }
            Button("Words on the screen", systemImage: "quote.bubble") { happening.then.append(.say("Oh no!")) }
            Button("Shake the phone", systemImage: "iphone.radiowaves.left.and.right") { happening.then.append(.buzz) }
            if let rule = rules.first { Button("Give me more of a number", systemImage: "gift") { happening.then.append(.give(rule: rule.id, 10)) } }
            Button("A sound from Files\u{2026}", systemImage: "folder") { picksSound = true }
            if mayRecord {
                if recorder.isRecording { Button("Stop, \(Int(recorder.seconds)) s", systemImage: "stop.circle.fill", role: .destructive) { recorder.stop() } }
                else { Button("Record my own sound", systemImage: "mic") { Task { await recorder.start() } } }
                if recorder.isDenied { Text("Allow the microphone for HydrogenVM in Settings first.").font(.old(13)) }
            }
        } header: { Text("Add") } footer: { if !mayRecord { Text("You can record your own sound on the game\u{2019}s page, under My rules.") } }
        .listRowBackground(Gloss.card)
    }

    private func take(_ file: URL) {
        let isOurs = file.startAccessingSecurityScopedResource()
        defer { if isOurs { file.stopAccessingSecurityScopedResource() } }
        let folder = PlayRuleStore().sounds(game), name = UUID().uuidString + "." + (file.pathExtension.isEmpty ? "wav" : file.pathExtension)
        do {
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            try FileManager.default.copyItem(at: file, to: folder.appending(path: name))
            happening.then.append(.sound(name))
        } catch { problem = error.localizedDescription }
    }
}

/// How much, also less than nothing.
struct AmountField: View {
    @Binding var amount: Double
    @State private var text = ""
    var body: some View {
        HStack {
            Text("How much")
            TextField("10", text: $text).keyboardType(.numbersAndPunctuation).multilineTextAlignment(.trailing)
                .onChange(of: text) { _, typed in if let much = Double(typed.replacingOccurrences(of: ",", with: ".")), much.isFinite, abs(much) < 1e12 { amount = much } }
                .accessibilityIdentifier("amount")
        }
        .onAppear { text = GameRule.short(amount) }
    }
}
