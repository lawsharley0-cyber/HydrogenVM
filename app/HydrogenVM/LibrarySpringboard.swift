import SwiftUI

/// The library as an iPhone OS 6 Home screen: glossy icons in rows on a wallpaper, a red badge on what can't run here, a
/// blue ribbon on what is new, and a glass shelf with the games played last (the old dock).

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

/// "New" across the corner, until it is played for the first time.
private struct NewRibbon: View {
    let size: CGFloat
    var body: some View {
        Text("New").font(.old(fixed: size * 0.17, .bold)).foregroundStyle(.white).shadow(color: .black.opacity(0.5), radius: 0, y: -0.5)
            .frame(width: size, height: size * 0.23)
            .background(LinearGradient(colors: [Color(red: 0.45, green: 0.70, blue: 0.98), Color(red: 0.08, green: 0.33, blue: 0.80)], startPoint: .top, endPoint: .bottom))
            .shadow(color: .black.opacity(0.5), radius: 1, y: 1)
            .rotationEffect(.degrees(45)).offset(x: size * 0.30, y: size * 0.19)
            .frame(width: size, height: size, alignment: .top)
            .clipShape(RoundedRectangle(cornerRadius: size * 0.23))
            .accessibilityHidden(true)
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
                .overlay(alignment: .topTrailing) { if isNew && app.info.runnable { NewRibbon(size: iconSize) } }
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

/// Four things on a shelf of glass, as wide as the screen and down to its lower edge. The two in the middle are the games
/// played last, with more of them to the side.
struct HomeDock: View {
    let recent: [InstalledApp]
    let play: (InstalledApp) -> Void
    let add, diary, settings, music: () -> Void
    @Environment(\.verticalSizeClass) private var verticalSize

    private var size: CGFloat { verticalSize == .compact ? 44 : 60 }

    var body: some View {
        HStack(spacing: 0) {
            Button(action: add) { Standing(name: "Import", size: size) { ShortcutArt(kind: .add, size: size) } }
                .accessibilityIdentifier("dock-import")
            if recent.isEmpty {
                Button(action: diary) { Standing(name: "Play Diary", size: size) { ShortcutArt(kind: .diary, size: size) } }
                    .accessibilityIdentifier("library-diary")
                Button(action: music) { Standing(name: "Music", size: size) { DeskArt(app: .music, size: size) } }
            } else {
                ScrollView(.horizontal) {
                    LazyHStack(spacing: 0) {
                        ForEach(recent) { game in
                            Button { play(game) } label: { Standing(name: game.title, size: size) { GlossIcon(path: game.info.iconPath, title: game.title, size: size) } }
                                .containerRelativeFrame(.horizontal, count: 2, spacing: 0)
                                .accessibilityLabel("Play " + game.title)
                                .accessibilityIdentifier("recent-" + game.info.bundleIdentifier)
                        }
                    }.scrollTargetLayout()
                }
                .scrollTargetBehavior(.viewAligned).scrollIndicators(.hidden)
                .containerRelativeFrame(.horizontal) { width, _ in (width - 12) / 2 }
                .frame(height: size + 28)
                .id(recent.first?.id)
            }
            Button(action: settings) { Standing(name: "Settings", size: size) { DeskArt(app: .settings, size: size) } }
                .accessibilityIdentifier("dock-settings")
        }
        .buttonStyle(.plain)
        .padding(.horizontal, 6)
        .background { GlassShelf().padding(.top, size * 0.62).ignoresSafeArea(edges: .bottom) }
        .accessibilityElement(children: .contain)
    }
}

/// An icon that stands on the glass, with its mirror picture fading below it.
private struct Standing<Art: View>: View {
    let name: String
    let size: CGFloat
    @ViewBuilder let art: Art
    var body: some View {
        VStack(spacing: 6) {
            art.background(alignment: .top) {
                art.scaleEffect(y: -1)
                    .mask(alignment: .top) { LinearGradient(colors: [.white.opacity(0.42), .clear], startPoint: .top, endPoint: .bottom).frame(height: size * 0.3) }
                    .offset(y: size + 1).allowsHitTesting(false).accessibilityHidden(true)
            }
            IconName(text: name).padding(.horizontal, 2)
        }
        .frame(maxWidth: .infinity).frame(height: size + 28, alignment: .top)
        .contentShape(.rect)
        .accessibilityElement(children: .ignore).accessibilityLabel(name)
    }
}

/// Seen from a little above: narrower at the back, with a line of light in front.
private struct GlassShelf: View {
    private struct Pane: Shape {
        func path(in area: CGRect) -> Path {
            Path { path in
                path.move(to: CGPoint(x: area.minX + 22, y: area.minY))
                path.addLine(to: CGPoint(x: area.maxX - 22, y: area.minY))
                path.addLine(to: CGPoint(x: area.maxX, y: area.minY + min(area.height, 46)))
                path.addLine(to: CGPoint(x: area.maxX, y: area.maxY))
                path.addLine(to: CGPoint(x: area.minX, y: area.maxY))
                path.addLine(to: CGPoint(x: area.minX, y: area.minY + min(area.height, 46)))
                path.closeSubpath()
            }
        }
    }
    var body: some View {
        Pane().fill(LinearGradient(stops: [.init(color: .white.opacity(0.18), location: 0), .init(color: .white.opacity(0.42), location: 0.55), .init(color: .white.opacity(0.26), location: 1)], startPoint: .top, endPoint: .bottom))
            .overlay(alignment: .top) { Rectangle().fill(.white.opacity(0.45)).frame(height: 0.5).padding(.horizontal, 22) }
            .overlay(alignment: .bottom) { Rectangle().fill(.white.opacity(0.7)).frame(height: 2) }
            .allowsHitTesting(false).accessibilityHidden(true)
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
