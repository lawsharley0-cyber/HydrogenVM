import SwiftUI

/// "Remix": the app changes all of a game's pictures by itself, or mixes them and its sounds up, also with those of other
/// games. What comes out is a mod.
struct RemixPage: View {
    let model: MuseumModel
    @Environment(\.dismiss) private var dismiss
    @State private var chosen: Remix
    @State private var progress: RemixProgress?
    @State private var problem: String?
    @State private var isDone = false
    @State private var summary = ""
    @State private var typed = ""
    @State private var asksCode = false

    init(model: MuseumModel) {
        self.model = model
        _chosen = State(initialValue: (model.remix ?? .first(for: model.museum)).from(MuseumModel.others(than: model.app).map(\.info.bundleIdentifier)).fitting(model.museum))
    }

    private var wanted: Remix { chosen.fitting(model.museum) }
    private var others: [InstalledApp] { MuseumModel.others(than: model.app) }
    private var picked: [String] { if case .games(let ids) = chosen.source { ids } else { [] } }

    var body: some View {
        NavigationStack {
            List {
                if model.museum?.hasPictures == true {
                    GlossSection { Samples(model: model, look: chosen.look) }
                        .listRowInsets(EdgeInsets()).listRowBackground(Color.clear)
                    looks
                }
                GlossSection {
                    Picker("Matching", selection: $chosen.focused) {
                        Text("Random").tag(false)
                        Text("Focused").tag(true)
                    }
                    .pickerStyle(.segmented)
                    .accessibilityIdentifier("remix-matching")
                    .disabled(progress != nil)
                    .onChange(of: chosen.focused) { _, focused in
                        if focused {
                            var active = chosen
                            // Don't mistake the initial Night sample for a successful swap.
                            if model.remix == nil && !active.isMixed && active.look == .night { active.look = nil }
                            active.mixedPictures = true
                            active.mixedSounds = true
                            active = active.fitting(model.museum)
                            if !active.isMixed && !others.isEmpty {
                                active.source = .library
                                active.mixedPictures = model.museum?.hasPictures == true
                                active.mixedSounds = model.museum?.hasSounds == true
                            }
                            chosen = active
                        } else { chosen.scope = .all; chosen = chosen.fitting(model.museum) }
                    }
                } header: { Text("Matching") } footer: {
                    Text(chosen.focused ? "Match textures by subject, shape and color, and sounds by type and length. Unmatched assets stay in place." : "Shuffle by shape and duration.")
                }
                mixing
                if let museum = model.museum, chosen.isMixed || chosen.focused {
                    Section {
                        if chosen.focused {
                            Picker("Focus on", selection: $chosen.scope) {
                                ForEach(Remix.Scope.allCases, id: \.self) { scope in
                                    Text(scope.rawValue).tag(scope)
                                }
                            }
                            .onChange(of: chosen.scope) { _, scope in
                                chosen.mixedPictures = mixesPictures && !scope.audioOnly
                                chosen.mixedSounds = mixesSounds && (scope.audioOnly || scope == .all)
                                if scope != .all { chosen.look = nil }
                            }
                            LabeledContent("Similarity", value: chosen.strictness.formatted(.percent))
                            Slider(value: $chosen.strictness, in: 0...1, step: 0.05)
                            HStack { Text("More swaps"); Spacer(); Text("Closer matches") }.font(.caption)
                            Text("Lower similarity groups unfamiliar names by shape or duration. Music stays with music. Animations keep their action and frame order.").font(.footnote)
                        }
                        NavigationLink("Remix Studio") { RemixStudio(model: model, museum: museum, recipe: $chosen) }
                    }.disabled(progress != nil)
                }
                if chosen.isMixed, !others.isEmpty { sources }
                make
                codes
            }
            .glossList()
            .navigationTitle("Remix")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Done") { dismiss() }.barButton().disabled(progress != nil) } }
        }
        .interactiveDismissDisabled(progress != nil)
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(problem ?? "") }
        .alert("The remix is ready", isPresented: $isDone) {
            Button("OK", role: .cancel) { dismiss() }
        } message: {
            Text("\(summary)\n\nPlay \(model.app.title) to see it. It is a mod, so you can switch it off under Mods, and your normal save stays as it is.")
        }
    }

    private var looks: some View {
        GlossSection("Pictures") {
            ForEach([nil] + Remix.Look.allCases.map(Optional.some), id: \.self) { look in
                Button { chosen.look = look } label: {
                    HStack {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(look?.title ?? "As they are").foregroundStyle(Gloss.ink)
                            if let look { Text(look.detail).font(.old(13)).foregroundStyle(Gloss.inkSoft) }
                        }
                        Spacer()
                        if look == chosen.look { Image(systemName: "checkmark").fontWeight(.bold).foregroundStyle(Gloss.link) }
                    }
                    .contentShape(.rect)
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(look == chosen.look ? .isSelected : [])
                .accessibilityIdentifier("remix-\(look?.rawValue ?? "none")")
            }
        }
        .disabled(progress != nil)
        .listRowBackground(Gloss.card)
    }

    /// Others can give what this game has nothing like.
    private var mixesPictures: Bool { model.museum?.canMixPictures(focused: chosen.focused) == true || (model.museum?.hasPictures == true && !others.isEmpty) }
    private var mixesSounds: Bool { model.museum?.canMixSounds(focused: chosen.focused) == true || (model.museum?.hasSounds == true && !others.isEmpty) }

    @ViewBuilder private var mixing: some View {
        if mixesPictures || mixesSounds {
            GlossSection {
                if mixesPictures { Toggle(chosen.focused ? "Matching pictures" : "All pictures", isOn: Binding(get: { chosen.mixedPictures }, set: { chosen = chosen.mixing(pictures: $0, in: model.museum) })).accessibilityIdentifier("remix-pictures") }
                if mixesSounds { Toggle(chosen.focused ? "Matching sounds" : "All sounds", isOn: Binding(get: { chosen.mixedSounds }, set: { chosen = chosen.mixing(sounds: $0, in: model.museum) })).accessibilityIdentifier("remix-sounds") }
            } header: {
                Text("Mix up")
            } footer: {
                Text(chosen.focused ? "Only compatible matches are swapped. Supported sound and picture formats are converted automatically." : "Pictures of about the same size and shape change places, and so do sounds that are about as long. Letters stay, so that you can still read them, and so does whatever is like nothing else.")
            }
            .disabled(progress != nil)
            .listRowBackground(Gloss.card)
        }
    }

    private var sources: some View {
        GlossSection {
            let own = chosen.withItsOwn(model.museum)
            source("This game", withItsOwn(own), chosen.source == .thisGame, id: "own") { chosen = own }.disabled(!own.isMixed)
            source("Surprise me", others.count == 1 ? "From \(others[0].title)" : "From up to \(MuseumModel.mostGames) games in your library, others each time", chosen.source == .library, id: "library") { chosen.source = .library }
            if case .games = chosen.source {
                source("Games I pick", picked.isEmpty ? "Choose at least one below" : "\(picked.count) chosen", true, id: "picked") {}
                ForEach(others) { app in
                    let id = app.info.bundleIdentifier, isOn = picked.contains(id)
                    Button { chosen.source = .games(isOn ? picked.filter { $0 != id } : picked + [id]) } label: {
                        Label(app.title, systemImage: isOn ? "checkmark.circle.fill" : "circle").foregroundStyle(Gloss.ink).frame(maxWidth: .infinity, alignment: .leading).contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                    .padding(.leading, 16)
                    .accessibilityAddTraits(isOn ? .isSelected : [])
                    .accessibilityIdentifier("remix-game-\(app.title)")
                }
            } else {
                source("Games I pick", "One or more of your other games", false, id: "picked") { chosen.source = .games([]) }
            }
        } header: {
            Text("Where from?")
        } footer: {
            Text("The other games are only read. Nothing in them changes.")
        }
        .disabled(progress != nil)
        .listRowBackground(Gloss.card)
    }

    /// What comes out when nothing but the game's own things change places.
    private func withItsOwn(_ own: Remix) -> String {
        if !own.isMixed { return "It has nothing that could change places" }
        if own.mixedPictures != chosen.mixedPictures { return "Only its sounds: no two of its pictures are alike enough" }
        if own.mixedSounds != chosen.mixedSounds { return "Only its pictures: no two of its sounds are alike enough" }
        return "Everything changes places within the game"
    }
    private func source(_ title: String, _ detail: String, _ isOn: Bool, id: String, choose: @escaping () -> Void) -> some View {
        Button(action: choose) {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text(title).foregroundStyle(Gloss.ink)
                    Text(detail).font(.old(13)).foregroundStyle(Gloss.inkSoft)
                }
                Spacer()
                if isOn { Image(systemName: "checkmark").fontWeight(.bold).foregroundStyle(Gloss.link) }
            }
            .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(isOn ? .isSelected : [])
        .accessibilityIdentifier("remix-from-\(id)")
    }

    private var make: some View {
        GlossSection {
            if let progress {
                TimelineView(.periodic(from: .now, by: 0.2)) { _ in
                    ProgressView(value: progress.value) { Text(progress.lookedAt.map { "Looking through \($0)…" } ?? "Remixing…").foregroundStyle(Gloss.ink) }
                }
                Button("Stop", role: .destructive) { progress.cancel() }.accessibilityIdentifier("remix-stop")
            } else {
                Button(model.remix == nil ? "Make the remix" : "Make it again", systemImage: "wand.and.stars") { start(wanted) }
                    .fontWeight(.semibold)
                    .disabled((chosen.focused && !wanted.isMixed) || wanted.isNothing || (wanted == model.remix && !wanted.isMixed) || (wanted.isMixed && wanted.source == .games([])))
                    .accessibilityIdentifier("remix-make")
                if model.remix != nil {
                    Button("Take the remix off", role: .destructive) { start(Remix()) }.accessibilityIdentifier("remix-remove")
                }
            }
        } footer: {
            Text("Large games take a while and some storage. Your own pictures and sounds stay on top of the remix.")
        }
        .listRowBackground(Gloss.card)
    }

    /// A friend types it and gets the same remix.
    private var codes: some View {
        GlossSection {
            if let code = model.remix.flatMap({ RemixCode($0, for: model.app.bundleDir) })?.text {
                HStack {
                    Text(code).font(.old(20, .bold).monospaced()).foregroundStyle(Gloss.ink).textSelection(.enabled).accessibilityIdentifier("remix-code")
                    Spacer()
                    ShareLink(item: "My remix of \(model.app.title) in HydrogenVM: \(code)") { Image(systemName: "square.and.arrow.up") }.accessibilityLabel("Share the code")
                }
            }
            if let saved = model.remix, saved.source == .thisGame, let bytes = try? JSONEncoder().encode(saved) {
                ShareLink(item: "HVM1-\(RemixCode.mark(model.app.bundleDir))-" + bytes.base64EncodedString()) {
                    Label("Share Studio recipe", systemImage: "square.and.arrow.up")
                }
            }
            Button("Type a friend's code\u{2026}", systemImage: "keyboard") { asksCode = true }.accessibilityIdentifier("remix-type-code")
        } header: { Text("Remix code") } footer: {
            Text(model.remix == nil || model.remix.flatMap { RemixCode($0, for: model.app.bundleDir) } != nil ? "Ten letters say how the game was mixed. A friend with the same version of this game types them and plays the same remix. Nothing of the game is in them."
                 : "Use a Studio recipe for custom settings. Mixes using other games cannot be shared.")
        }
        .disabled(progress != nil)
        .listRowBackground(Gloss.card)
        .alert("Remix code", isPresented: $asksCode) {
            TextField("7KQ2F-9XMAB", text: $typed).textInputAutocapitalization(.characters).autocorrectionDisabled()
            Button("Make it") { use(typed) }
            Button("Cancel", role: .cancel) {}
        } message: { Text("From a friend with the same version of \(model.app.title).") }
    }
    private func use(_ text: String) {
        let prefix = "HVM1-\(RemixCode.mark(model.app.bundleDir))-"
        if text.hasPrefix(prefix), text.utf8.count < 262144,
           let bytes = Data(base64Encoded: String(text.dropFirst(prefix.count))),
           let recipe = try? JSONDecoder().decode(Remix.self, from: bytes),
           recipe.source == .thisGame, !recipe.isNothing, !recipe.isMixed || recipe.seed != nil {
            chosen = recipe
            make(recipe)
            return
        }
        guard let code = RemixCode(text: text) else { problem = "This isn\u{2019}t a remix code. Is every letter right?"; return }
        guard code.fits(model.app.bundleDir) else { problem = "This code is for another game, or for another version of \(model.app.title)."; return }
        chosen = code.remix
        make(code.remix)
    }

    private func start(_ remix: Remix) {
        var remix = remix
        if remix.rolls.isEmpty || remix.seed == nil { remix.seed = remix.isMixed ? Remix.newSeed : nil }
        chosen.seed = remix.seed
        make(remix)
    }
    private func make(_ remix: Remix) {
        let progress = RemixProgress()
        self.progress = progress
        Task {
            // A phone that locks would stop in the middle.
            UIApplication.shared.isIdleTimerDisabled = true
            let failure = await model.make(remix, telling: progress)
            UIApplication.shared.isIdleTimerDisabled = false
            summary = progress.summary
            self.progress = nil
            if let failure { problem = failure.isEmpty ? nil : failure } else { isDone = !remix.isNothing }
        }
    }
}

