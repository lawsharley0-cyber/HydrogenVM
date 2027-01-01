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
    @State private var captured = false
    @State private var category = "All"
    @State private var audioGroup = "All"
    @State private var soundsCaptured = false
    @State private var showingModels = false
    @AppStorage private var autoCollect: Bool
    @State private var galleryHunter: PictureHunter
    /// The player came for Remix: it opens by itself, once there is something to remix.
    @State private var remixes: Bool

    init(app: InstalledApp, remixes: Bool = false) {
        self.app = app
        _autoCollect = AppStorage(wrappedValue: false, "museum.auto." + app.info.bundleIdentifier)
        _galleryHunter = State(initialValue: PictureHunter(game: app.info.bundleIdentifier))
        _model = State(initialValue: MuseumModel(app: app))
        _remixes = State(initialValue: remixes)
    }

    var body: some View {
        Group {
            if let museum = model.museum {
                if museum.isEmpty { empty(museum) } else { rooms(museum) }
            } else {
                ProgressView("Looking through the game…").frame(maxWidth: .infinity, maxHeight: .infinity).onGround()
            }
        }
        .safeAreaInset(edge: .bottom) {
            HStack {
                Button("Captured textures", systemImage: "photo.stack") { player.stop(); captured = true }
                    .accessibilityIdentifier("museum-captured")
                Button("Captured sounds", systemImage: "waveform") { player.stop(); soundsCaptured = true }
            }
                .buttonStyle(GlossButtonStyle(kind: .blue, height: 40))
                .padding(.horizontal, 16).padding(.vertical, 6)
        }
        .sheet(isPresented: $showingModels) { ModelShelf(bundle: app.bundleDir) }
        .sheet(isPresented: $soundsCaptured) { ClipLibrary(game: app.info.bundleIdentifier) }
        .sheet(isPresented: $captured) { CatchPage(hunter: galleryHunter) { captured = false } }
        .background { GroundView(.stripes) }
        .backName()
        .environment(\.ground, .stripes)
        .navigationTitle(model.isWorking ? "Working…" : "Game museum")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .topBarLeading) {
                Menu {
                    Button("3D models", systemImage: "cube") { showingModels = true }
                    Button("Deep scan", systemImage: "magnifyingglass") { Task { await model.deepScan() } }
                        .disabled(model.museum == nil || model.isWorking)
                    Toggle("Collect during play", isOn: $autoCollect)
                    Text("Collect individual sound effects as they play and save loaded textures on pause. Up to 64 MB of audio and 128 MB of pictures.")
                } label: { Image(systemName: "waveform.badge.magnifyingglass") }
                .accessibilityLabel("Asset discovery")
            }
            if let museum = model.museum, !museum.isEmpty {
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Remix", systemImage: "wand.and.stars") { player.stop(); remixing = true }.labelStyle(.titleAndIcon).barButton()
                        .accessibilityIdentifier("museum-remix")
                }
            }
        }
        .task {
            await model.load()
            guard remixes, let museum = model.museum else { return }
            remixes = false
            remixing = !museum.isEmpty
        }
        .onAppear { Task { await model.reload() } }
        .onDisappear { player.stop(); model.close() }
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
            Text(museum.unread > 0 ? Self.unread(museum, isAlone: true) : "This game keeps its pictures and sounds in files of its own kind, which can't be opened here.")
        }
        .onGround()
    }
    private static func unread(_ museum: GameMuseum, isAlone: Bool = false) -> String {
        "\(museum.unread == 1 ? "One \(isAlone ? "" : "more ")sound is" : "\(museum.unread) \(isAlone ? "" : "more ")sounds are") in this game, but packed in a way that can't be opened here yet."
    }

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
        let all = museum.all(room(museum)).filter { one in
            if one.kind == .sound || one.kind == .song {
                let group = ["voice": "Dialogue", "music": "Music", "ambient": "Ambience"][Remix.role(one) ?? ""] ?? "Effects"
                return audioGroup == "All" || audioGroup == group
            }
            if category == "All" { return true }
            switch Remix.role(one) {
            case "character": return category == "Characters"
            case "interface": return category == "Interface"
            case "terrain", "tree", "structure", "background": return category == "Environment"
            default: return category == "Other"
            }
        }
        let words = query.lowercased().split(separator: " ")
        guard !words.isEmpty else { return all }
        return all.filter { one in
            let text = (one.title + " " + one.best.path).lowercased()   // in a pack, all of it is found by the pack's name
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
            if room == .picture || room == .figure {
                Picker("Subject", selection: $category) {
                    ForEach(["All","Characters","Environment","Interface","Other"], id: \.self) { Text($0) }
                }.pickerStyle(.menu)
            }
            if room == .song || room == .sound {
                Picker("Type", selection: $audioGroup) {
                    ForEach(["All","Music","Dialogue","Effects","Ambience"], id: \.self) { Text($0) }
                }.pickerStyle(.menu)
            }
            if exhibits.isEmpty {
                ContentUnavailableView.search(text: query).onGround()
            } else if room == .sound || room == .song {
                sounds(exhibits, room: room, museum: museum)
            } else {
                gallery(exhibits)
            }
        }
        .glossSearch($query, "Find by name")
    }

    private func gallery(_ exhibits: [Exhibit]) -> some View {
        ScrollView {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 96), spacing: 12)], spacing: 16) {
                ForEach(exhibits) { exhibit in
                    Button { opened = exhibit } label: { PictureTile(exhibit: exhibit, model: model) }
                        .buttonStyle(.plain)
                        .accessibilityLabel(exhibit.title + (model.isMine(exhibit) ? ", yours" : ""))
                        .accessibilityIdentifier("museum-\(exhibit.title)")
                }
            }
            .padding(.horizontal, 16).padding(.top, 4)
            footer(exhibits.count)
        }
    }

    private func sounds(_ exhibits: [Exhibit], room: Exhibit.Kind, museum: GameMuseum) -> some View {
        List {
            GlossSection {
                Button {
                    player.isPlayingAll ? player.stop() : player.play(exhibits.map { ($0.id, model.sound($0)) })
                } label: {
                    Label(player.isPlayingAll ? "Stop" : "Play all", systemImage: player.isPlayingAll ? "stop.fill" : "play.fill")
                }
                .accessibilityIdentifier("museum-play-all")
            }
            .listRowBackground(Gloss.card)
            GlossSection {
                ForEach(exhibits) { exhibit in
                    SoundRow(exhibit: exhibit, isMine: model.isMine(exhibit), isPlaying: player.playing == exhibit.id, hasFailed: player.failed == exhibit.id,
                             play: { player.playing == exhibit.id ? player.stop() : player.play(exhibit.id, model.sound(exhibit)) },
                             open: { player.stop(); opened = exhibit })
                }
            } footer: {
                Text("\(exhibits.count) \(room == .song ? "songs" : "sounds"). \(Self.changeNote)" + (museum.unread > 0 ? "\n\n" + Self.unread(museum) : ""))
            }
            .listRowBackground(Gloss.card)
        }
        .glossList(.stripes)
    }

    private static let changeNote = "Tap one to put in something of your own. The game itself is never changed: what you make is a mod, so you can switch it off."

    private func footer(_ count: Int) -> some View {
        VStack(spacing: 8) {
            Text("\(count) in this room. \(Self.changeNote)")
        }
        .font(.old(14)).foregroundStyle(Gloss.groundInk).multilineTextAlignment(.center)
        .onGround()
        .padding(.horizontal, 24).padding(.vertical, 20)
    }
}

