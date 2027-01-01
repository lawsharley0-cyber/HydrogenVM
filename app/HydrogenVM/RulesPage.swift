import SwiftUI

/// Find a visible value, observe the next change, then choose how to adjust it.
struct LiveTweaksPage: View {
    let model: RunModel
    let director: PlayDirector
    let numbers: NumberHunter
    let capture: (NumberSpot?) -> Void
    let close: () -> Void
    @State private var selecting = false
    @State private var focus: NumberSpot?
    @State private var typedCounter = ""
    @State private var markingCounter = false
    @State private var checkingCounter = false
    @State private var cropped: NumberSpot?
    @State private var inspecting = false
    @State private var tooltip: [(String, [NumberSpot])] = []
    @State private var itemName = ""
    @State private var itemDelta: Double?
    @State private var showItems = false
    @State private var book = PlayBook()
    @State private var edited: Edited?
    @State private var problem: String?

    private enum Edited: Identifiable {
        case rule(GameRule), clue(PlayDirector.Clue, String)
        var id: String { switch self { case .rule(let rule): "rule\(rule.id)"; case .clue(let clue, _): "clue\(clue.id)" } }
    }

    var body: some View {
        List {
            // On return from a touch, show its result before saved rules or
            // setup controls, even with large text and an existing play book.
            if case .none = director.hunt, model.guidedValue == nil,
               model.canTrace, numbers.hunt.step == .ask, model.tracedSpot != nil {
                actionPanel
            }
            // Keep the result within reach as the editor closes. The capture
            // and bridge controls can fill several screens on their own.
            if !book.rules.isEmpty { rules }
            Section {
                Button("Inspect an item", systemImage: "scope") {
                    tooltip = []
                    itemDelta = nil
                    if numbers.picture != nil { inspecting = true }
                    else { itemName = ""; showItems = true }
                }
            } footer: {
                Text("Select the item’s name or tooltip, then confirm the match. Only properties found in game files can be edited. Restart the game to load changes.")
            }
            if !tooltip.isEmpty { observedItem }
            if model.canTrace { guided } else { Text("Turn off internet access for this game and relaunch it to trace behaviors.") }
            found(director)
            if case .none = director.hunt, model.guidedValue == nil {
                if model.canTrace && numbers.hunt.step == .ask && model.tracedSpot == nil { actionPanel }
                capturePanel
            }
            BridgeControls(bridge: director.bridge, currentID: model.app.info.bundleIdentifier, rules: director.book.rules, still: numbers.picture, close: close)
            if book.rules.isEmpty { rules }
        }
        .glossList()
        .navigationTitle("Game tweaks")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .cancellationAction) {
                Button("Done", action: close).barButton().accessibilityIdentifier("rules-close")
                    .disabled(model.preparingTrace || numbers.isBusy)
            }
        }
        .onAppear { book = director.book }
        .task { await model.evaluateTrace() }
        .sheet(isPresented: $showItems) {
            NavigationStack {
                TweaksPage(app: model.app, itemQuery: itemName, delta: itemDelta)
                    .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Done") { showItems = false } } }
            }
        }
        .sheet(isPresented: $inspecting) {
            if let still = numbers.picture {
                TraceSelection(still: still, inspecting: true) { area in
                    inspecting = false
                    guard let area else { return }
                    Task {
                        tooltip = await NumberReader.shared.tooltip(still, area: area)
                        itemName = tooltip.first(where: { $0.0.contains(where: \.isLetter) })?.0 ?? tooltip.first?.0 ?? ""
                        if tooltip.isEmpty { showItems = true }
                    }
                }
            }
        }
        .sheet(isPresented: $markingCounter) {
            if let still = numbers.picture {
                TraceSelection(still: still, counter: true) { area in
                    markingCounter = false
                    guard let area else { return }
                    checkingCounter = true
                    Task {
                        let matches = await NumberReader.shared.read(still, part: area)
                        checkingCounter = false
                        guard matches.count == 1, let value = matches.first else {
                            problem = "Select just one counter or type the value you see."
                            return
                        }
                        cropped = value
                        typedCounter = value.number.text
                    }
                }
            }
        }
        .sheet(isPresented: $selecting) {
            if let still = numbers.picture {
                TraceSelection(still: still) { area in
                    selecting = false
                    if let area {
                        if let focus { Task { await model.beginGuidedTrace(focus, area: area) } }
                        else { model.startTrace(area) }
                    }
                }
            }
        }
        .sheet(item: $edited) { one in
            NavigationStack {
                switch one {
                case .rule(let rule): RuleEditor(rule: rule) { save($0) }
                case .clue(let clue, let name):
                    RuleEditor(rule: GameRule(id: 0, name: name, line: clue.line, way: clue.down >= clue.up ? .down : .up, does: clue.down >= clue.up ? .times(0.5) : .times(2))) { new in
                        var next = book
                        _ = next.add(new.line, name: new.name, way: new.way, does: new.does)
                        save(next)
                        director.endHunt()
                    }
                }
            }
        }
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(problem ?? "") }
    }

    private func save(_ new: PlayBook) {
        book = new
        do { try director.change(new) }
        catch { problem = "Applied for this session only. \(error.localizedDescription)" }
    }

    @ViewBuilder private var guided: some View {
        if case .none = director.hunt {
            GlossSection {
                if !model.traceMessage.isEmpty { Text(model.traceMessage) }
                if model.preparingTrace || numbers.isBusy || numbers.isReading || checkingCounter {
                    ProgressView("Checking game values…")
                } else if let value = model.guidedValue {
                    TextField("Current value", text: $typedCounter).keyboardType(.numbersAndPunctuation)
                    if let shown = ScreenNumber(typedCounter), shown.value != value.number.value {
                        Button("Narrow matches with " + shown.text) {
                            typedCounter = ""
                            Task { await model.refineGuidedTrace(NumberSpot(number: shown, place: value.place)) }
                        }
                    }
                    Text("Tracking " + value.number.text).font(.headline)
                    Button(numbers.hunt.places <= 16 ? "Watch the next action" : "Repeat to narrow matches") {
                        Task { await model.repeatGuidedTrace() }
                    }
                    .accessibilityIdentifier("trace-repeat")
                    Button("Open number finder") { capture(nil) }
                    Button("Stop tracking", role: .destructive) { model.stopGuidedTrace() }
                } else if numbers.hunt.step == .ask {
                    if numbers.picture != nil {
                        Button("Highlight a counter", systemImage: "viewfinder") { markingCounter = true }
                    }
                    TextField("Starting value", text: $typedCounter).keyboardType(.numbersAndPunctuation)
                    if let shown = ScreenNumber(typedCounter), shown.value != 0 {
                        Button("Track value " + shown.text) {
                            let manual = NumberSpot(number: shown, place: cropped?.number.text == typedCounter ? cropped?.place ?? .zero : .zero)
                            typedCounter = ""
                            if numbers.picture != nil { focus = manual; selecting = true }
                            else { Task { await model.beginGuidedTrace(manual, area: CGRect(x: 0, y: 0, width: 1, height: 1)) } }
                        }
                    }
                    ForEach(numbers.spots.filter { $0.number.value != 0 }) { spot in
                        Button("Track " + spot.number.text + " · " + String(Int(spot.place.midX * 100)) + "% across") {
                            focus = spot
                            selecting = true
                        }.accessibilityIdentifier("trace-counter-" + spot.number.text)
                    }
                    if numbers.spots.allSatisfy({ $0.number.value == 0 }) {
                        Text("No nonzero counter detected. Enter a starting value above or pause when a counter is visible.")
                    }
                }
            } header: { Text("Trace a counter") } footer: {
                Text("Choose health, ammo or another visible number, then mark where you tap to change it. Repeat until the game can watch the remaining locations. No values are written during capture.")
            }.listRowBackground(Gloss.card)
        }
    }

    private var actionPanel: some View {
        GlossSection {
            if model.trace != nil {
                Button("Cancel trace", role: .destructive) { model.cancelTrace() }
            } else if model.tracedSpot != nil {
                if numbers.isReading { ProgressView("Checking what changed…") }
                else {
                    let changes = model.previousSpots.compactMap { old -> NumberSpot? in
                        guard let new = old.later(in: numbers.spots), old.number.value != new.number.value else { return nil }
                        return old
                    }
                    if changes.isEmpty { Text("No visible number changed. You can still reuse the touch.") }
                    ForEach(changes) { old in
                        if let new = old.later(in: numbers.spots) {
                            let difference = new.number.value - old.number.value
                            Text(old.number.isTime ? "Possible timer or cooldown" : difference < 0 ? "Possible health, ammunition or cost" : "Possible reward, healing or score")
                                .font(.caption)
                            Button("Inspect properties matching " + GameRule.short(abs(difference))) {
                                itemName = ""
                                itemDelta = difference
                                showItems = true
                            }
                            Button("Find \(old.number.text) → \(new.number.text)") { capture(new) }
                        }
                    }
                }
                Button("Set up repeated taps here") { model.useTrace(.tap) }.accessibilityIdentifier("trace-taps")
                Button("Set up a hold here") { model.useTrace(.hold) }
                Button("Clear trace") { model.cancelTrace() }
            }
            if numbers.picture != nil {
                Button("Trace an interaction", systemImage: "viewfinder") { focus = nil; selecting = true }
                    .disabled(numbers.isReading).accessibilityIdentifier("trace-select")
            }
        } header: { Text("Object interaction") } footer: {
            Text(model.tracedSpot == nil
                 ? "Mark an object on the paused screen. Play and touch it once. The game pauses again to check for changes."
                 : "Other events may change numbers too. Choose one to verify it with the finder, or set up a touch and use the floating finger to start and stop it.")
        }
        .listRowBackground(Gloss.card)
    }

    private var observedItem: some View {
        Section("Read from screen") {
            ForEach(tooltip.indices, id: \.self) { index in
                let line = tooltip[index]
                Text(line.0).bold()
                if let help = ItemProperty.help(line.0) { Text(help).font(.caption) }
                ForEach(line.1) { spot in
                    Button("Find live value " + spot.number.text) { capture(spot) }
                    Button("Match properties worth " + spot.number.text) {
                        itemDelta = spot.number.value
                        itemName = ""
                        showItems = true
                    }
                }
            }
            Text("These are screen readings. Verify matches before editing. A number alone can belong to several objects.")
            Button("Search editable items") {
                itemDelta = nil
                itemName = tooltip.first(where: { $0.0.contains(where: \.isLetter) })?.0 ?? ""
                showItems = true
            }
        }
    }

    private var capturePanel: some View {
        GlossSection {
            if numbers.isReading { ProgressView("Reading the game screen…") }
            if numbers.hunt.step == .ask || numbers.hunt.step == .again {
                ForEach(numbers.spots) { spot in
                    Button { capture(spot) } label: {
                        Label(spot.number.text, systemImage: "scope")
                    }
                }
            }
            Button(numbers.hunt.isUnderway ? "Continue capture" : "Enter a value", systemImage: "number") {
                capture(nil)
            }
            .accessibilityIdentifier("tweaks-capture")
        } header: { Text("Capture a behavior") } footer: {
            Text("Choose a visible number such as health, speed or ammo. Play until it changes, then find its new value. Tap Capture behavior and let it change again to see what the game did.")
        }
        .listRowBackground(Gloss.card)
    }

    private func save(_ rule: GameRule) {
        guard let at = book.rules.firstIndex(where: { $0.id == rule.id }) else { return }
        var new = book
        new.rules[at] = rule
        save(new)
    }
    // MARK: What the rule hunter found

    @ViewBuilder private func found(_ director: PlayDirector) -> some View {
        switch director.hunt {
        case .none: EmptyView()
        case .watching: GlossSection { ProgressView("Looking at what changed it\u{2026}") }.listRowBackground(Gloss.card)
        case .nothing(let name):
            GlossSection {
                Text("\(name) didn't change, or not by the game itself. Look for the number again, choose Capture behavior, and let it change in the game before you come back.")
                Button("OK") { director.endHunt() }
            } header: { Text("Nothing found") }
            .listRowBackground(Gloss.card)
        case .found(let name, let clues):
            GlossSection {
                ForEach(clues) { clue in
                    if clue.fit == .yes {
                        Button { edited = .clue(clue, name) } label: { ClueRow(clue: clue) }.buttonStyle(.plain).accessibilityIdentifier("rules-clue-\(clue.id)")
                    } else { ClueRow(clue: clue) }
                    if clue.after != clue.before {
                        Button("Find items matching this change") {
                            itemName = ""
                            itemDelta = clue.after - clue.before
                            showItems = true
                        }
                    }
                }
                Button("Leave it as it is") { director.endHunt() }
            } header: { Text("What changes \(name)") } footer: {
                Text(clues.contains { $0.fit == .yes } ? "Tap the one that fits what happened, and say what it should do from now on. Enemies may share a line with you: then your tweak affects them too."
                     : "The app found what changes it, but can\u{2019}t adjust that behavior.")
            }
            .listRowBackground(Gloss.card)
        }
    }

    // MARK: Lists

    private var rules: some View {
        GlossSection {
            if book.rules.isEmpty { Text("None yet").foregroundStyle(Gloss.inkSoft) }
            ForEach(book.rules) { rule in
                Row(title: rule.text, detail: director.strangers.contains(rule.id) ? "Another version of the game. Capture again." : director.latest[rule.id],
                    isOn: Binding { rule.isOn } set: { var new = rule; new.isOn = $0; save(new) }, id: "rule-\(rule.id)") { edited = .rule(rule) }
            }
            .onDelete { places in
                var new = book
                for id in places.map({ book.rules[$0].id }) { new.remove(rule: id) }
                save(new)
            }
        } header: { Text("Saved tweaks") } footer: {
            Text("Tweaks apply to this version of the game. Switch one off to restore normal behavior or swipe to delete it.")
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
        case .several: last + ". It writes several numbers at once, so no tweak fits"
        case .nowhere: last + ". It\u{2019}s in none of the game\u{2019}s files"
        case .everyone: last + ". It does everything in this game, so a tweak would break it"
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
        .navigationTitle(rule.name.isEmpty ? "Tweak" : rule.name)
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

struct TraceSelection: View {
    let still: Still
    var inspecting = false
    var platform = false
    var control = false
    var counter = false
    let finish: (CGRect?) -> Void
    @State private var area: CGRect?

    var body: some View {
        VStack {
            Text(control ? "Drag around the button to trigger." : counter ? "Drag around one number, such as health or ammunition." : platform ? "Drag a box over a platform. Visitors bounce off its top edge." : inspecting ? "Drag around the whole tooltip, including the name and stats." : "Drag around the object you want to trace.").multilineTextAlignment(.center)
            Image(decorative: still.image, scale: 1).resizable().scaledToFit()
                .overlay {
                    GeometryReader { proxy in
                        let size = proxy.size
                        ZStack(alignment: .topLeading) {
                            Color.clear
                            if let area {
                                Rectangle().fill(.yellow.opacity(0.16))
                                    .overlay { Rectangle().stroke(.yellow, lineWidth: 2) }
                                    .frame(width: area.width * size.width, height: area.height * size.height)
                                    .offset(x: area.minX * size.width, y: area.minY * size.height)
                            }
                        }
                        .contentShape(.rect)
                        .gesture(DragGesture(minimumDistance: 2).onChanged { drag in
                            guard size.width > 0, size.height > 0 else { return }
                            let box = CGRect(x: drag.startLocation.x / size.width, y: drag.startLocation.y / size.height,
                                             width: drag.translation.width / size.width, height: drag.translation.height / size.height)
                            let clipped = box.standardized.intersection(CGRect(x: 0, y: 0, width: 1, height: 1))
                            area = clipped.width > 0.015 && clipped.height > 0.015 ? clipped : nil
                        })
                    }
                }.accessibilityElement(children: .ignore).accessibilityLabel("Select an object").accessibilityIdentifier("trace-image")
            HStack {
                Button("Cancel") { finish(nil) }
                Spacer()
                Button(control ? "Link control" : counter ? "Read counter" : platform ? "Set platform" : inspecting ? "Find item" : "Resume and trace") { finish(area) }.disabled(area == nil).accessibilityIdentifier("trace-go")
            }.buttonStyle(.borderedProminent)
        }
        .padding().background(.black).preferredColorScheme(.dark)
    }
}
