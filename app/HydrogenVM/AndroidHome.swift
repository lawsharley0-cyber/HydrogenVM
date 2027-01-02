import SwiftUI

/// Android 4's Home screen: a search bar, a clock and the games on a wallpaper, five things without names at the bottom,
/// and the black drawer with everything in it.
struct AndroidHome: View {
    let games: [InstalledApp]
    let library: [InstalledApp]
    /// iPhone games are installed too; the drawer has an icon that leads to them.
    let mixed: Bool
    let recent: [InstalledApp]
    let play: (InstalledApp) -> Void
    let details: (InstalledApp) -> Void
    let forget: (InstalledApp) -> Void
    let add, diary, settings: () -> Void
    /// Android's own home screen; nil in a build that came without it.
    let boot: (() -> Void)?
    let switchHome: () -> Void
    @Environment(DeviceDesk.self) private var desk
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.verticalSizeClass) private var vertical
    @AppStorage("device.wallpaper.holo") private var sky = WallpaperStore.holoFirst
    @AppStorage(HoloWidget.key) private var widget = HoloWidget.digital.rawValue
    @State private var drawerPage = 0
    @State private var widgets = false
    @State private var query = ""
    @FocusState private var searching: Bool

    var body: some View {
        ZStack {
            switch desk.panel {
            case .home: home.transition(.opacity)
            case .drawer: drawer.transition(.scale(scale: 0.86).combined(with: .opacity))
            case .recents: recents.transition(.opacity)
            case .search: search.transition(.opacity)
            }
        }
        .foregroundStyle(.white).tint(.white).buttonStyle(.plain)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background { ground }
        .animation(reduceMotion ? nil : .easeOut(duration: 0.2), value: desk.panel)
        .onChange(of: desk.panel) { _, panel in
            if panel != .search { query = "" }
            if panel == .home { (drawerPage, widgets) = (0, false) }
        }
    }

    @ViewBuilder private var ground: some View {
        if desk.panel == .drawer || desk.panel == .search { Color.black.ignoresSafeArea() }
        else {
            Group { if sky == "sky" { HoloSky() } else { WallpaperView(name: sky).ignoresSafeArea() } }
                .overlay { if desk.panel == .recents { Color.black.opacity(0.8).ignoresSafeArea() } }
        }
    }

    // MARK: Home

    private var home: some View {
        let clock = widget != HoloWidget.none.rawValue && vertical != .compact
        // The clock takes the first page's upper half.
        let first = Array(games.prefix(clock ? 8 : 16)), pages = [first[...]] + HomePages.split(Array(games.dropFirst(first.count)), rows: 4)
        return VStack(spacing: 0) {
            Button { desk.tick(); desk.panel = .search } label: {
                HStack(spacing: 10) {
                    Text("Search games").font(.custom("Roboto-Light", fixedSize: 18)).foregroundStyle(.white.opacity(0.85))
                    Spacer()
                    HoloPicture("search").frame(width: 32, height: 32)
                }
                .padding(.leading, 14).padding(.trailing, 6).frame(height: 44)
                .background(.black.opacity(0.28)).overlay { Rectangle().strokeBorder(.white.opacity(0.14), lineWidth: 1) }
                .contentShape(.rect)
            }
            .accessibilityLabel("Search games")
            .padding(.horizontal, 12).padding(.top, 10)
            if games.isEmpty {
                Spacer()
                if clock { face }
                Button(action: add) {
                    Text("Touch here to import a game").font(Holo.body).padding(.horizontal, 20).frame(minHeight: 48).background(.black.opacity(0.4))
                }.padding(.top, 30)
                Spacer(); Spacer()
            } else {
                TabView(selection: Bindable(desk).page) {
                    ForEach(pages.indices, id: \.self) { index in
                        VStack(spacing: 0) {
                            if index == 0 && clock { face.frame(maxHeight: .infinity) }
                            grid(pages[index].map(Entry.game), rows: index == 0 && clock ? 2 : 4)
                        }.tag(index)
                    }
                }.tabViewStyle(.page(indexDisplayMode: .never))
            }
            pageLine(pages.count, chosen: desk.page) { desk.page = $0 }
            hotseat
        }
        .onChange(of: pages.count) { _, count in desk.page = HomePages.valid(desk.page, count: count) }
    }

    @ViewBuilder private var face: some View {
        Button { desk.open(.clock) } label: {
            if widget == HoloWidget.analog.rawValue { ClockFace(size: 170, face: .black.opacity(0.35), ink: .white, second: nil) } else { HoloClock() }
        }.accessibilityHint("Opens the clock")
    }

    /// A thin line over the dock; the bright part of it is the page.
    private func pageLine(_ count: Int, chosen: Int, choose: @escaping (Int) -> Void) -> some View {
        HStack(spacing: 0) {
            ForEach(0..<max(1, count), id: \.self) { index in
                Button { withAnimation(reduceMotion ? nil : .easeInOut) { choose(index) } } label: {
                    Rectangle().fill(index == chosen && count > 1 ? Holo.blue : .white.opacity(0.28)).frame(height: index == chosen && count > 1 ? 3 : 1)
                        .frame(maxWidth: .infinity).frame(height: 20).contentShape(.rect)
                }
                .accessibilityLabel("Page \(index + 1) of \(max(1, count))").accessibilityAddTraits(index == chosen ? .isSelected : [])
            }
        }.padding(.horizontal, 8)
    }

    private var hotseat: some View {
        HStack(spacing: 0) {
            seat("Import", add) { ShortcutArt(kind: .add, size: 50) }
            seat("Play Diary", diary) { ShortcutArt(kind: .diary, size: 50) }
            seat("Apps", { desk.panel = .drawer }) {
                HoloPicture("allapps").frame(width: 52, height: 52)
            }
            seat("Browser", { desk.open(.browser) }) { DeskArt(app: .browser, size: 50) }
            seat("Settings", settings) { DeskArt(app: .settings, size: 50) }
        }.padding(.horizontal, 6).padding(.bottom, 8)
    }
    private func seat(_ name: String, _ action: @escaping () -> Void, @ViewBuilder _ art: () -> some View) -> some View {
        Button { desk.tick(); action() } label: { art().frame(maxWidth: .infinity).frame(height: 62).contentShape(.rect) }.accessibilityLabel(name)
    }

    // MARK: Icons

    private enum Entry: Identifiable {
        case game(InstalledApp), app(DeskApp), iphone, android
        var id: String {
            switch self {
            case .game(let game): "game-" + game.id
            case .app(let app): "desk-" + app.id
            case .iphone: "iphone-games"
            case .android: "boot-android"
            }
        }
        var title: String {
            switch self {
            case .game(let game): game.title
            case .app(let app): app.title(.holo)
            case .iphone: "iPhone games"
            case .android: "Boot Android"
            }
        }
    }

    private func grid(_ entries: [Entry], rows: Int) -> some View {
        GeometryReader { place in
            let height = place.size.height / CGFloat(rows)
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 0), count: HomePages.columns), spacing: 0) {
                ForEach(entries) { entry in icon(entry, size: max(34, min(58, height - 26))).frame(height: height) }
            }.padding(.horizontal, 6)
        }
    }

    @ViewBuilder private func icon(_ entry: Entry, size: CGFloat) -> some View {
        switch entry {
        case .game(let game):
            Button { desk.tick(); play(game) } label: {
                VStack(spacing: 4) {
                    HoloGameIcon(game: game, size: size)
                    HoloIconName(text: game.title)
                }.frame(maxWidth: .infinity).contentShape(.rect)
            }
            .accessibilityHint("Hold for game details")
            .contextMenu { Button("Game details and tools", systemImage: "info.circle") { details(game) } }
            .accessibilityAction(named: "Game details") { details(game) }
        case .app(let app):
            Button { if app == .settings { settings() } else { desk.open(app) } } label: { DeskIcon(app: app, size: size) }
                .accessibilityIdentifier("desk-" + app.id)
        case .iphone:
            shortcut(entry, .phone, size, switchHome)
        case .android:
            shortcut(entry, .power, size, boot ?? {}).accessibilityHint("Starts Android\u{2019}s own home screen with your games on it")
        }
    }

    private func shortcut(_ entry: Entry, _ kind: ShortcutArt.Kind, _ size: CGFloat, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 4) {
                ShortcutArt(kind: kind, size: size)
                HoloIconName(text: entry.title)
            }.frame(maxWidth: .infinity).contentShape(.rect)
        }.accessibilityIdentifier(entry.id)
    }

    // MARK: The drawer

    private var drawer: some View {
        let own: [Entry] = DeskApp.allCases.map(Entry.app) + (mixed ? [.iphone] : []) + (boot == nil ? [] : [.android])
        let all = (library.map(Entry.game) + own).sorted { $0.title.localizedStandardCompare($1.title) == .orderedAscending }
        let pages = stride(from: 0, to: all.count, by: 20).map { Array(all[$0...].prefix(20)) }
        return VStack(spacing: 0) {
            HStack(spacing: 0) {
                tab("Apps", chosen: !widgets) { widgets = false }
                tab("Widgets", chosen: widgets) { widgets = true }
                Spacer()
                Button(action: add) { Image(systemName: "plus").font(.system(size: 20)).frame(width: 52, height: 46) }.accessibilityLabel("Import a game")
            }
            .background(alignment: .bottom) { Rectangle().fill(Holo.blue.opacity(0.55)).frame(height: 1) }
            if widgets { clocks } else {
                TabView(selection: $drawerPage) {
                    ForEach(pages.indices, id: \.self) { index in grid(pages[index], rows: 5).padding(.top, 8).tag(index) }
                }.tabViewStyle(.page(indexDisplayMode: .never))
                pageLine(pages.count, chosen: drawerPage) { drawerPage = $0 }
            }
        }
        .onChange(of: pages.count) { _, count in drawerPage = HomePages.valid(drawerPage, count: count) }
    }
    private func tab(_ title: String, chosen: Bool, _ action: @escaping () -> Void) -> some View {
        Button { desk.tick(); action() } label: {
            Text(title.uppercased()).font(.custom("Roboto-Bold", fixedSize: 13)).foregroundStyle(chosen ? .white : Color(white: 0.6))
                .padding(.horizontal, 22).frame(height: 46)
                .overlay(alignment: .bottom) { if chosen { Rectangle().fill(Holo.blue).frame(height: 4) } }.contentShape(.rect)
        }.accessibilityAddTraits(chosen ? .isSelected : []).accessibilityIdentifier("drawer-" + title.lowercased())
    }

    /// A touch puts the clock on Home.
    private var clocks: some View {
        ScrollView {
            LazyVGrid(columns: [GridItem(.flexible(), spacing: 2), GridItem(.flexible(), spacing: 2)], spacing: 2) {
                ForEach(HoloWidget.allCases) { kind in
                    Button { desk.tick(); widget = kind.rawValue; desk.home() } label: {
                        VStack(alignment: .leading, spacing: 8) {
                            Group {
                                switch kind {
                                case .digital: HoloClock(size: 44)
                                case .analog: ClockFace(size: 92, face: .clear, ink: .white, second: nil)
                                case .none: Image(systemName: "nosign").font(.system(size: 34)).foregroundStyle(Color(white: 0.5))
                                }
                            }.frame(maxWidth: .infinity).frame(height: 116)
                            HStack {
                                Text(kind == .none ? "No clock" : kind.title + " clock").font(Holo.detail)
                                Spacer()
                                Text(kind == widget_ ? "ON HOME" : kind == .none ? "" : "4 × 2").font(Holo.detail).foregroundStyle(kind == widget_ ? Holo.blue : Color(white: 0.6))
                            }
                        }.padding(10).background(Color(white: 0.09)).contentShape(.rect)
                    }
                }
            }.padding(2)
        }
    }
    private var widget_: HoloWidget { HoloWidget(rawValue: widget) ?? .digital }

    // MARK: Recent apps

    private var recents: some View {
        ScrollView {
            LazyVStack(spacing: 20) {
                ForEach(recent.prefix(12)) { game in
                    RecentCard(title: game.title, play: { play(game) }, remove: { forget(game) }) {
                        HoloGameIcon(game: game, size: 118).scaleEffect(1.7).blur(radius: 12).opacity(0.55).overlay { HoloGameIcon(game: game, size: 56) }
                    }
                }
                ForEach(desk.recent) { app in
                    RecentCard(title: app.title(.holo), play: { desk.open(app) }, remove: { desk.recent.removeAll { $0 == app } }) {
                        Holo.ground.overlay { DeskArt(app: app, size: 56) }
                    }
                }
            }.padding(.vertical, 26).padding(.horizontal, 14)
        }
        .defaultScrollAnchor(.bottom)
        .overlay { if recent.isEmpty && desk.recent.isEmpty { Text("Your recent screens appear here").font(Holo.title).foregroundStyle(Color(white: 0.6)) } }
    }

    // MARK: Search

    private var search: some View {
        let words = query.trimmingCharacters(in: .whitespaces)
        let games = library.filter { words.isEmpty ? recent.prefix(6).contains($0) : $0.title.localizedCaseInsensitiveContains(words) || $0.info.bundleIdentifier.localizedCaseInsensitiveContains(words) }
        let apps = words.isEmpty ? [] : DeskApp.allCases.filter { $0.title(.holo).localizedCaseInsensitiveContains(words) }
        return VStack(spacing: 0) {
            HStack(spacing: 4) {
                TextField("", text: $query, prompt: Text("Search games").foregroundStyle(.white.opacity(0.6)))
                    .textInputAutocapitalization(.never).autocorrectionDisabled().submitLabel(.search).focused($searching)
                    .font(Holo.title).textFieldStyle(HoloInput()).accessibilityLabel("Search games")
                if !query.isEmpty { Button { query = "" } label: { Image(systemName: "xmark").frame(width: 44, height: 44) }.accessibilityLabel("Clear search") }
            }.padding(.horizontal, 10).padding(.vertical, 6)
            ScrollView {
                LazyVStack(spacing: 0) {
                    ForEach(games) { game in
                        row(game.title, { play(game) }) { HoloGameIcon(game: game, size: 42) }.contextMenu { Button("Game details and tools") { details(game) } }
                    }
                    ForEach(apps) { app in row(app.title(.holo), { if app == .settings { settings() } else { desk.open(app) } }) { DeskArt(app: app, size: 42) } }
                }
                if !words.isEmpty && games.isEmpty && apps.isEmpty { Text("No matches").font(Holo.body).foregroundStyle(Color(white: 0.6)).padding(40) }
            }.scrollDismissesKeyboard(.interactively)
        }.onAppear { searching = true }
    }
    private func row(_ title: String, _ action: @escaping () -> Void, @ViewBuilder _ art: () -> some View) -> some View {
        Button(action: action) {
            HStack(spacing: 14) { art(); Text(title).font(Holo.body).lineLimit(1); Spacer() }
                .padding(.horizontal, 14).frame(height: 60).contentShape(.rect)
                .overlay(alignment: .bottom) { Rectangle().fill(Color(white: 0.2)).frame(height: 1) }
        }
    }
}

