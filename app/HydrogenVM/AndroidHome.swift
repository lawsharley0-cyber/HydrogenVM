import SwiftUI

/// The drawer and search share the selected platform with Home.
struct AndroidHome: View {
    let games: [InstalledApp]
    let library: [InstalledApp]
    let mixed: Bool
    let recent: [InstalledApp]
    let play: (InstalledApp) -> Void
    let details: (InstalledApp) -> Void
    let add: () -> Void
    let diary: () -> Void
    let settings: () -> Void
    let switchHome: () -> Void
    @Environment(DeviceDesk.self) private var desk
    @AppStorage("device.wallpaper.holo") private var sky = "sky"
    @AppStorage("device.widget") private var widget = true
    @Environment(\.verticalSizeClass) private var vertical
    @State private var page = 0
    @State private var query = ""
    @State private var drawer = false
    @State private var showingRecent = false
    @FocusState private var searching: Bool
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    private var displayed: [InstalledApp] {
        if !query.isEmpty {
            return library.filter { $0.title.localizedCaseInsensitiveContains(query) || $0.info.bundleIdentifier.localizedCaseInsensitiveContains(query) }
        }
        if drawer { return library }
        if showingRecent { return recent }
        return games
    }

    private func home() {
        query = ""
        drawer = false
        showingRecent = false
        searching = false
        page = 0
    }

