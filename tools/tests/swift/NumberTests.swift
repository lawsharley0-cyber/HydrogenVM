import Foundation

// "Change a number": reading what stands on the screen, the page's keys, and the steps to a new number.

@main
struct NumberTests {
    nonisolated(unsafe) static var checks = 0
    static func check(_ condition: @autoclosure () -> Bool, _ message: String) {
        checks += 1
        precondition(condition(), message)
    }
    static func reads(_ text: String, _ value: Double, _ step: Double = 1, time: Bool = false) {
        let number = ScreenNumber(text)
        check(number?.value == value && abs((number?.step ?? 0) / step - 1) < 1e-9 && number?.isTime == time && number?.text == text.trimmingCharacters(in: .whitespaces),
              "\(text) is \(value) by \(step), not \(String(describing: number))")
    }
    static func words(_ line: String) -> [String] { ScreenNumber.all(in: line).map { String(line[$0.range]) } }

    static func main() {
        reading()
        pad()
        spots()
        hunt()
        print("Number tests passed (\(checks) checks)")
    }

    static func reading() {
        reads("350", 350)
        reads(" 7 ", 7)
        reads("0", 0)
        reads("1,440", 1440)
        reads("1.440", 1440)
        reads("1\u{2019}440", 1440)
        reads("1\u{00A0}440", 1440)
        reads("12,345,678", 12_345_678)
        reads("12.345.678", 12_345_678)
        reads("2.50", 2.5, 0.01)
        reads("2,5", 2.5, 0.1)
        reads("0.500", 0.5, 0.001)
        reads("1,234.56", 1234.56, 0.01)
        reads("1.234,56", 1234.56, 0.01)
        reads("12.5K", 12_500, 100)
        reads("12k", 12_000, 1000)
        reads("1.234M", 1_234_000, 1000)
        reads("1,234K", 1_234_000, 1000)
        reads("3B", 3e9, 1e9)
        reads("-15", -15)
        reads("1:30", 90, time: true)
        reads("0:07", 7, time: true)
        reads("1:02:03", 3723, time: true)
        for wrong in ["", "coins", "3/10", "1.2.3", "1:3", "1:75", "24.12.2012", "3 500", "1,44,0", "1234567890123456", "."] {
            check(ScreenNumber(wrong) == nil, "\(wrong) is no number")
        }

        // In a line of text.
        check(words("Level 3   1,440 coins") == ["3", "1,440"], "each number in a line")
        check(words("x3") == ["3"] && words("$12.50!") == ["12.50"] && words("3/10") == ["3", "10"], "with signs around them")
        check(words("350m") == ["350"] && words("350 Magic") == ["350"] && words("5Kilo") == ["5"] && words("5K gold") == ["5K"], "K and M only count by themselves")
        check(words("lives: -2") == ["-2"] && words("3-2") == ["3", "2"], "a minus isn't a dash")
        check(ScreenNumber.all(in: "1OO coins").map(\.number.value) == [100] && ScreenNumber.all(in: "GOLD COOL").isEmpty, "a zero that was read as a letter")
        check(words("\u{1F48E} 25 \u{1F1E9}\u{1F1EA} 1.000") == ["25", "1.000"], "pictures and flags in between")
        check(words("350.") == ["350"] && words("1,440, and") == ["1,440"] && words("at 1:30:") == ["1:30"], "what ends a sentence isn't part of it")

        // And back.
        for typed in ["90", "12:34", "1:02:03"] { check(ScreenNumber(typed).map { ScreenNumber.text($0.value, isTime: $0.isTime) } == typed, "\(typed) comes back") }
        check(ScreenNumber.text(9999) == "9,999" && ScreenNumber.text(2.5) == "2.5" && ScreenNumber.text(0.1 + 0.2) == "0.3", "numbers in words")
        check(ScreenNumber("350")!.suggestions == [999, 9999, 99_999] && ScreenNumber("3")!.suggestions == [9, 99, 999] && ScreenNumber("999")!.suggestions[0] == 9999, "suggestions are larger")
        check(ScreenNumber("1:30")!.suggestions == [300, 600, 3599], "a time gets times")
        check(ScreenNumber("999999999999")!.suggestions.isEmpty, "and there is an end")
    }

