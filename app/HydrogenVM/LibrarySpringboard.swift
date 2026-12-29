import SwiftUI

/// The library as an iPhone OS 6 Home screen: glossy icons in rows on a wallpaper, a red badge on what can't run here, a
/// blue dot on what is new, and a glass shelf with the games played last (the old dock).

/// The games played most recently, newest first, kept as bundle ids one per line in
/// `@AppStorage(RecentlyPlayed.key)` so the shelf redraws when a game starts.
enum RecentlyPlayed {
    static let key = "library.recentlyPlayed"

    /// `raw` with `id` moved to the front (added if new).
    static func noted(_ id: String, in raw: String) -> String {
        var ids = raw.split(separator: "\n").map(String.init).filter { $0 != id }
        ids.insert(id, at: 0)
        return ids.joined(separator: "\n")
    }

    /// Keep only installed, launchable games. Older versions kept eight IDs.
    static func apps(_ raw: String, from apps: [InstalledApp]) -> [InstalledApp] {
        var installed = Dictionary(apps.map { ($0.info.bundleIdentifier, $0) }, uniquingKeysWith: { first, _ in first })
        return raw.split(separator: "\n").compactMap { installed.removeValue(forKey: String($0)) }
    }
}

/// White words on a wallpaper, whatever it shows.
private struct IconName: View {
    let text: String
    var body: some View {
        Text(text).font(.old(fixed: 12, .bold)).foregroundStyle(.white)
            .shadow(color: .black.opacity(0.9), radius: 1, x: 0, y: 1)
            .shadow(color: .black.opacity(0.5), radius: 3, x: 0, y: 1)
            .lineLimit(1).minimumScaleFactor(0.82).truncationMode(.tail)
    }
}

/// The red badge of a game that can't run here.
private struct IconBadge: View {
    var size: CGFloat = 23
    var body: some View {
        Text("!").font(.old(fixed: size * 0.66, .bold)).foregroundStyle(.white)
            .frame(width: size, height: size)
            .background {
                Circle().fill(LinearGradient(stops: [.init(color: Color(red: 0.96, green: 0.55, blue: 0.53), location: 0), .init(color: Color(red: 0.86, green: 0.16, blue: 0.14), location: 0.5),
                                                     .init(color: Color(red: 0.74, green: 0.03, blue: 0.03), location: 0.5), .init(color: Color(red: 0.84, green: 0.10, blue: 0.10), location: 1)],
                                             startPoint: .top, endPoint: .bottom))
            }
            .overlay { Circle().strokeBorder(.white, lineWidth: size * 0.09) }
            .shadow(color: .black.opacity(0.6), radius: 1.5, x: 0, y: 1.5)
    }
}

/// One Home-screen icon: the game's icon, what there is to know about it on its corner, and its name under it.
struct LibraryTile: View {
    let app: InstalledApp
    var iconSize: CGFloat = 60
    /// Never played.
    var isNew = false

    var body: some View {
        let status = AppRow.status(app.info)
        VStack(spacing: 5) {
            GlossIcon(path: app.info.iconPath, title: app.title, size: iconSize)
                .overlay(alignment: .topLeading) {
                    if ImprovementPackStore.active?.games[app.info.bundleIdentifier] != nil {
                        Image(systemName: "shippingbox.circle.fill").foregroundStyle(.white, .green)
                            .accessibilityLabel("Pack available").offset(x: -4, y: -4)
                    }
                }
                .overlay(alignment: .bottomTrailing) {
                    if isNew && app.info.runnable {
                        Circle().fill(.blue.gradient).frame(width: 9, height: 9)
                            .overlay { Circle().stroke(.white, lineWidth: 1) }.shadow(radius: 1)
                            .offset(x: 1, y: 1)
                    }
                }
                .overlay(alignment: .topTrailing) { if !app.info.runnable { IconBadge().offset(x: 9, y: -9) } }
            IconName(text: app.title).frame(maxWidth: iconSize + 20)
        }
        .frame(maxWidth: .infinity, minHeight: iconSize + 24)
        .contentShape(.rect)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("\(app.title), \(status.text)")
        .accessibilityValue(isNew && app.info.runnable ? "New" : "")
        .accessibilityAddTraits(.isButton)
    }
}

