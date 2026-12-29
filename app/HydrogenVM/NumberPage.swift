import SwiftUI

/// "Change a number": the game waits, and the player taps the number in its picture, or types it. The steps are in
/// ScreenNumber.swift (NumberHunt).
struct NumberPage: View {
    let app: InstalledApp
    let hunter: NumberHunter
    @State private var inspect = false
    @State private var nearby: [String] = []
    let close: () -> Void
    /// The rule hunter: which line of the game changes this number? 0: the one that is looked for. Answers with why not.
    let huntRule: (Int, String) async -> String?
    @State private var ruleProblem: String?
    @State private var isMissed = false
    @State private var renamed: Int?
    @State private var draft = ""

    private var hunt: NumberHunt { hunter.hunt }

    var body: some View {
        GeometryReader { page in
            let isWide = page.size.width > page.size.height
            let parts = isWide ? AnyLayout(HStackLayout(spacing: 0)) : AnyLayout(VStackLayout(spacing: 0))
            VStack(spacing: 0) {
                bar
                parts {
                    picture.frame(maxWidth: .infinity, maxHeight: .infinity)
                    ScrollView { panel(isLow: page.size.height < 480).padding(16) }
                        .scrollBounceBehavior(.basedOnSize)
                        .frame(maxWidth: isWide ? min(380, page.size.width * 0.5) : .infinity, maxHeight: isWide ? .infinity : min(460, page.size.height * 0.62))
                        .nightGround()
                }
            }
        }
        .background(Color.black.ignoresSafeArea())
        .foregroundStyle(.white)
        .sheet(isPresented: $inspect) {
            NavigationStack {
                List {
                    if !nearby.isEmpty {
                        Section("Nearby screen text") {
                            ForEach(nearby.indices, id: \.self) { index in
                                Text(nearby[index])
                                if let help = ItemProperty.help(nearby[index]) { Text(help).font(.caption) }
                            }
                        }
                    }
                    if let value = hunter.pad.number {
                        Section("Possible items") {
                            NavigationLink("Find properties matching " + value.text) {
                                TweaksPage(app: app, itemQuery: "", delta: value.value)
                            }
                            Text("Equipment bonuses and armor can change the number on screen. Confirm the item name before editing.")
                        }
                    }
                }
                .navigationTitle("Inspect number")
                .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Done") { inspect = false } } }
                .task {
                    nearby = []
                    guard let spot = hunter.chosen, let picture = hunter.picture,
                          spot.number.value == hunter.pad.number?.value, !spot.place.isEmpty else { return }
                    let area = spot.place.insetBy(dx: -0.32, dy: -max(0.1, spot.place.height * 4))
                    let lines = await NumberReader.shared.tooltip(picture, area: area)
                    nearby = lines.map { $0.0 }.filter { ItemProperty.help($0) != nil }
                }
            }
        }
        .onChange(of: hunter.missedAt) { isMissed = true }
        .onChange(of: hunter.pad) { isMissed = false }
        .onChange(of: hunt.step) { AccessibilityNotification.ScreenChanged(hunt.title(hunter.numbers)).post() }
        .alert("What is it?", isPresented: Binding(get: { renamed != nil }, set: { if !$0 { renamed = nil } })) {
            TextField("Name", text: $draft)
            Button("OK") { if let renamed { hunter.rename(renamed, draft) } }
            Button("Cancel", role: .cancel) {}
        }
        .alert("Could not capture behavior", isPresented: Binding(get: { ruleProblem != nil }, set: { if !$0 { ruleProblem = nil } })) { Button("OK", role: .cancel) {} } message: { Text(ruleProblem ?? "") }
        .accessibilityAddTraits(.isModal)
    }

    // MARK: Parts

    private var bar: some View {
        GlassBar(title: "Change a number") {
            Button("Back to the game", systemImage: "xmark", action: close).labelStyle(.iconOnly).barButton()
                .accessibilityIdentifier("number-close")
        } trailing: {
            if hunt.isUnderway {
                Button("Start over") { hunter.startOver() }.barButton()
                    .disabled(hunter.isBusy)
                    .accessibilityIdentifier("number-start-over")
            }
        }
    }

    private var takesTaps: Bool { hunt.step == .ask || hunt.step == .again }

