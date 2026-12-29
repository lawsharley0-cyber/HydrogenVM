import Foundation

// The Home screen's pages: which games are on which, and what is left when one goes.
@main
enum HomePagesTests {
    static func main() {
        var failed = 0
        func check(_ good: Bool, _ what: String) {
            print(good ? "ok   \(what)" : "FAIL \(what)")
            if !good { failed += 1 }
        }
        check([0, 1, 20, 21, 40, 41].map(HomePages.count) == [1, 1, 1, 2, 2, 3], "20 games are on a page, and there is always one page")
        check(HomePages.range(0, of: 21) == 0..<20 && HomePages.range(1, of: 21) == 20..<21, "the 21st is on the second")
        for games in [0, 1, 19, 20, 21, 40, 57] {
            let all = (0..<HomePages.count(games)).flatMap { Array(HomePages.range($0, of: games)) }
            check(all == Array(0..<games), "each of \(games) games is on one page, in order")
        }
        check(HomePages.range(5, of: 21).isEmpty && HomePages.range(-1, of: 21) == 0..<20, "a page that isn't there asks for no game that isn't there")
        check(HomePages.valid(1, of: 20) == 0 && HomePages.valid(1, of: 21) == 1 && HomePages.valid(3, of: 0) == 0, "when the last game of a page goes, the one before it shows")
        let large = HomePages.fit(530), small = HomePages.fit(395), low = HomePages.fit(120)
        check(large.icon == 60 && large.row * 5 <= 530, "a large phone has five rows with whole icons")
        check(small.row * 5 <= 395 && small.icon >= 50, "a small one has them too, a little smaller")
        check(low.row >= 70 && low.icon >= 44, "on its side they stay large enough for a finger, and the page scrolls")
        exit(failed == 0 ? 0 : 1)
    }
}
