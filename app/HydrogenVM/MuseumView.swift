import SwiftUI

/// "Game museum": the pictures, figures, sounds and songs in a game's own files, to look at and listen to. A tap on one
/// leads to the workshop, where the player puts in something of their own (Workshop.swift).
struct MuseumView: View {
    let app: InstalledApp
    @State private var model: MuseumModel
    @State private var player = SoundPlayer()
    @State private var kind: Exhibit.Kind?
    @State private var query = ""
    @State private var opened: Exhibit?
    @State private var remixing = false

    init(app: InstalledApp) {
        self.app = app
        _model = State(initialValue: MuseumModel(app: app))
    }

    var body: some View {
        Group {
            if let museum = model.museum {
                if museum.isEmpty { empty(museum) } else { rooms(museum) }
            } else {
                ProgressView("Looking through the game…").frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .background { LinenBackground().ignoresSafeArea() }
        .navigationTitle("Game museum")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            if let museum = model.museum, !museum.isEmpty {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Remix", systemImage: "wand.and.stars") { player.stop(); remixing = true }
                        .accessibilityIdentifier("museum-remix")
                }
            }
        }
        .task { await model.load() }
        .onAppear { Task { await model.reload() } }
        .onDisappear { player.stop() }
        .sheet(item: $opened) { exhibit in
            switch exhibit.kind {
            case .picture, .figure: PicturePage(exhibit: exhibit, model: model)
            case .sound, .song: SoundPage(exhibit: exhibit, model: model)
            }
        }
        .sheet(isPresented: $remixing) { RemixPage(model: model) }
    }

    private func empty(_ museum: GameMuseum) -> some View {
        ContentUnavailableView {
            Label("Nothing to show", systemImage: "building.columns")
        } description: {
            Text(museum.isUnity ? Self.unity : "This game keeps its pictures and sounds in files of its own kind, which can't be opened here.")
        }
    }
    private static let unity = "This game was made with Unity, which packs pictures and sounds into a few large files. Those can't be opened here yet."

    // MARK: Rooms

    private static func title(_ kind: Exhibit.Kind) -> String {
        switch kind {
        case .picture: "Pictures"
        case .figure: "Figures"
        case .sound: "Sounds"
        case .song: "Songs"
        }
    }

    /// The room the player is in: figures first, as that is what games are full of.
    private func room(_ museum: GameMuseum) -> Exhibit.Kind {
        if let kind, !museum.all(kind).isEmpty { return kind }
        return [.figure, .picture, .song, .sound].first { !museum.all($0).isEmpty } ?? .picture
    }

    private func shown(_ museum: GameMuseum) -> [Exhibit] {
        let all = museum.all(room(museum)), words = query.lowercased().split(separator: " ")
        guard !words.isEmpty else { return all }
        return all.filter { one in
            let text = (one.title + " " + one.best.path).lowercased()
            return words.allSatisfy { text.contains($0) }
        }
    }

    private func rooms(_ museum: GameMuseum) -> some View {
        let room = room(museum), exhibits = shown(museum)
        return VStack(spacing: 0) {
            Picker("Show", selection: Binding(get: { room }, set: { kind = $0; player.stop() })) {
                ForEach(Exhibit.Kind.allCases.filter { !museum.all($0).isEmpty }, id: \.self) { kind in
                    Text(Self.title(kind)).tag(kind)
                }
            }
            .pickerStyle(.segmented)
            .padding(.horizontal, 16).padding(.vertical, 10)
            .accessibilityIdentifier("museum-rooms")
            if exhibits.isEmpty {
                ContentUnavailableView.search(text: query)
            } else if room == .sound || room == .song {
                sounds(exhibits, room: room)
            } else {
                gallery(exhibits, museum: museum)
            }
        }
        .searchable(text: $query, prompt: "Find by name")
    }