// MARK: Pieces

/// A mark on what the player has put there.
struct YoursBadge: View {
    var body: some View {
        Text("Yours").font(.old(11, .bold)).foregroundStyle(.white)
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
                LinearGradient(colors: [Color(white: 0.64), Color(white: 0.54)], startPoint: .top, endPoint: .bottom)
                if let still {
                    Image(decorative: still.image, scale: 1).resizable().scaledToFit()
                        // Never larger than one pixel for each point, or small ones turn into mud.
                        .frame(maxWidth: CGFloat(still.image.width), maxHeight: CGFloat(still.image.height))
                        .padding(12)
                } else if isMissing {
                    Image(systemName: "eye.slash").foregroundStyle(.white.opacity(0.7))
                }
            }
            .frame(height: 100)
            .overlay { GoldenFrame() }
            .shadow(color: .black.opacity(0.55), radius: 3, x: 0, y: 3)
            .overlay(alignment: .topTrailing) { if model.isMine(exhibit) { YoursBadge().padding(9) } }
            NamePlate(text: exhibit.title)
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

/// Around every picture of the museum.
private struct GoldenFrame: View {
    var body: some View {
        ZStack {
            Rectangle().strokeBorder(LinearGradient(colors: [Color(red: 0.95, green: 0.85, blue: 0.55), Color(red: 0.70, green: 0.53, blue: 0.20), Color(red: 0.90, green: 0.76, blue: 0.42), Color(red: 0.56, green: 0.40, blue: 0.13)],
                                                    startPoint: .topLeading, endPoint: .bottomTrailing), lineWidth: 6)
            Rectangle().strokeBorder(Color(red: 0.35, green: 0.24, blue: 0.07), lineWidth: 0.5)
            Rectangle().inset(by: 6).strokeBorder(.black.opacity(0.45), lineWidth: 1)
        }
        .allowsHitTesting(false)
    }
}

/// The small brass plate under it.
private struct NamePlate: View {
    let text: String
    var body: some View {
        Text(text).font(.old(fixed: 11, .bold)).foregroundStyle(Color(red: 0.25, green: 0.17, blue: 0.04)).lineLimit(1)
            .shadow(color: .white.opacity(0.5), radius: 0, x: 0, y: 1)
            .padding(.horizontal, 7).padding(.vertical, 3)
            .background {
                RoundedRectangle(cornerRadius: 2)
                    .fill(LinearGradient(colors: [Color(red: 0.96, green: 0.87, blue: 0.60), Color(red: 0.78, green: 0.63, blue: 0.30)], startPoint: .top, endPoint: .bottom))
                    .overlay { RoundedRectangle(cornerRadius: 2).strokeBorder(Color(red: 0.42, green: 0.30, blue: 0.09), lineWidth: 0.5) }
                    .shadow(color: .black.opacity(0.4), radius: 1, x: 0, y: 1)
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
                        Text(hasFailed ? "This one can't be played here" : Self.length(exhibit)).font(.old(13)).foregroundStyle(hasFailed ? Gloss.warn : Gloss.inkSoft)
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
        let kind = exhibit.best.fileKind.uppercased()
        guard let seconds = exhibit.seconds, seconds.isFinite, seconds > 0 else { return kind }
        return (seconds < 1 ? "under a second" : Duration.seconds(seconds.rounded()).formatted(.time(pattern: .minuteSecond))) + " · " + kind
    }
}

private struct ClipLibrary: View {
    let game: String
    @Environment(\.dismiss) private var dismiss
    @State private var player = SoundPlayer()
    @State private var files: [URL] = []
    @State private var clearing = false
    var body: some View {
        NavigationStack {
            List {
                Section {
                    ForEach(files, id: \.self) { file in
                        let key = file.lastPathComponent
                        Button {
                            if player.playing == key { player.stop() }
                            else { player.play(key, SoundSource(file: file, part: nil)) }
                        } label: {
                            Label("Clip " + String(key.prefix(10)), systemImage: player.playing == key ? "stop.fill" : "play.fill")
                        }
                    }
                } footer: {
                    Text("Turn on Collect during play in Asset discovery. Individual decoded clips are saved locally. Streamed or pre-mixed audio may be unavailable.")
                }
                if !files.isEmpty { Button("Clear clips", role: .destructive) { clearing = true } }
            }
            .navigationTitle("Captured sounds")
            .toolbar { Button("Done") { dismiss() } }
            .task { files = MuseumClips.files(game) }
            .onDisappear { player.stop() }
            .confirmationDialog("Remove all captured clips?", isPresented: $clearing) {
                Button("Remove", role: .destructive) {
                    player.stop()
                    for file in files { try? FileManager.default.removeItem(at: file) }
                    files = MuseumClips.files(game)
                }
            }
        }
    }
}

private struct ModelShelf: View {
    let bundle: URL
    @Environment(\.dismiss) private var dismiss
    @State private var files: [String]?
    var body: some View {
        NavigationStack {
            List {
                if let files {
                    if files.isEmpty { Text("No loose Wavefront OBJ files up to 8 MB were found.") }
                    ForEach(files, id: \.self) { name in
                        NavigationLink(name) { MeshViewer(file: bundle.appendingPathComponent(name)) }
                    }
                } else { ProgressView("Finding models") }
            }
            .navigationTitle("3D models")
            .toolbar { Button("Done") { dismiss() } }
            .task {
                let root = bundle
                files = await Task.detached(priority: .utility) {
                    var result: [String] = []
                    FolderWalk.files(below: root) { path, info in
                        if path.lowercased().hasSuffix(".obj"), let size = (info[.size] as? NSNumber)?.intValue,
                           size <= MuseumMesh.byteLimit { result.append(path) }
                    }
                    return result.sorted()
                }.value
            }
        }
    }
}

private struct MeshViewer: View {
    let file: URL
    @State private var mesh: MuseumMesh?
    @State private var loaded = false
    @State private var turn = CGSize.zero
    @GestureState private var drag = CGSize.zero
    @State private var zoom = 1.0
    var body: some View {
        VStack {
            if let mesh {
                let yaw = (turn.width + drag.width) / 100.0
                let pitch = (turn.height + drag.height) / 100.0
                Canvas { context, size in
                    let scale = Double(min(size.width, size.height)) * zoom * 0.7
                    let cx = cos(Double(yaw)), sx = sin(Double(yaw))
                    let cy = cos(Double(pitch)), sy = sin(Double(pitch))
                    let points = mesh.vertices.map { p -> CGPoint in
                        let x = p.x * cx + p.z * sx
                        let z = p.z * cx - p.x * sx
                        let y = p.y * cy - z * sy
                        return CGPoint(x: Double(size.width) / 2 + x * scale, y: Double(size.height) / 2 - y * scale)
                    }
                    var lines = Path()
                    for t in mesh.faces {
                        lines.move(to: points[t.a])
                        lines.addLine(to: points[t.b])
                        lines.addLine(to: points[t.c])
                        lines.closeSubpath()
                    }
                    context.stroke(lines, with: .color(.cyan.opacity(0.8)), lineWidth: 0.65)
                }.background(Color.black).clipped().contentShape(.rect)
                .gesture(DragGesture().updating($drag) { value, state, _ in state = value.translation }
                    .onEnded { value in turn.width += value.translation.width; turn.height += value.translation.height })
                Text("\(mesh.vertices.count) vertices · \(mesh.faces.count) triangles")
                Slider(value: $zoom, in: 0.3...4).accessibilityLabel("Zoom")
                Button("Reset view") { turn = .zero; zoom = 1 }
            } else if loaded { Text("Unsupported or incomplete OBJ geometry.") }
            else { ProgressView() }
        }.padding().navigationTitle(file.lastPathComponent)
        .task {
            let url = file
            mesh = await Task.detached(priority: .utility) {
                (try? Data(contentsOf: url, options: .mappedIfSafe)).flatMap { MuseumMesh($0) }
            }.value
            loaded = true
        }
    }
}