    static func pad() {
        func typed(_ keys: String, after: NumberPad = NumberPad()) -> NumberPad {
            var pad = after
            for key in keys { pad.press(key == "<" ? NumberPad.back : key) }
            return pad
        }
        check(typed("1440").text == "1440" && typed("1440").shown == "1,440" && typed("350").shown == "350", "thousands stand apart")
        check(typed("007").text == "7" && typed("0.5").number?.value == 0.5 && typed(".5").text == "0.5", "zeros in front")
        check(typed("12.5K").number?.value == 12_500 && typed("12KM").text == "12M" && typed("12K5").text == "12K", "one size, at the end")
        check(typed("1:30").number?.value == 90 && typed(":30").text == "30" && typed("1.5:3").text == "1.53" && typed("1:2:3:4").text == "1:2:34", "minutes")
        check(typed("1..5").text == "1.5" && typed("K").text.isEmpty && typed("5.K").text == "5.", "nothing that is no number")
        check(typed("12<<<").text.isEmpty && typed("12<").text == "1", "taking back")
        check(typed(String(repeating: "9", count: 20)).text.count == 15, "it ends somewhere")
        var filled = NumberPad()
        filled.fill("1,440")
        check(filled.number?.value == 1440 && typed("7", after: filled).text == "7" && typed("<", after: filled).text.isEmpty, "a key replaces what was read")
        check(typed("7<", after: filled).text.isEmpty && typed("K", after: filled).text == "1,440K", "but a size goes with it")
        for key in NumberPad.keys.joined() where key != NumberPad.back { check(typed("1\(key)").text == "1\(key)", "the key \(key)") }
        check(NumberPad.keys.joined().filter { $0 == NumberPad.back }.count == 1 && typed("1K<").text == "1", "and the one that takes back")
        // The same digits: on a screen they are fifteen hundred, and on the keys one and a half.
        check(typed("1.500").number == ScreenNumber(value: 1.5, step: 0.001, text: "1.500") && ScreenNumber("1.500")?.value == 1500, "a point from the keys is a point")
        check(typed("1.234K").number?.value == 1234 && typed("12.5").number?.step == 0.1, "with a size, too")
        filled.fill("1.440")
        check(filled.number?.value == 1440 && typed("K", after: filled).number?.value == 1440, "one from the screen isn't")
        check(typed("2.125", after: filled).number?.value == 2.125, "until the player types another")
        filled.fill("350")
        check(typed(".125", after: filled).number?.value == 350.125, "or goes on with it")
    }

    static func spots() {
        func spot(_ text: String, _ x: Double, _ y: Double, _ width: Double = 0.1, _ height: Double = 0.03) -> NumberSpot {
            NumberSpot(number: ScreenNumber(text)!, place: CGRect(x: x, y: y, width: width, height: height))
        }
        let coins = spot("350", 0.1, 0.05), gems = spot("12", 0.4, 0.05), level = spot("3", 0.1, 0.12, 0.03, 0.03)
        let all = [coins, gems, level]
        check(NumberSpot.at(CGPoint(x: 0.15, y: 0.06), in: all) == coins && NumberSpot.at(CGPoint(x: 0.37, y: 0.06), in: all) == gems, "the one under the finger, or beside it")
        check(NumberSpot.at(CGPoint(x: 0.8, y: 0.8), in: all) == nil, "none there")
        check(coins.observedChange(in: [coins, gems]) == nil, "ignore unchanged readings")
        check(coins.observedChange(in: [spot("41", 0.1, 0.05), gems])?.number.value == 41, "trace a changed counter")
        check(coins.observedChange(in: [spot("41", 0.1, 0.05), spot("4", 0.11, 0.05)]) == nil, "ambiguous OCR needs confirmation")
        check(coins.later(in: [spot("1,320", 0.06, 0.05, 0.14), gems, level])?.number.value == 1320, "it grew to the left")
        check(coins.later(in: [spot("9", 0.1, 0.052, 0.03), gems])?.number.value == 9, "it became short")
        check(coins.later(in: [gems, level]) == nil && coins.later(in: [spot("320", 0.1, 0.05, 0.2, 0.09)]) == nil, "another number isn't it")
        check(coins.later(in: [spot("1:30", 0.1, 0.05)]) == nil, "nor is a clock")
    }

