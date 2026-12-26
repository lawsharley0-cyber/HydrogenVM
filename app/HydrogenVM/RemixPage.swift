import SwiftUI

/// "Remix": the app changes all of a game's pictures by itself, or mixes up its sounds. What comes out is a mod.
struct RemixPage: View {
    let model: MuseumModel
    @Environment(\.dismiss) private var dismiss
    @State private var chosen: Remix
    @State private var progress: RemixProgress?
    @State private var problem: String?
    @State private var isDone = false

    init(model: MuseumModel) {
        self.model = model
        _chosen = State(initialValue: model.remix ?? Remix(look: Self.hasPictures(model) ? .night : nil))
    }

    private static func hasPictures(_ model: MuseumModel) -> Bool { [Exhibit.Kind.picture, .figure].contains { !(model.museum?.all($0).isEmpty ?? true) } }
    private var hasPictures: Bool { Self.hasPictures(model) }
    private var hasSounds: Bool { [Exhibit.Kind.sound, .song].contains { (model.museum?.all($0).count ?? 0) > 1 } }

    /// Without what this game has nothing of.
    private var wanted: Remix { Remix(look: hasPictures ? chosen.look : nil, mixedSounds: hasSounds && chosen.mixedSounds) }

    var body: some View {
        NavigationStack {
            List {
                if hasPictures {
                    Section { Samples(model: model, look: chosen.look) }
                        .listRowInsets(EdgeInsets()).listRowBackground(Color.clear)
                    looks
                }
                if hasSounds { sounds }
                make
            }
            .glossList()
            .navigationTitle("Remix")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Done") { dismiss() }.disabled(progress != nil) } }
        }
        .interactiveDismissDisabled(progress != nil)
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(problem ?? "") }
        .alert("The remix is ready", isPresented: $isDone) {
            Button("OK", role: .cancel) { dismiss() }
        } message: {
            Text("Play \(model.app.title) to see it. It is a mod, so you can switch it off under Mods, and your normal save stays as it is.")
        }
    }

    private var looks: some View {
        Section("Pictures") {
            ForEach([nil] + Remix.Look.allCases.map(Optional.some), id: \.self) { look in
                Button { chosen.look = look } label: {
                    HStack {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(look?.title ?? "As they are").foregroundStyle(Gloss.ink)
                            if let look { Text(look.detail).font(.footnote).foregroundStyle(Gloss.inkSoft) }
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

    private var sounds: some View {
        Section {
            Toggle("Mix up all sounds", isOn: $chosen.mixedSounds).accessibilityIdentifier("remix-sounds")
        } header: {
            Text("Sounds")
        } footer: {
            Text("Every sound is heard in the place of another. Songs only change places with songs.")
        }
        .disabled(progress != nil)
        .listRowBackground(Gloss.card)
    }

    private var make: some View {
        Section {
            if let progress {
                TimelineView(.periodic(from: .now, by: 0.2)) { _ in
                    ProgressView(value: progress.value) { Text("Remixing…").foregroundStyle(Gloss.ink) }
                }
                Button("Stop", role: .destructive) { progress.cancel() }.accessibilityIdentifier("remix-stop")
            } else {
                Button(model.remix == nil ? "Make the remix" : "Make it again", systemImage: "wand.and.stars") { start(wanted) }
                    .fontWeight(.semibold)
                    .disabled(wanted.isNothing || (wanted == model.remix && !wanted.mixedSounds))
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

    private func start(_ remix: Remix) {
        let progress = RemixProgress()
        self.progress = progress
        Task {
            // A phone that locks would stop in the middle.
            UIApplication.shared.isIdleTimerDisabled = true
            let failure = await model.make(remix, telling: progress)
            UIApplication.shared.isIdleTimerDisabled = false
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
                    Text("This game's pictures can't be shown in advance.").font(.footnote).foregroundStyle(Gloss.inkSoft).frame(maxWidth: .infinity)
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
