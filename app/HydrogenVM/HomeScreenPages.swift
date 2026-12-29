import SwiftUI

/// The games on pages that turn sideways, with a dot for each page under them.
struct HomeScreenPages<Tile: View>: View {
    let games: [InstalledApp]
    /// Kept by the library, so it is the same page after a game.
    @Binding var page: Int
    /// A red badge is on one of them, and wants to be explained.
    let hasLegend: Bool
    @ViewBuilder let tile: (InstalledApp, CGFloat) -> Tile

    @Environment(\.accessibilityReduceMotion) private var calm

    var body: some View {
        VStack(spacing: 0) {
            GeometryReader { room in
                ScrollView(.horizontal) {
                    LazyHStack(spacing: 0) {
                        ForEach(0..<HomePages.count(games.count), id: \.self) { number in
                            sheet(number, room.size).id(number)
                        }
                    }
                    .scrollTargetLayout()
                }
                .scrollTargetBehavior(.paging)
                .scrollIndicators(.hidden)
                .scrollPosition(id: Binding(get: { page }, set: { if let new = $0 { page = new } }))
            }
            PageDots(count: HomePages.count(games.count), page: page) { turn(to: $0) }
                .overlay(alignment: .leading) { if hasLegend { LibraryLegend().fixedSize().padding(.leading, 14) } }
        }
        .onChange(of: games.count) { _, count in page = HomePages.valid(page, of: count) }
    }

    /// One page. It scrolls up and down only where five rows don't fit, but it can always be pulled to look for new games.
    private func sheet(_ number: Int, _ room: CGSize) -> some View {
        let fit = HomePages.fit(room.height)
        return ScrollView(.vertical) {
            LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 0), count: HomePages.columns), spacing: 0) {
                ForEach(games[HomePages.range(number, of: games.count)]) { game in
                    tile(game, fit.icon).frame(height: fit.row)
                }
            }
            .padding(.horizontal, 6)
        }
        .scrollIndicators(.hidden)
        .scrollBounceBehavior(.always)
        .frame(width: room.width, height: room.height)
    }

    private func turn(to new: Int) {
        let new = HomePages.valid(new, of: games.count)
        if calm { page = new } else { withAnimation(.easeOut(duration: 0.3)) { page = new } }
    }
}

/// A white dot for this page and grey ones for the others. A tap beside the middle turns one page, as it always has.
struct PageDots: View {
    let count: Int
    let page: Int
    let turn: (Int) -> Void
    /// Room for a finger beside the dots.
    private static func width(_ count: Int) -> CGFloat { max(150, CGFloat(count) * 15) }

    var body: some View {
        HStack(spacing: 9) {
            if count > 1 {
                ForEach(0..<count, id: \.self) { number in
                    Circle().fill(.white.opacity(number == page ? 1 : 0.35)).frame(width: 6, height: 6)
                        .shadow(color: .black.opacity(0.6), radius: 1, x: 0, y: 0.5)
                }
            }
        }
        .frame(width: Self.width(count), height: 26)
        .contentShape(.rect)
        .onTapGesture { place in turn(page + (place.x < Self.width(count) / 2 ? -1 : 1)) }
        .frame(maxWidth: .infinity)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel("Page")
        .accessibilityValue("\(page + 1) of \(count)")
        .accessibilityAdjustableAction { way in turn(page + (way == .increment ? 1 : -1)) }
        .accessibilityIdentifier("library-pages")
        .accessibilityHidden(count < 2)
    }
}