    static func hunt() {
        func done(_ places: Int, id: Int = 0) -> NumberAnswer { NumberAnswer(kind: .done, places: places, id: id) }
        func said(_ text: String) -> ScreenNumber { ScreenNumber(text)! }
        var hunt = NumberHunt()
        check(hunt.step == .ask && !hunt.isUnderway && hunt.stage == 1 && hunt.typesNumber, "it begins with a question")

        // The usual way.
        hunt.searched(said("350"), done(1240))
        check(hunt.step == .play && hunt.isUnderway && !hunt.canTryNow && hunt.title() == "1,240 places in the game say 350.", "many places")
        hunt.cameBack()
        check(hunt.step == .again && hunt.hint(hasPicture: true).contains("350") && hunt.stage == 2, "back from the game")
        hunt.searched(said("320"), done(45))
        check(hunt.step == .play && hunt.canTryNow, "fewer places")
        hunt.cameBack()
        hunt.searched(said("300"), done(2))
        check(hunt.step == .choose && hunt.stage == 3 && hunt.hint(hasPicture: true) == "It says 300 now.", "few enough")
        hunt.changed(to: 1e9, NumberAnswer(kind: .tooBig, most: 32767))
        check(hunt.step == .choose && hunt.note == .tooBig(32767) && hunt.note!.text.contains("32,767"), "too much for the game")
        hunt.changed(to: 9999, done(2, id: 1))
        var coins = FoundNumber(id: 1, name: "Coins", value: 9999, before: 300)
        check(hunt.step == .look(1) && hunt.title([coins]).contains("9,999") && hunt.isUnderway && hunt.note == nil, "changed")
        hunt.cameBack()
        check(hunt.step == .check(1), "did it work?")

        // Another number for the same one, from the list.
        hunt.edit(1)
        check(hunt.step == .edit(1) && hunt.title([coins]) == "What should Coins be?", "it has a name")
        hunt.edit(2)
        hunt.leaveEdit()
        check(hunt.step == .check(1), "back to where it was")
        hunt.edit(1)
        hunt.changed(to: 500, done(2), name: "Coins")
        check(hunt.step == .check(1) && hunt.note == .changed("Coins", "500") && hunt.note!.isGood, "changed again")
        hunt.edit(1)
        hunt.changed(to: 500, NumberAnswer(kind: .nothing))
        check(hunt.step == .check(1) && hunt.note == .gone && !hunt.note!.isGood, "the game threw it away")
        hunt.putBack("Coins", NumberAnswer(kind: .partly))
        check(hunt.step == .check(1) && hunt.note == .notAllBack("Coins") && !hunt.note!.isGood && !NumberAnswer(kind: .partly).isUndone, "it can be tried again")
        hunt.putBack("Coins", NumberAnswer(kind: .notNow))
        check(hunt.note == .notNow && !NumberAnswer(kind: .notNow).isUndone, "not yet")
        hunt.putBack("Coins", NumberAnswer(kind: .nothing))
        check(hunt.note == .gone && NumberAnswer(kind: .nothing).isUndone, "what is gone needs nothing more")
        hunt.putBack("Coins", done(2))
        check(hunt.note == .putBack("Coins") && hunt.note!.isGood && done(2).isUndone, "put back")
        hunt.startOver(.didNotWork)
        check(hunt.step == .ask && !hunt.isUnderway && hunt.note == .didNotWork, "from the beginning")
        coins.value = 90; coins.isTime = true
        check(coins.shown == "1:30", "a time stays a time")

        // In a hurry.
        hunt = NumberHunt()
        hunt.searched(said("600"), done(5))
        check(hunt.step == .play && hunt.canTryNow, "so few places may be tried at once")
        hunt.tryNow()
        check(hunt.step == .choose, "without another round")
        hunt.moreRounds()
        check(hunt.step == .play, "or not")
        hunt.searched(said("600"), done(5))
        check(hunt.step == .play && !hunt.hasMoved, "the same number again proves nothing")
        hunt = NumberHunt()
        hunt.searched(said("600"), done(11))
        hunt.tryNow()
        check(hunt.step == .play, "not with so many")

        // They all go along: copies.
        hunt = NumberHunt()
        hunt.searched(said("10"), done(5000))
        hunt.searched(said("9"), done(64))
        check(hunt.step == .play, "first time")
        hunt.searched(said("8"), done(64))
        check(hunt.isStuck && hunt.step == .choose, "another round wouldn't help")

        // What can go wrong.
        hunt = NumberHunt()
        hunt.searched(said("0"), NumberAnswer(kind: .everywhere))
        check(hunt.step == .ask && hunt.note == .zero, "nothing to go by")
        hunt.searched(said("350"), NumberAnswer(kind: .nothing))
        check(hunt.step == .ask && hunt.note == .notThere && hunt.seen.isEmpty, "not in the game")
        hunt.searched(said("350"), done(70))
        hunt.cameBack()
        hunt.searched(said("32"), NumberAnswer(kind: .nothing))
        check(hunt.step == .again && hunt.note == .notTogether("350", "32") && hunt.places == 70, "a slip of the finger costs nothing")
        hunt.searched(said("320"), done(1))
        check(hunt.step == .choose && hunt.note == nil && hunt.seen.map(\.value) == [350, 320], "then the right number")
        hunt.changed(to: 5, NumberAnswer(kind: .nothing))
        check(hunt.step == .ask && hunt.note == .gone, "gone in between")
        hunt.searched(said("350"), NumberAnswer(kind: .internet))
        check(hunt.step == .ask && hunt.note == .internet, "others play there too")
        hunt.searched(said("350"), NumberAnswer(kind: .notNow))
        check(hunt.note == .notNow, "not yet")
        check([.zero, .tooMany, .notThere, .notTogether("1", "2"), .tooBig(5), .internet, .notNow, .gone, .didNotWork, .changed("a", "1"), .putBack("a"), .notAllBack("a")].allSatisfy { (note: NumberHunt.Note) in !note.text.isEmpty }, "each has its words")
    }
}