    private var picture: some View {
        GeometryReader { space in
            if let still = hunter.picture {
                let size = CGSize(width: still.image.width, height: still.image.height)
                let much = min(space.size.width / size.width, space.size.height / size.height)
                let shown = CGSize(width: size.width * much, height: size.height * much)
                ZStack(alignment: .topLeading) {
                    Image(decorative: still.image, scale: 1).resizable().interpolation(.high)
                    if takesTaps { ForEach(hunter.spots) { outline($0, on: shown) } }
                }
                .frame(width: shown.width, height: shown.height)
                .contentShape(.rect)
                .gesture(SpatialTapGesture().onEnded { tap in
                    if takesTaps { hunter.tap(at: CGPoint(x: tap.location.x / shown.width, y: tap.location.y / shown.height)) }
                })
                .overlay(alignment: .bottom) {
                    if hunter.isReading, takesTaps {
                        Label { Text("Looking for numbers\u{2026}") } icon: { ProgressView().controlSize(.small).tint(.white) }
                            .font(.old(13)).padding(.horizontal, 12).padding(.vertical, 6)
                            .background(.black.opacity(0.7), in: .capsule)
                            .padding(8)
                    }
                }
                .position(x: space.size.width / 2, y: space.size.height / 2)
                .accessibilityElement(children: .contain)
                .accessibilityLabel("The game")
                .accessibilityIdentifier("number-picture")
            }
        }
        .padding(12)
        .clipped()
    }

    private func outline(_ spot: NumberSpot, on shown: CGSize) -> some View {
        let isChosen = spot == hunter.chosen, room: CGFloat = 4
        return RoundedRectangle(cornerRadius: 5)
            .strokeBorder(isChosen ? Color.yellow : .white, lineWidth: isChosen ? 3 : 1.5)
            .background(RoundedRectangle(cornerRadius: 5).fill(isChosen ? Color.yellow.opacity(0.25) : .clear))
            .shadow(color: .black, radius: 1.5)
            .frame(width: spot.place.width * shown.width + 2 * room, height: spot.place.height * shown.height + 2 * room)
            .offset(x: spot.place.minX * shown.width - room, y: spot.place.minY * shown.height - room)
            .accessibilityElement()
            .accessibilityLabel(spot.number.text)
            .accessibilityAddTraits(isChosen ? [.isButton, .isSelected] : .isButton)
            .accessibilityAction { hunter.tap(at: CGPoint(x: spot.place.midX, y: spot.place.midY)) }
            .accessibilityIdentifier("number-spot")
    }