/// Square, with no shine: Android left the shape of an icon to the game.
private struct HoloGameIcon: View {
    let game: InstalledApp
    let size: CGFloat
    var body: some View {
        AppIcon(path: game.info.iconPath, size: size)
            .overlay(alignment: .topTrailing) {
                if !game.info.runnable { Image(systemName: "exclamationmark.triangle.fill").font(.system(size: size * 0.3)).foregroundStyle(.black, .yellow).offset(x: 4, y: -4) }
            }
    }
}

/// A picture of what was open. A push to the side throws it away.
private struct RecentCard<Picture: View>: View {
    let title: String
    let play, remove: () -> Void
    @ViewBuilder let picture: Picture
    @State private var push: CGFloat = 0

    var body: some View {
        Button(action: play) {
            HStack(alignment: .top, spacing: 14) {
                Text(title).font(Holo.body).lineLimit(2).multilineTextAlignment(.trailing).frame(maxWidth: .infinity, alignment: .trailing)
                    .padding(.top, 6)
                    .overlay(alignment: .bottom) { Rectangle().fill(.white.opacity(0.25)).frame(height: 1).offset(y: 6) }
                Rectangle().fill(Color(white: 0.12)).overlay { picture }.frame(width: 196, height: 122).clipped()
                    .overlay { Rectangle().strokeBorder(.white.opacity(0.35), lineWidth: 1) }
            }.contentShape(.rect)
        }
        .offset(x: push).opacity(1 - min(0.9, Double(abs(push)) / 260))
        .simultaneousGesture(DragGesture(minimumDistance: 24)
            .onChanged { if abs($0.translation.width) > abs($0.translation.height) { push = $0.translation.width } }
            .onEnded { _ in if abs(push) > 120 { remove() } else { withAnimation(.easeOut(duration: 0.15)) { push = 0 } } })
        .accessibilityLabel(title).accessibilityAction(named: "Remove from list", remove)
    }
}
