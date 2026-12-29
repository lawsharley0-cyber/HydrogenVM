@main enum HomePagesTests {
    static func main() {
        for (count, sizes) in [(0, []), (1, [1]), (20, [20]), (21, [20, 1]), (40, [20, 20])] {
            let games = Array(0..<count)
            let pages = HomePages.split(games)
            precondition(pages.map(\.count) == sizes)
            precondition(Array(pages.joined()) == games)
            precondition(HomePages.valid(1, count: pages.count) == (count > 20 ? 1 : 0))
        }
        precondition(HomePages.split(Array(0..<33), rows: 4).map(\.count) == [16,16,1])
        print("Home pages passed")
    }
}