    /// `isLow`: a phone that is held sideways.
    private func panel(isLow: Bool) -> some View {
        VStack(alignment: .leading, spacing: isLow ? 10 : 14) {
            if hunt.step == .ask, !hunter.numbers.isEmpty {
                changed
                Divider().overlay(.white.opacity(0.3))
            }
            VStack(alignment: .leading, spacing: 4) {
                if let stage = hunt.stage, !isLow {
                    Text("Step \(stage) of 3").font(.old(13, .bold)).foregroundStyle(.white.opacity(0.6))
                }
                Text(hunt.title(hunter.numbers)).font(.old(18, .bold)).accessibilityIdentifier("number-title")
                Text(hunt.hint(hasPicture: hunter.picture != nil)).font(.old(15)).foregroundStyle(.white.opacity(0.75))
            }
            .fixedSize(horizontal: false, vertical: true)
            if isMissed { remark("The app can\u{2019}t read a number there. Type it.", isGood: false) }
            else if let note = hunt.note { remark(note.text, isGood: note.isGood) }

            if hunt.typesNumber {
                entry
                if !suggestions.isEmpty { suggestionRow }
                keys(isLow: isLow)
                if takesTaps, hunter.pad.number != nil {
                    Button("Inspect number and related properties") { inspect = true }
                        .disabled(hunter.isBusy)
                }
            }
            switch hunt.step {
            case .play:
                wide("Back to the game", "gamecontroller.fill", "number-play", isMain: true, action: close)
                if hunt.canTryNow {
                    wide(hunt.places == 1 ? "Change it now" : "Change all \(hunt.places) now", "forward.fill", "number-try-now") { hunter.tryNow() }
                }
            case .choose:
                if hunt.places > 1 { small("It\u{2019}s in \(hunt.places.formatted()) places, and all of them change. Not sure? Do another round.") }
                wide("Another round", "arrow.triangle.2.circlepath", "number-more-rounds") { hunter.moreRounds() }
                wide("Capture behavior", "scope", "number-rule") { rule(0, "Number") }
                small("Play until this number changes again. Tap the floating scope to adjust the behavior.")
            case .look(let id):
                wide("Back to the game", "gamecontroller.fill", "number-play", isMain: true, action: close)
                names(id)
                changed
            case .check(let id):
                wide("Yes, it worked", "checkmark", "number-worked", isMain: true) { hunter.worked() }
                wide("No, put it back", "arrow.uturn.backward", "number-failed") { Task { await hunter.failed(id) } }
                names(id)
                changed
            case .edit: wide("Cancel", "xmark", "number-leave-edit") { hunter.leaveEdit() }
            case .ask:
                if SaveBackup.automaticIsOn { small("Your save was backed up when the game started. If a change goes wrong, you can go back to that in Files & Saves.") }
            case .again: EmptyView()
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .animation(.easeOut(duration: 0.2), value: hunt.step)
    }

    // MARK: Typing

    private var entry: some View {
        let isSearch = takesTaps
        return HStack(spacing: 10) {
            Text(hunter.pad.text.isEmpty ? "0" : hunter.pad.shown)
                .font(.old(24, .bold).monospacedDigit())
                .lineLimit(1).minimumScaleFactor(0.5)
                .opacity(hunter.pad.text.isEmpty ? 0.3 : 1)
                .frame(maxWidth: .infinity, alignment: .trailing)
                .padding(.horizontal, 12).frame(height: 46)
                .background(Color.black.opacity(0.45), in: .rect(cornerRadius: 7))
                .overlay { RoundedRectangle(cornerRadius: 7).strokeBorder(.white.opacity(0.22), lineWidth: 1) }
                .accessibilityLabel("Number")
                .accessibilityValue(hunter.pad.shown)
                .accessibilityIdentifier("number-entry")
            Button { Task { if isSearch { await hunter.search() } else { await hunter.change() } } } label: {
                Group {
                    if hunter.isBusy { ProgressView().tint(.white) } else { Text(isSearch ? "Find" : "Change") }
                }
                .font(.old(17, .bold)).frame(width: 70)
            }
            .glassButton(.main, height: 46)
            .disabled(hunter.pad.number == nil || hunter.isBusy)
            .accessibilityIdentifier("number-go")
        }
    }

    private func keys(isLow: Bool) -> some View {
        Grid(horizontalSpacing: 6, verticalSpacing: 6) {
            ForEach(NumberPad.keys, id: \.self) { row in
                GridRow {
                    ForEach(row, id: \.self) { key in
                        Button { hunter.pad.press(key) } label: {
                            Group {
                                if key == NumberPad.back { Image(systemName: "delete.left") } else { Text(String(key)) }
                            }
                        }
                        .buttonStyle(GlassKeyStyle(isNumber: key.isNumber, height: isLow ? 36 : 44))
                        .accessibilityLabel(Self.spoken(key))
                        .accessibilityIdentifier("number-key-\(key == NumberPad.back ? "back" : String(key))")
                    }
                }
            }
        }
    }
    private static func spoken(_ key: Character) -> String {
        switch key {
        case NumberPad.back: "Delete"
        case "K": "Thousand"
        case "M": "Million"
        case "B": "Billion"
        case ".": "Point"
        case ":": "Minutes and seconds"
        default: String(key)
        }
    }

    /// Larger numbers to choose from, or the largest that the game has room for.
    private var suggestions: [String] {
        if case .tooBig(let most) = hunt.note { return [ScreenNumber.text(most.rounded(.down))] }
        switch hunt.step {
        case .choose: return hunt.seen.last.map { last in last.suggestions.map { ScreenNumber.text($0, isTime: last.isTime) } } ?? []
        case .edit(let id):
            guard let one = hunter.numbers.first(where: { $0.id == id }) else { return [] }
            return ScreenNumber(value: one.value, isTime: one.isTime).suggestions.map { ScreenNumber.text($0, isTime: one.isTime) }
        default: return []
        }
    }
    private var suggestionRow: some View {
        HStack(spacing: 8) {
            ForEach(suggestions, id: \.self) { one in
                chip(one, isOn: hunter.pad.text == one) { hunter.pad.fill(one) }.accessibilityIdentifier("number-suggestion")
            }
        }
    }

    // MARK: Numbers that were changed

    private var changed: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Numbers you changed").font(.old(13, .bold)).foregroundStyle(.white.opacity(0.6))
            ForEach(hunter.numbers) { row($0) }
            if hunter.numbers.contains(where: { !$0.isLost }) { small("The lock keeps a number as it is, whatever happens in the game. The screen may show that one step later.") }
        }
    }