/// A fixed dock. Before the first launch the play menu offers installed games.
struct HomeDock: View {
    let games: [InstalledApp]
    let recent: [InstalledApp]
    let play: (InstalledApp) -> Void
    let add, diary, settings, music: () -> Void
    @Environment(DeviceDesk.self) private var desk
    @Environment(\.verticalSizeClass) private var verticalSize
    @ScaledMetric private var standardSize: CGFloat = 64

    var body: some View {
        HStack(spacing: 0) {
            Button(action: add) { tile("Import", "plus", .green, Color(red: 0.04, green: 0.56, blue: 0.06)) }
                .frame(maxWidth: recent.isEmpty ? .infinity : tileSize + 20)
                .accessibilityIdentifier("dock-import")
            if recent.isEmpty {
                Button(action: diary) { tile("Play Diary", "book.fill", .cyan, .blue) }
                    .accessibilityIdentifier("library-diary")
                if games.isEmpty {
                    Button(action: music) { tile("Music", "music.note", .orange, .red) }
                } else {
                    Menu {
                        ForEach(games) { game in Button(game.title) { play(game) } }
                    } label: { tile("Play", "play.fill", .orange, .red) }
                    .accessibilityIdentifier("dock-play")
                }
            } else {
                ScrollView(.horizontal) {
                    LazyHStack(spacing: 0) {
                        ForEach(recent) { game in
                            Button { play(game) } label: {
                                VStack(spacing: 4) {
                                    GlossIcon(path: game.info.iconPath, title: game.title, size: tileSize)
                                    IconName(text: game.title)
                                }.frame(maxWidth: .infinity).contentShape(.rect)
                            }
                            .containerRelativeFrame(.horizontal, count: 2, spacing: 0)
                            .accessibilityLabel("Play " + game.title)
                            .accessibilityIdentifier("recent-" + game.info.bundleIdentifier)
                        }
                    }.scrollTargetLayout()
                }
                .scrollTargetBehavior(.viewAligned)
                .scrollIndicators(.hidden)
                .frame(height: tileSize + 20)
                .frame(maxWidth: .infinity)
                .id(recent.first?.id)
            }
            Button(action: settings) { tile("Settings", "gearshape.fill", Color(white: 0.72), Color(white: 0.21)) }
                .frame(maxWidth: recent.isEmpty ? .infinity : tileSize + 20)
                .accessibilityIdentifier("dock-settings")
        }
        .buttonStyle(.plain)
        .padding(.horizontal, 6)
        .padding(.bottom, 5)
        .background(alignment: .bottom) { GlassShelf().allowsHitTesting(false).frame(height: verticalSize == .compact ? 36 : 49) }
        .accessibilityElement(children: .contain)
    }

    private var tileSize: CGFloat { verticalSize == .compact ? 40 : min(62, standardSize) }

    private func tile(_ title: String, _ symbol: String, _ top: Color, _ bottom: Color) -> some View {
        let size = tileSize
        let shape = RoundedRectangle(cornerRadius: size * 0.21, style: .continuous)
        let stock = shape.fill(LinearGradient(colors: [top, bottom], startPoint: .top, endPoint: .bottom))
            .overlay {
                Image(systemName: symbol).font(.system(size: size * 0.58, weight: .bold))
                    .foregroundStyle(.white).shadow(color: .black.opacity(0.45), radius: 1, y: 2)
            }
            .overlay {
                Ellipse().fill(LinearGradient(colors: [.white.opacity(0.65), .white.opacity(0.1)],
                                              startPoint: .center, endPoint: .bottom))
                    .frame(width: size * 1.8, height: size * 1.5).offset(y: -size * 0.76)
            }
            .clipShape(shape)
            .overlay { shape.strokeBorder(.white.opacity(0.45), lineWidth: 0.8) }
            .frame(width: size, height: size)
        let icon = Group {
            if let app = DeskApp(rawValue: title.lowercased()), let image = desk.choices.icons[app] {
                Image(uiImage: image).resizable().scaledToFit().frame(width: size, height: size)
            } else { stock }
        }
        return VStack(spacing: 4) {
            icon.shadow(color: .black.opacity(0.65), radius: 2, y: 2)
                .overlay(alignment: .bottom) {
                    icon.scaleEffect(y: -1)
                        .mask(LinearGradient(colors: [.white.opacity(0.55), .clear], startPoint: .top, endPoint: .bottom)
                            .frame(height: 24).frame(maxHeight: .infinity, alignment: .top))
                        .offset(y: size + 2)
                        .allowsHitTesting(false)
                        .accessibilityHidden(true)
                }
            IconName(text: title)
        }
        .frame(maxWidth: .infinity)
        .contentShape(.rect)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(title)
    }
}

