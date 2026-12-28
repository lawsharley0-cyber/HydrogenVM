import SwiftUI

/// The library as an iPhone OS 6 Home screen: glossy icons in rows on a wallpaper, a red badge on what can't run here, a
/// ribbon on what is new, and a glass shelf with the games played last (the old dock).

/// The games played most recently, newest first, kept as bundle ids one per line in
/// `@AppStorage(RecentlyPlayed.key)` so the shelf redraws when a game starts.
enum RecentlyPlayed {
    static let key = "library.recentlyPlayed"
    static let limit = 8

    /// `raw` with `id` moved to the front (added if new), at most `limit` entries.
    static func noted(_ id: String, in raw: String) -> String {
        var ids = raw.split(separator: "\n").map(String.init).filter { $0 != id }
        ids.insert(id, at: 0)
        return ids.prefix(limit).joined(separator: "\n")
    }

    /// The installed games among the recent ids, newest first, at most `max`.
    static func apps(_ raw: String, from apps: [InstalledApp], max: Int = 4) -> [InstalledApp] {
        let ids = raw.split(separator: "\n").map(String.init)
        let found = ids.compactMap { id in apps.first { $0.info.bundleIdentifier == id } }
        return Array(found.prefix(max))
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

/// A ribbon over the corner of an icon.
private struct NewRibbon: View {
    let size: CGFloat
    var body: some View {
        Text("New").font(.old(fixed: size * 0.17, .bold)).foregroundStyle(.white)
            .shadow(color: .black.opacity(0.5), radius: 0, x: 0, y: -0.5)
            .frame(width: size, height: size * 0.24)
            .background(LinearGradient(colors: [Color(red: 0.42, green: 0.66, blue: 0.96), Color(red: 0.13, green: 0.38, blue: 0.82)], startPoint: .top, endPoint: .bottom))
            .rotationEffect(.degrees(45))
            .offset(x: size * 0.26, y: -size * 0.26)
            .frame(width: size, height: size)
            .clipShape(.rect(cornerRadius: size * 0.22, style: .continuous))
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
                .overlay { if isNew && app.info.runnable { NewRibbon(size: iconSize) } }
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

/// What the red badge means, under the games.
struct LibraryLegend: View {
    var body: some View {
        HStack(spacing: 7) {
            IconBadge(size: 17)
            IconName(text: "Can\u{2019}t run here")
        }
        .frame(maxWidth: .infinity)
        .accessibilityElement(children: .combine)
    }
}

/// A fixed dock. Before the first launch the play menu offers installed games.
struct HomeDock: View {
    let games: [InstalledApp]
    let recent: [InstalledApp]
    let play: (InstalledApp) -> Void
    let add, diary, settings: () -> Void
    @Environment(\.verticalSizeClass) private var verticalSize
    @ScaledMetric private var standardSize: CGFloat = 64

    var body: some View {
        HStack(spacing: 0) {
            Button(action: add) { tile("Import", "plus", .green, Color(red: 0.04, green: 0.56, blue: 0.06)) }
                .accessibilityIdentifier("dock-import")
            Button(action: diary) { tile("Play Diary", "book.fill", .cyan, .blue) }
                .accessibilityIdentifier("library-diary")
            Menu {
                ForEach(recent.isEmpty ? games : recent) { game in
                    Button(game.title) { play(game) }
                }
            } label: {
                tile(recent.isEmpty ? "Play" : "Recent", "play.fill", .orange, .red)
            }
            .disabled(games.isEmpty && recent.isEmpty)
            .accessibilityIdentifier("dock-play")
            Button(action: settings) { tile("Settings", "gearshape.fill", Color(white: 0.72), Color(white: 0.21)) }
                .accessibilityIdentifier("dock-settings")
        }
        .buttonStyle(.plain)
        .padding(.horizontal, 6)
        .padding(.bottom, 5)
        .background(alignment: .bottom) { GlassShelf().frame(height: verticalSize == .compact ? 36 : 49) }
        .accessibilityElement(children: .contain)
    }

    private func tile(_ title: String, _ symbol: String, _ top: Color, _ bottom: Color) -> some View {
        let size: CGFloat = verticalSize == .compact ? 40 : min(68, standardSize)
        let shape = RoundedRectangle(cornerRadius: size * 0.21, style: .continuous)
        let icon = shape.fill(LinearGradient(colors: [top, bottom], startPoint: .top, endPoint: .bottom))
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