    private func row(_ one: FoundNumber) -> some View {
        HStack(spacing: 10) {
            VStack(alignment: .leading, spacing: 0) {
                Text(one.name).font(.old(13)).foregroundStyle(.white.opacity(0.75))
                if one.isLost { Text("Gone from the game").font(.old(15)) } else { Text(one.shown).font(.old(17, .bold).monospacedDigit()) }
            }
            .lineLimit(1).minimumScaleFactor(0.7)
            .accessibilityElement(children: .combine)
            .accessibilityIdentifier("number-row-\(one.id)")
            Spacer(minLength: 0)
            if !one.isLost {
                Button { Task { await hunter.keep(one.id, !one.isKept) } } label: {
                    Image(systemName: one.isKept ? "lock.fill" : "lock.open").foregroundStyle(one.isKept ? .yellow : .white).frame(width: 40, height: 40).contentShape(.rect)
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Keep \(one.name) as it is")
                .accessibilityValue(one.isKept ? "On" : "Off")
                .accessibilityIdentifier("number-keep-\(one.id)")
                Button("Change") { hunter.edit(one.id) }
                    .glassButton()
                    .accessibilityIdentifier("number-edit-\(one.id)")
            }
            Menu {
                if !one.isLost {
                    Button("Put back \(ScreenNumber.text(one.before, isTime: one.isTime))", systemImage: "arrow.uturn.backward") { Task { await hunter.putBack(one.id) } }
                }
                Button("Name\u{2026}", systemImage: "pencil") { draft = one.name; renamed = one.id }
                if !one.isLost { Button("Capture behavior\u{2026}", systemImage: "scope") { rule(one.id, one.name) } }
                Button("Take it off the list", systemImage: "trash", role: .destructive) { hunter.forget(one.id) }
            } label: {
                Image(systemName: "ellipsis").frame(width: 36, height: 40).contentShape(.rect)
            }
            .accessibilityLabel("More for \(one.name)")
            .accessibilityIdentifier("number-more-\(one.id)")
        }
        .disabled(hunter.isBusy)
        .padding(.leading, 12).padding(.trailing, 4).padding(.vertical, 4)
        .background(Color.white.opacity(0.08), in: .rect(cornerRadius: 10))
    }

    private func rule(_ id: Int, _ name: String) { Task { ruleProblem = await huntRule(id, name) } }

    private func names(_ id: Int) -> some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 8) {
                Text("It\u{2019}s my").font(.old(15)).foregroundStyle(.white.opacity(0.75))
                ForEach(FoundNumber.names, id: \.self) { name in
                    chip(name, isOn: hunter.numbers.first { $0.id == id }?.name == name) { hunter.rename(id, name) }
                        .accessibilityIdentifier("number-name-\(name)")
                }
            }
        }
    }

    // MARK: Pieces

    private func chip(_ text: String, isOn: Bool, action: @escaping () -> Void) -> some View {
        Button(text, action: action)
            .lineLimit(1).minimumScaleFactor(0.7)
            .glassChip(isOn: isOn)
            .accessibilityAddTraits(isOn ? .isSelected : [])
    }
    private func wide(_ title: String, _ symbol: String, _ id: String, isMain: Bool = false, action: @escaping () -> Void) -> some View {
        Button(action: action) { Label(title, systemImage: symbol).font(.old(17, .bold)) }
            .glassButton(isMain ? .main : .plain, height: 48, isWide: true)
            .disabled(hunter.isBusy).accessibilityIdentifier(id)
    }
    private func small(_ text: String) -> some View {
        Text(text).font(.old(14)).foregroundStyle(.white.opacity(0.6)).fixedSize(horizontal: false, vertical: true)
    }
    private func remark(_ text: String, isGood: Bool) -> some View {
        Label { Text(text) } icon: {
            Image(systemName: isGood ? "checkmark.circle.fill" : "exclamationmark.circle.fill").foregroundStyle(isGood ? .green : .yellow).accessibilityHidden(true)
        }
            .font(.old(15))
            .fixedSize(horizontal: false, vertical: true)
            .accessibilityElement(children: .combine)
            .accessibilityIdentifier("number-note")
    }
}