    private func gallery(_ exhibits: [Exhibit], museum: GameMuseum) -> some View {
        ScrollView {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 96), spacing: 10)], spacing: 14) {
                ForEach(exhibits) { exhibit in
                    Button { opened = exhibit } label: { PictureTile(exhibit: exhibit, model: model) }
                        .buttonStyle(.plain)
                        .accessibilityLabel(exhibit.title + (model.isMine(exhibit) ? ", yours" : ""))
                        .accessibilityIdentifier("museum-\(exhibit.title)")
                }
            }
            .padding(.horizontal, 16).padding(.top, 4)
            footer(exhibits.count, museum: museum)
        }
    }

    private func sounds(_ exhibits: [Exhibit], room: Exhibit.Kind) -> some View {
        List {
            Section {
                Button {
                    player.isPlayingAll ? player.stop() : player.play(exhibits.map { ($0.id, model.file($0)) })
                } label: {
                    Label(player.isPlayingAll ? "Stop" : "Play all", systemImage: player.isPlayingAll ? "stop.fill" : "play.fill")
                }
                .accessibilityIdentifier("museum-play-all")
            }
            .listRowBackground(Gloss.card)
            Section {
                ForEach(exhibits) { exhibit in
                    SoundRow(exhibit: exhibit, isMine: model.isMine(exhibit), isPlaying: player.playing == exhibit.id, hasFailed: player.failed == exhibit.id,
                             play: { player.playing == exhibit.id ? player.stop() : player.play(exhibit.id, model.file(exhibit)) },
                             open: { player.stop(); opened = exhibit })
                }
            } footer: {
                Text("\(exhibits.count) \(room == .song ? "songs" : "sounds"). \(Self.changeNote)")
            }
            .listRowBackground(Gloss.card)
        }
        .glossList()
    }

    private static let changeNote = "Tap one to put in something of your own. The game itself is never changed: what you make is a mod, so you can switch it off."

    private func footer(_ count: Int, museum: GameMuseum) -> some View {
        VStack(spacing: 8) {
            Text("\(count) in this room. \(Self.changeNote)")
            if museum.isUnity { Text("\(Self.unity) What you see lies beside them.") }
        }
        .font(.footnote).foregroundStyle(Gloss.inkSoft).multilineTextAlignment(.center)
        .padding(.horizontal, 24).padding(.vertical, 20)
    }
}

// MARK: Pieces

/// A mark on what the player has put there.
struct YoursBadge: View {
    var body: some View {
        Text("Yours").font(.caption2.weight(.bold)).foregroundStyle(.white)
            .padding(.horizontal, 6).padding(.vertical, 2).background(Gloss.link, in: .capsule)
    }
}

private struct PictureTile: View {
    let exhibit: Exhibit
    let model: MuseumModel
    @State private var still: Still?
    @State private var isMissing = false

    var body: some View {
        VStack(spacing: 5) {
            ZStack {
                // Neither the white nor the black ones get lost on it.
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(LinearGradient(colors: [Color(white: 0.62), Color(white: 0.50)], startPoint: .top, endPoint: .bottom))
                if let still {
                    Image(decorative: still.image, scale: 1).resizable().scaledToFit()
                        // Never larger than one pixel for each point, or small ones turn into mud.
                        .frame(maxWidth: CGFloat(still.image.width), maxHeight: CGFloat(still.image.height))
                        .padding(7)
                } else if isMissing {
                    Image(systemName: "eye.slash").foregroundStyle(.white.opacity(0.7))
                }
            }
            .frame(height: 96)
            .overlay(alignment: .topTrailing) { if model.isMine(exhibit) { YoursBadge().padding(5) } }
            Text(exhibit.title).font(.caption).foregroundStyle(Gloss.ink).lineLimit(1)
        }
        .contentShape(.rect)
        .task(id: model.version) {
            let new = await model.pictures.picture(model.file(exhibit), exhibit.best, longest: 256)
            guard !Task.isCancelled else { return }
            still = new
            isMissing = new == nil
        }
    }
}

private struct SoundRow: View {
    let exhibit: Exhibit
    let isMine: Bool, isPlaying: Bool, hasFailed: Bool
    let play: () -> Void, open: () -> Void

    var body: some View {
        HStack(spacing: 12) {
            Button(action: play) {
                Image(systemName: isPlaying ? "stop.circle.fill" : "play.circle.fill").font(.title2).foregroundStyle(Gloss.link)
                    .frame(width: 40, height: 40).contentShape(.rect)
            }
            .buttonStyle(.borderless)
            .accessibilityLabel(isPlaying ? "Stop" : "Play \(exhibit.title)")
            .accessibilityIdentifier("museum-play-\(exhibit.title)")
            Button(action: open) {
                HStack {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(exhibit.title).foregroundStyle(Gloss.ink).lineLimit(1)
                        Text(hasFailed ? "This one can't be played here" : Self.length(exhibit)).font(.footnote).foregroundStyle(hasFailed ? Gloss.warn : Gloss.inkSoft)
                    }
                    Spacer(minLength: 0)
                    if isMine { YoursBadge() }
                    Image(systemName: "chevron.right").font(.footnote.weight(.semibold)).foregroundStyle(Gloss.chevron)
                }
                .contentShape(.rect)
            }
            .buttonStyle(.borderless)
            .accessibilityIdentifier("museum-\(exhibit.title)")
        }
    }

    /// "0:04 · MP3"
    private static func length(_ exhibit: Exhibit) -> String {
        let kind = (exhibit.best.path as NSString).pathExtension.uppercased()
        guard let seconds = exhibit.seconds, seconds.isFinite, seconds > 0 else { return kind }
        return (seconds < 1 ? "under a second" : Duration.seconds(seconds.rounded()).formatted(.time(pattern: .minuteSecond))) + " · " + kind
    }
}