    var body: some View {
        let normal = !drawer && !showingRecent && query.isEmpty
        let pages = HomePages.split(displayed, rows: normal ? 1 : 5)
        VStack(spacing: 0) {
            if mixed && normal {
                HoloTabs(titles: ["iPhone", "Android"], active: 1) { index in
                    if index == 0 { switchHome() }
                }
            }
            HStack {
                Button { switchHome() } label: { Image(systemName: "square.grid.2x2.fill").frame(width: 40, height: 40) }
                    .accessibilityLabel("Classic iPhone Home")
                TextField("", text: $query, prompt: Text("Search games").foregroundColor(.white.opacity(0.88)))
                    .textInputAutocapitalization(.never).autocorrectionDisabled().focused($searching)
                    .submitLabel(.search).font(Holo.title).textFieldStyle(HoloInput())
                    .accessibilityLabel("Search games")
                Button { if query.isEmpty { searching = true } else { query = "" } } label: {
                    Image(systemName: query.isEmpty ? "magnifyingglass" : "xmark.circle.fill").frame(width: 40, height: 40)
                }.accessibilityLabel(query.isEmpty ? "Search" : "Clear search")
            }.padding(.horizontal, 3).padding(.vertical, 4)
                .shadow(color: .black.opacity(0.35), radius: 2, y: 2)
                .padding(.horizontal, 12).padding(.top, 18)
            if !normal && query.isEmpty {
                HoloTabs(titles: ["Apps", "Recent", "System"], active: drawer ? 0 : 1) { index in
                    desk.tick()
                    if index == 2 { desk.launcher = true }
                    else { home(); drawer = index == 0; showingRecent = index == 1 }
                }
            }
            if !query.isEmpty {
                HStack {
                    Text("Results").bold()
                    Spacer()
                    Button("Home") { home() }
                }.padding(.horizontal, 18).frame(height: 38)
            }
            if normal && widget && vertical != .compact {
                Button { desk.open(.clock) } label: {
                    TimelineView(.everyMinute) { tick in
                        VStack(alignment: .leading) {
                            Text(tick.date, style: .time).font(.custom("Roboto-Light", size: 45, relativeTo: .largeTitle)).monospacedDigit()
                            Text(tick.date, format: .dateTime.weekday(.wide).day().month(.wide)).font(.subheadline)
                        }.shadow(radius: 3).frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, 22)
                    }
                }.padding(.top, 12)
            }
            if drawer && query.isEmpty && vertical != .compact {
                Button("System applications", systemImage: "square.grid.3x3") { desk.launcher = true }
                    .frame(maxWidth: .infinity, minHeight: 44).background(.black.opacity(0.5))
                    .accessibilityIdentifier("device-apps")
            }
            if normal && library.isEmpty {
                DeskGrid { if $0 == .settings { settings() } else { desk.open($0) } }
            } else if pages.isEmpty {
                Spacer()
                Text(query.isEmpty ? "No games here yet" : "No games found").font(.headline)
                if query.isEmpty { Button("Import a game", action: add).buttonStyle(.bordered) }
                Spacer()
            } else {
                TabView(selection: $page) {
                    ForEach(pages.indices, id: \.self) { index in
                        grid(pages[index]).tag(index)
                    }
                }.tabViewStyle(.page(indexDisplayMode: .never))
            }
            HStack(spacing: 0) {
                ForEach(pages.indices, id: \.self) { index in
                    if abs(page - index) <= 3 {
                        Button { withAnimation(reduceMotion ? nil : .easeInOut) { page = index } } label: {
                            Image(systemName: index == 0 ? "house.fill" : "square.fill")
                                .font(.system(size: index == 0 ? 11 : 8)).opacity(index == page ? 1 : 0.5)
                                .frame(width: 30, height: 36)
                        }.accessibilityLabel("Page \(index + 1) of \(pages.count)")
                    }
                }
            }.shadow(radius: 2)
            HStack(spacing: 1) {
                shortcut("Import", "arrow.down.to.line", .green, add)
                shortcut("Recent", "clock.fill", .orange) { home(); showingRecent = true }
                shortcut("Diary", "book.closed.fill", .yellow, diary)
                shortcut("Settings", "gearshape.fill", .blue, settings)
                shortcut(drawer ? "Home" : "Apps", drawer ? "house.fill" : "square.grid.3x3.fill", nil) {
                    let open = !drawer
                    home()
                    drawer = open
                }
            }.padding(.horizontal, 4).padding(.bottom, 6)
            HStack {
                Button("Back", systemImage: "arrow.uturn.backward") {
                    if searching || !normal { home() }
                    else if page > 0 { page -= 1 }
                    else { desk.shade = true }
                }
                Button("Home", systemImage: "house") { home() }
                Button("Recent apps", systemImage: "rectangle.on.rectangle") { home(); showingRecent = true }
            }.labelStyle(.iconOnly).buttonStyle(NavKey()).background(.black)
        }
        .foregroundStyle(.white).tint(.white).buttonStyle(.plain)
        .background {
            if normal {
                if sky == "sky" { HoloSky() } else { WallpaperView(name: sky) }
            } else { Holo.ground.ignoresSafeArea() }
        }
        .animation(reduceMotion ? nil : .easeOut(duration: 0.2), value: normal)
        .onChange(of: query) { page = 0 }
        .onChange(of: pages.count) { _, count in page = HomePages.valid(page, count: count) }
    }

    private func grid(_ apps: ArraySlice<InstalledApp>) -> some View {
        GeometryReader { size in
            let height = max(78, min(104, (size.size.height - 12) / 5))
            ScrollView {
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 0), count: 4), spacing: 0) {
                    ForEach(apps) { game in
                        Button { play(game) } label: {
                            VStack(spacing: 6) {
                                AppIcon(path: game.info.iconPath)
                                    .overlay(alignment: .topTrailing) {
                                        if !game.info.runnable { Image(systemName: "exclamationmark.circle.fill").foregroundStyle(.white, .orange) }
                                    }
                                Text(game.title).lineLimit(1).font(Holo.detail).shadow(radius: 2, y: 1)
                            }.frame(maxWidth: .infinity).frame(height: height).contentShape(.rect)
                        }
                        .buttonStyle(HoloPress())
                        .accessibilityHint("Hold for game details")
                        .contextMenu { Button("Game details and tools") { details(game) } }
                        .accessibilityAction(named: "Game details") { details(game) }
                    }
                }.padding(.horizontal, 4)
                .frame(minHeight: max(0, size.size.height - 8), alignment: drawer || showingRecent || !query.isEmpty ? .top : .bottom)
            }.scrollBounceBehavior(.basedOnSize)
        }
    }

    private func shortcut(_ title: String, _ symbol: String, _ color: Color?, _ action: @escaping () -> Void) -> some View {
        Button { desk.tick(); action() } label: {
            VStack(spacing: 6) {
                if let app = DeskApp(rawValue: title.lowercased()), let image = desk.choices.icons[app] {
                    Image(uiImage: image).resizable().scaledToFit().frame(width: 46, height: 46)
                } else {
                    Image(systemName: symbol).font(.system(size: color == nil ? 38 : 27, weight: .medium))
                        .shadow(radius: 1, y: 1).frame(width: 46, height: 46)
                        .background {
                            if let color {
                                RoundedRectangle(cornerRadius: 5).fill(LinearGradient(colors: [color, color.opacity(0.7), color], startPoint: .top, endPoint: .bottom))
                                    .overlay { RoundedRectangle(cornerRadius: 5).stroke(.white.opacity(0.6)) }
                                    .shadow(color: .black.opacity(0.35), radius: 3, y: 2)
                            }
                        }
                }
                Text(title).font(.system(size: 12)).lineLimit(1).minimumScaleFactor(0.8).shadow(radius: 1, y: 1)
            }.frame(maxWidth: .infinity).contentShape(.rect)
        }.accessibilityLabel(title)
    }
}