/// A pane of glass, seen from a little above: narrower at the back, with a bright edge in front.
private struct GlassShelf: View {
    private struct Pane: Shape {
        func path(in area: CGRect) -> Path {
            Path { path in
                path.move(to: CGPoint(x: area.minX + 20, y: area.minY))
                path.addLine(to: CGPoint(x: area.maxX - 20, y: area.minY))
                path.addLine(to: CGPoint(x: area.maxX, y: area.maxY))
                path.addLine(to: CGPoint(x: area.minX, y: area.maxY))
                path.closeSubpath()
            }
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            Pane().fill(LinearGradient(colors: [.white.opacity(0.20), .white.opacity(0.49), .white.opacity(0.31)], startPoint: .top, endPoint: .bottom))
                .overlay { Pane().stroke(.white.opacity(0.35), lineWidth: 0.5) }
            Rectangle().fill(LinearGradient(colors: [.white.opacity(0.85), .white.opacity(0.35)], startPoint: .top, endPoint: .bottom)).frame(height: 3)
        }
        .shadow(color: .black.opacity(0.4), radius: 3, x: 0, y: 1)
        .allowsHitTesting(false)
    }
}

struct HomeSpotlight: View {
    let library: [InstalledApp]
    let settings: () -> Void
    @State private var search = ""
    @State private var resources: [(InstalledApp, String)] = []
    @State private var scanning = false
    @State private var request: UUID?

    var body: some View {
        List {
            Section {
                TextField("Search games, tools and assets", text: $search)
                    .autocorrectionDisabled().textInputAutocapitalization(.never)
                if !search.isEmpty {
                    Button(scanning ? "Searching game files…" : "Look for matching assets") { scan() }
                        .disabled(scanning)
                }
            }
            if !resources.isEmpty {
                Section("Game files") {
                    ForEach(resources.indices, id: \.self) { i in
                        let entry = resources[i]
                        NavigationLink(value: LibraryRoute.museum(entry.0)) {
                            VStack(alignment: .leading) { Text(entry.1); Text(entry.0.title).font(.caption) }
                        }
                    }
                }
            }
            Section("Games") {
                ForEach(library.filter { search.isEmpty || $0.title.localizedCaseInsensitiveContains(search) || $0.info.bundleIdentifier.localizedCaseInsensitiveContains(search) }) { game in
                    NavigationLink(value: LibraryRoute.game(game)) {
                        Label(game.title, systemImage: "gamecontroller")
                    }
                    NavigationLink(value: LibraryRoute.files(game, game.save)) { Text(game.title + " · Files & Saves").font(.caption) }
                }
            }
            Section("Tools") {
                Button("Settings", action: settings)
                NavigationLink(value: LibraryRoute.diary) { Text("Play Diary") }
                NavigationLink("Compatibility Library") { CompatibilityLibrary() }
            }
        }.glossList()
        .onChange(of: search) { resources = []; request = nil; scanning = false }
        .onDisappear { request = nil; scanning = false }
    }

    private func scan() {
        let token = UUID(), term = search
        request = token
        scanning = true
        resources = []
        Task {
            for game in library {
                guard request == token, resources.count < 60 else { break }
                let bundle = game.bundleDir
                let names = await Task.detached(priority: .utility) {
                    let found = GameMuseum.look(in: bundle, with: .engine)
                    defer { HVMFinder.forget() }
                    let entries = Exhibit.Kind.allCases.flatMap { found.all($0) }
                    return Array(entries.lazy.filter {
                        $0.title.localizedCaseInsensitiveContains(term) || $0.best.path.localizedCaseInsensitiveContains(term)
                    }.prefix(8).map(\.title))
                }.value
                guard request == token else { return }
                resources += names.map { (game, $0) }
            }
            if request == token { scanning = false }
        }
    }
}

struct RearrangeMotion: ViewModifier {
    let active: Bool
    @Environment(\.accessibilityReduceMotion) private var reduce
    @State private var leaning = false
    func body(content: Content) -> some View {
        content.rotationEffect(.degrees(active && !reduce ? (leaning ? 1.8 : -1.8) : 0))
            .onChange(of: active, initial: true) { _, on in
                if on && !reduce {
                    withAnimation(.easeInOut(duration: 0.14).repeatForever(autoreverses: true)) { leaning = true }
                } else { leaning = false }
            }
    }
}