/// A few of the game's own pictures in the chosen look.
private struct Samples: View {
    let model: MuseumModel
    let look: Remix.Look?
    @State private var stills: [Still] = []
    @State private var isDrawn = false

    var body: some View {
        HStack(spacing: 10) {
            ForEach(stills.indices, id: \.self) { index in
                Image(decorative: stills[index].image, scale: 1).resizable().scaledToFit().padding(8)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .background(Color(white: 0.56), in: .rect(cornerRadius: 10, style: .continuous))
            }
            if stills.isEmpty {
                if isDrawn {
                    Text("This game's pictures can't be shown in advance.").font(.old(13)).foregroundStyle(Gloss.inkSoft).frame(maxWidth: .infinity)
                } else { ProgressView().frame(maxWidth: .infinity) }
            }
        }
        .frame(height: 120)
        .accessibilityElement()
        .accessibilityLabel(stills.isEmpty && isDrawn ? "This game's pictures can't be shown in advance" : "Some of the game's pictures in this look")
        .accessibilityIdentifier("remix-samples")
        .task(id: look) {
            var new: [Still] = []
            for one in model.museum?.samples(3) ?? [] {
                if let still = await model.pictures.remixed(model.original(one), one.best, look, longest: 320) { new.append(still) }
                if Task.isCancelled { return }
            }
            stills = new
            isDrawn = true
        }
    }
}

