import Foundation

/// The sums behind the Home screen's pages: four icons in a row and five rows, as on the first iPhone with a longer screen.
enum HomePages {
    static let columns = 4, rows = 5
    static let size = columns * rows

    /// How many pages these games take. There is always one.
    static func count(_ games: Int) -> Int { max(1, (games + size - 1) / size) }

    /// Which games stand on a page.
    static func range(_ page: Int, of games: Int) -> Range<Int> {
        let start = min(max(0, page) * size, games)
        return start..<min(start + size, games)
    }

    /// The page to show when this one may be gone, as after a game was deleted.
    static func valid(_ page: Int, of games: Int) -> Int { min(max(0, page), count(games) - 1) }

    /// How high a row is, and how large its icons. In a low window, such as a phone on its side, the page is higher than the
    /// window and scrolls up and down.
    static func fit(_ height: CGFloat) -> (row: CGFloat, icon: CGFloat) {
        let row = max(70, (height / CGFloat(rows)).rounded(.down))
        return (row, min(60, row - 26))
    }
}
