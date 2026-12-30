enum HomePages {
    static let columns = 4
    static let rows = 5

    static func split<Game>(_ games: [Game], rows: Int = HomePages.rows) -> [ArraySlice<Game>] {
        let capacity = columns * max(1, min(5, rows))
        return stride(from: 0, to: games.count, by: capacity).map {
            games[$0...].prefix(capacity)
        }
    }

    static func valid(_ page: Int, count: Int) -> Int {
        max(0, min(page, count - 1))
    }
}