private struct RemixStudio: View {
    let model: MuseumModel
    let museum: GameMuseum
    @Binding var recipe: Remix
    @State private var query = ""
    @State private var player = SoundPlayer()
    private var files: [Exhibit] {
        var paths = Set<String>()
        return (museum.picturesToMix + museum.all(.song) + museum.all(.sound)).filter {
            $0.canChange && (query.isEmpty || $0.best.path.localizedCaseInsensitiveContains(query) || $0.title.localizedCaseInsensitiveContains(query)) && paths.insert($0.best.path).inserted
        }
    }
    var body: some View {
        List {
            Section {
                Text("Compare originals with the current mod. Lock a file to keep the original on the next mix. Reroll cycles through compatible alternatives when available. Sprite sheets stay together.")
            }
            ForEach(files) { item in
                let path = item.best.path
                Section {
                    if item.kind == .song || item.kind == .sound {
                        Button("Play original") { player.play("original", model.originalSound(item)) }
                        Button("Play current") { player.play("current", model.sound(item)) }
                    } else {
                        HStack {
                            StudioImage(model: model, item: item, original: true)
                            StudioImage(model: model, item: item, original: false)
                        }
                    }
                    Toggle("Keep original", isOn: Binding(get: { recipe.locked.contains(path) }, set: { keep in
                        if keep { recipe.locked.insert(path) } else { recipe.locked.remove(path) }
                    }))
                    if item.best.figure == nil && !recipe.locked.contains(path) {
                        Button("Reroll · \(recipe.rolls[path] ?? 0)") { recipe.rolls[path] = ((recipe.rolls[path] ?? 0) % 6) + 1 }
                    }
                } header: { Text(path).textCase(nil) }
            }
        }.navigationTitle("Remix Studio").searchable(text: $query).onDisappear { player.stop() }
    }
}

struct StudioImage: View {
    let model: MuseumModel
    let item: Exhibit
    let original: Bool
    @State private var image: Still?
    var body: some View {
        VStack {
            if let image { Image(decorative: image.image, scale: 1).resizable().scaledToFit() }
            else { Image(systemName: "photo") }
            Text(original ? "Original" : "Current").font(.caption)
        }.frame(maxWidth: .infinity).frame(height: 110)
        .task(id: item.id) {
            image = await model.pictures.picture(original ? model.original(item) : model.file(item), item.best, longest: 240)
        }
    }
}
