import UIKit
import XCTest

/// Walks through the real app, not a stand-in: library, game page, Files and Settings.
/// .github/workflows/file-editor.yml installs the simulator build and the made-up games of
/// make_library_fixture.py first. Each screen is attached to the results as a picture.
@MainActor
final class LibraryUITests: XCTestCase {
    var app: XCUIApplication!

    override func setUpWithError() throws {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        app = XCUIApplication(bundleIdentifier: "com.lfull.HydrogenVM")
        app.launchArguments = ["-whatsNew.seen", "9999"]   // no What's New page over the library
        app.launch()
    }

    func testDeviceClassic() { walkDevice("icons") }
    func testDeviceHolo() { walkDevice("android") }

    private func walkDevice(_ layout: String) {
        app.terminate()
        app.launchArguments += ["-library.layout", layout, "-device.lockOnStart", "NO"]
        app.launch()
        let holo = layout == "android"
        let home = holo ? app.buttons["Apps"].firstMatch : app.buttons["dock-settings"].firstMatch
        XCTAssertTrue(home.waitForExistence(timeout: 15))
        shot(layout + " Home")
        if holo { home.touch() }
        // iOS keeps the phone's own apps on the last Home page, Android in the drawer, by name.
        turn(to: "calculator")
        shot(layout + " applications")
        let apps = holo ? ["browser", "calculator", "calendar", "camera", "clock", "contacts", "photos", "messages", "music", "notes", "phone", "weather"]
                        : ["calculator", "notes", "clock", "weather", "music", "photos", "camera", "messages", "contacts", "calendar", "browser", "phone"]
        for item in apps {
            turn(to: item).touch()
            let close = app.buttons["desk-back"].firstMatch
            XCTAssertTrue(close.waitForExistence(timeout: 5))
            if item == "calculator" {
                for key in ["C","3","+","4","="] { app.buttons[key].firstMatch.touch() }
                XCTAssertEqual(app.staticTexts["calculation"].label, "7")
            }
            shot(layout + " " + item)
            close.touch()
            XCTAssertTrue(app.buttons["desk-" + item].firstMatch.waitForExistence(timeout: 5))
        }
        turn(to: "settings").touch()
        let looks = app.buttons["device-preferences"].firstMatch
        XCTAssertTrue(looks.waitForExistence(timeout: 8))
        shot(layout + " settings")
        looks.touch()
        XCTAssertTrue(app.switches["device-lock-on-start"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.switches["device-sounds"].exists, holo, "Only Android has sounds that are free to use.")
        shot(layout + " Home screen settings")
    }

    /// The icon of one of the phone's own apps, after the pages are turned to it.
    @discardableResult private func turn(to item: String) -> XCUIElement {
        let icon = app.buttons["desk-" + item].firstMatch
        for _ in 0..<6 where !(icon.waitForExistence(timeout: 1) && icon.isHittable) { app.swipeLeft() }
        for _ in 0..<6 where !(icon.exists && icon.isHittable) { app.swipeRight() }
        XCTAssertTrue(icon.isHittable, "desk-" + item)
        return icon
    }

    func testRecentShelf() {
        app.terminate()
        let games = (0..<10).map { "test.hydrogenvm.zone\($0)" }.joined(separator: "\n")
        app.launchArguments += ["-library.recentlyPlayed", games]
        app.launch()
        let first = app.buttons["recent-test.hydrogenvm.zone0"]
        XCTAssertTrue(first.waitForExistence(timeout: 15))
        shot("Recent games in the glass dock")
        let last = app.buttons["recent-test.hydrogenvm.zone9"]
        for _ in 0..<10 where !last.isHittable {
            let y = first.exists ? first.frame.midY : app.buttons["dock-settings"].frame.midY
            let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.65, dy: y / app.frame.height))
            start.press(forDuration: 0.1, thenDragTo: app.coordinate(withNormalizedOffset: CGVector(dx: 0.25, dy: y / app.frame.height)))
        }
        XCTAssertTrue(last.isHittable)
        XCTAssertTrue(app.buttons["dock-import"].isHittable && app.buttons["dock-settings"].isHittable)
    }

    func testHomePages() {
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 15))
        let dock = app.buttons["dock-import"]
        XCTAssertTrue(dock.isHittable)
        XCTAssertTrue(app.buttons["dock-settings"].isHittable)
        XCTAssertFalse(app.tabBars.firstMatch.exists && app.tabBars.firstMatch.isHittable)
        let position = dock.frame
        shot("Ocean home screen")
        app.swipeLeft()
        XCTAssertTrue(app.buttons["Page 2 of 3"].wait(for: \.isSelected, toEqual: true, timeout: 5))
        XCTAssertEqual(dock.frame, position)
        shot("Second home page")
        openGame("Zone 19")
        back()
        XCTAssertTrue(button("Zone 19").waitForExistence(timeout: 5))
    }

    func testWhatsNewShowsOnceAfterAnUpdate() {
        app.terminate()
        app.launchArguments = ["-whatsNew.seen", "2000-01-01"]
        app.launch()
        XCTAssertTrue(app.navigationBars["What's New"].waitForExistence(timeout: 15))
        shot("What's new")
        app.buttons["Done"].touch()
        XCTAssertTrue(app.navigationBars["What's New"].waitForNonExistence(timeout: 5))
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 5))
    }

    // MARK: Mods

    func testAModIsSwitchedOnAndOff() {
        openGame("Sky Racer")
        let mods = app.buttons["game-mods"]
        XCTAssertTrue(mods.waitForExistence(timeout: 5))
        XCTAssertTrue(mods.label.contains("1 added, all off"), mods.label)
        bring(mods)
        shot("Mod creator")
        mods.touch()
        let night = app.switches["mod-switch-Night sky"].firstMatch
        XCTAssertTrue(night.waitForExistence(timeout: 5))
        shot("Mods")
        // The row's middle is its name; the switch itself is at the right end.
        night.coordinate(withNormalizedOffset: CGVector(dx: 0.93, dy: 0.5)).touch()
        XCTAssertTrue(app.buttons["Start the modded save over…"].waitForExistence(timeout: 10), "The modded game has its own save.")
        XCTAssertTrue(night.comesTo("1"))
        shot("A mod that is on")
        // Its save has backups and files of its own.
        app.buttons["mods-files"].touch()
        XCTAssertTrue(app.navigationBars["Modded Files & Saves"].waitForExistence(timeout: 5))
        XCTAssertTrue(button("slot1.json").waitForExistence(timeout: 5), "It started as a copy of the normal save.")
        app.buttons["files-back-up"].touch()
        XCTAssertTrue(app.buttons["Restore"].firstMatch.waitForExistence(timeout: 10))
        shot("Modded files and saves")
        back()
        XCTAssertTrue(night.waitForExistence(timeout: 5))
        back()
        XCTAssertTrue(app.buttons["game-mods"].label.contains("1 of 1 on"), app.buttons["game-mods"].label)
        openRow("game-mods")
        night.coordinate(withNormalizedOffset: CGVector(dx: 0.93, dy: 0.5)).touch()
        XCTAssertTrue(night.comesTo("0"))
    }

    // MARK: Players, time machine, trophies

    func testEveryPlayerHasASaveOfTheirOwn() {
        openGame("Sky Racer")
        // The page looks for the time in the save's files, which takes a moment.
        let saved = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS 'Saved'"), object: app.buttons["game-files"])
        XCTAssertEqual(XCTWaiter().wait(for: [saved], timeout: 5), .completed, app.buttons["game-files"].label)
        app.buttons["game-players"].touch()
        XCTAssertTrue(app.buttons["players-new"].waitForExistence(timeout: 5))
        app.buttons["players-new"].touch()
        let name = app.alerts.textFields.firstMatch
        XCTAssertTrue(name.waitForExistence(timeout: 5))
        name.typeText("Lea")
        app.alerts.buttons["Start"].touch()
        XCTAssertTrue(button("Lea").waitForExistence(timeout: 10))
        XCTAssertTrue(button("Lea").wait(for: \.isSelected, toEqual: true, timeout: 5), "The new save plays next.")
        XCTAssertFalse(button("First save").isSelected)
        shot("Who plays")
        back()
        let players = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS 'Lea'"), object: app.buttons["game-players"])
        XCTAssertEqual(XCTWaiter().wait(for: [players], timeout: 5), .completed)
        openFiles()
        XCTAssertTrue(app.navigationBars["Files of Lea"].exists)
        XCTAssertFalse(button("slot1.json").exists, "It starts empty.")
        back()

        app.buttons["game-players"].touch()
        XCTAssertTrue(button("First save").waitForExistence(timeout: 5))
        button("First save").touch()
        XCTAssertTrue(button("First save").wait(for: \.isSelected, toEqual: true, timeout: 5))
        app.buttons["More for Lea"].touch()
        app.buttons["Delete…"].touch()
        XCTAssertTrue(app.alerts.buttons["Delete Save"].waitForExistence(timeout: 5), "Deleting asks first.")
        shot("Delete a save")
        app.alerts.buttons["Delete Save"].touch()
        XCTAssertTrue(button("Lea").waitForNonExistence(timeout: 10))
        back()
        openFiles()
        XCTAssertTrue(isListed("slot1.json"), "The first save is as it was.")
    }

    func testTimeMachineAndTrophies() {
        openGame("Sky Racer")
        app.buttons["game-trophies"].touch()
        XCTAssertTrue(app.switches["trophies-keep"].waitForExistence(timeout: 5))
        XCTAssertTrue(anything("Ten laps").waitForExistence(timeout: 5))
        XCTAssertTrue(anything("Best lap").exists)
        shot("Trophies")
        back()
        let date = app.buttons["game-date"]
        for _ in 0..<4 where !date.isHittable { app.swipeUp() }
        shot("What the game sees")
        XCTAssertTrue(anything("iPad version").exists)
        XCTAssertTrue(app.descendants(matching: .any)["game-language"].waitForExistence(timeout: 5))
        date.touch()
        XCTAssertTrue(button("Christmas").waitForExistence(timeout: 5))
        button("Christmas").touch()
        if !app.buttons["date-today"].waitForExistence(timeout: 5) { button("Halloween").touch() }   // today is Christmas
        XCTAssertTrue(app.buttons["date-today"].waitForExistence(timeout: 5))
        shot("Time machine")
        app.buttons["date-today"].touch()
        XCTAssertTrue(app.buttons["date-today"].waitForNonExistence(timeout: 5))
    }

    // MARK: The play diary

    /// The made-up diary: 4 h 12 min on five visits, three days in a row up to yesterday.
    func testThePlayDiary() {
        XCTAssertTrue(app.buttons["library-diary"].waitForExistence(timeout: 15))
        app.buttons["library-diary"].touch()
        XCTAssertTrue(anything("4 h 12 min").waitForExistence(timeout: 5))
        XCTAssertTrue(anything("in the last 7 days").exists)
        let streak = anything("Days in a row")
        XCTAssertTrue(streak.exists)
        shot("Play diary")
        let racer = app.descendants(matching: .any)["diary-game-test.hydrogenvm.skyracer"].firstMatch
        scroll(to: racer)
        XCTAssertTrue(racer.label.contains("3 h 21 min"), racer.label)
        let year = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'diary-year-'")).firstMatch
        scroll(to: year)
        shot("Play diary, further down")
        year.touch()
        XCTAssertTrue(app.buttons["year-share"].waitForExistence(timeout: 5))
        shot("The year in games")
        back()
        back()
        openGame("Sky Racer")
        XCTAssertTrue(anything("Played 3 h 21 min").waitForExistence(timeout: 5))
    }

    // MARK: Looks, the museum, the workshop, remixes

    func testLooks() {
        openGame("Sky Racer")
        let row = app.buttons["game-look"]
        scroll(to: row)
        row.touch()
        let compare = app.descendants(matching: .any)["look-compare"]
        XCTAssertTrue(compare.waitForExistence(timeout: 10), "The picture the game starts with is there to compare.")
        let after = { Int((compare.value as? String ?? "").prefix { $0.isNumber }) ?? -1 }
        let settles = { (range: ClosedRange<Int>) in
            for _ in 0..<10 where !range.contains(after()) { Thread.sleep(forTimeInterval: 0.5) }
            return range.contains(after())
        }
        XCTAssertEqual(after(), 50)
        drag(compare, from: 0.5, to: 0.8)
        XCTAssertTrue(app.navigationBars["Sharper and looks"].exists, "A drag to the right moves the line, and doesn't go back.")
        XCTAssertTrue(settles(15...25), "\(after())")
        drag(compare, from: 0.8, to: 0.3)
        XCTAssertTrue(settles(65...75), "\(after())")
        let list = app.collectionViews.firstMatch
        for look in ["old-tv", "comic"] {   // from the top down
            let row = app.buttons["look-\(look)"]
            scroll(to: row, in: list)
            row.touch()
            XCTAssertTrue(row.wait(for: \.isSelected, toEqual: true, timeout: 5))
            XCTAssertTrue(compare.isHittable, "The picture stays while the choices scroll.")
            shot("Looks, \(look)")
        }
        back()
        XCTAssertTrue(app.buttons["game-look"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["game-look"].label.contains("Comic"), app.buttons["game-look"].label)
        app.buttons["game-look"].touch()
        XCTAssertTrue(compare.waitForExistence(timeout: 10))
        scroll(to: app.buttons["look-none"], in: app.collectionViews.firstMatch)
        app.buttons["look-none"].touch()
        XCTAssertTrue(app.buttons["look-none"].wait(for: \.isSelected, toEqual: true, timeout: 5))
    }

    func testEnhanceForMeCanBeTakenBack() {
        openGame("Sky Racer")
        let row = app.buttons["game-enhance"]
        scroll(to: row)
        XCTAssertTrue(row.label.contains("while you play"), row.label)
        row.touch()
        let trying = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS 'the sharpest picture and crisp edges'"), object: row)
        XCTAssertEqual(XCTWaiter().wait(for: [trying], timeout: 5), .completed, row.label)
        shot("Enhance for me")
        // Whoever moves a switch by hand knows better. Moved back, it goes on.
        let fill = anything("Gives the game a taller screen")
        scroll(to: fill)
        // Clear of the tab bar, with the row above it still on the screen.
        if fill.frame.maxY > app.tabBars.firstMatch.frame.minY { drag(app, from: CGVector(dx: 0.5, dy: 0.7), to: CGVector(dx: 0.5, dy: 0.5)) }
        XCTAssertTrue(fill.comesTo("0"), "The full screen is only offered. \(String(describing: fill.value))")
        fill.coordinate(withNormalizedOffset: CGVector(dx: 0.94, dy: 0.5)).touch()
        let dropped = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS 'while you play'"), object: row)
        XCTAssertEqual(XCTWaiter().wait(for: [dropped], timeout: 5), .completed, row.label)
        fill.coordinate(withNormalizedOffset: CGVector(dx: 0.94, dy: 0.5)).touch()
        let again = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS 'the sharpest picture'"), object: row)
        XCTAssertEqual(XCTWaiter().wait(for: [again], timeout: 5), .completed, row.label)
        row.touch()
        XCTAssertTrue(app.buttons["Undo"].waitForExistence(timeout: 5))
        app.buttons["Undo"].touch()
        let undone = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS 'while you play'"), object: row)
        XCTAssertEqual(XCTWaiter().wait(for: [undone], timeout: 5), .completed, row.label)
    }

    func testMuseumAndWorkshop() {
        openGame("Sky Racer")
        openRow("game-museum")
        let red = app.buttons["museum-Red plane"]
        XCTAssertTrue(red.waitForExistence(timeout: 10), "Figures are cut out of their sheet.")
        XCTAssertTrue(app.buttons["museum-Blue plane"].exists)
        shot("Museum, figures")
        red.touch()
        XCTAssertTrue(app.buttons["picture-choose"].waitForExistence(timeout: 5))
        shot("Museum, a figure")
        app.buttons["Done"].touch()
        XCTAssertTrue(app.buttons["picture-choose"].waitForNonExistence(timeout: 5))
        app.buttons["Songs"].touch()
        XCTAssertTrue(app.buttons["museum-Theme"].waitForExistence(timeout: 5))
        app.buttons["Sounds"].touch()
        XCTAssertTrue(app.buttons["museum-Jump"].waitForExistence(timeout: 5))
        shot("Museum, sounds")
        app.buttons["museum-play-Jump"].touch()

        // The crash is heard in the place of the jump.
        app.buttons["museum-Jump"].touch()
        XCTAssertTrue(app.buttons["sound-swap"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["sound-record"].exists)
        shot("Workshop, a sound")
        app.buttons["sound-swap"].touch()
        XCTAssertTrue(app.buttons["sound-other-Crash"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["sound-other-Jump"].exists)
        app.buttons["sound-other-Crash"].touch()
        XCTAssertTrue(app.buttons["sound-use"].waitForExistence(timeout: 5))
        app.buttons["sound-use"].touch()
        XCTAssertTrue(app.buttons["sound-undo"].waitForExistence(timeout: 15), "It is the player's now.")
        shot("Workshop, changed")
        app.buttons["Done"].touch()
        XCTAssertTrue(anything("Yours").waitForExistence(timeout: 5))
        back()
        openRow("game-mods")
        XCTAssertTrue(app.switches["mod-switch-My mod"].waitForExistence(timeout: 5), "What is made in the workshop is a mod.")
        shot("My mod")
        app.buttons["More for My mod"].touch()
        app.buttons["Share…"].touch()
        XCTAssertTrue(app.alerts["This one can't be shared"].waitForExistence(timeout: 5), "The crash is the game's own sound.")
        app.alerts.buttons["OK"].touch()
        back()
        openRow("game-museum")
        XCTAssertTrue(app.buttons["Sounds"].waitForExistence(timeout: 10))
        app.buttons["Sounds"].touch()
        app.buttons["museum-Jump"].touch()
        XCTAssertTrue(app.buttons["sound-undo"].waitForExistence(timeout: 5))
        app.buttons["sound-undo"].touch()
        XCTAssertTrue(app.buttons["sound-undo"].waitForNonExistence(timeout: 15))
    }

    /// Most games keep their pictures and sounds in one large file. The museum finds them in there, and changes them there.
    func testAMuseumInsideOneFile() {
        openGame("Block Quest")
        openRow("game-museum")
        XCTAssertTrue(app.buttons["museum-World"].waitForExistence(timeout: 10), "A picture that no file name speaks of.")
        shot("Museum, inside a larger file")
        app.buttons["Sounds"].touch()
        let sound = app.buttons["museum-World 1"]
        XCTAssertTrue(sound.waitForExistence(timeout: 5))
        sound.touch()
        XCTAssertTrue(app.buttons["sound-swap"].waitForExistence(timeout: 5))
        app.buttons["sound-swap"].touch()
        XCTAssertTrue(app.buttons["sound-other-World 2"].waitForExistence(timeout: 5))
        app.buttons["sound-other-World 2"].touch()
        XCTAssertTrue(app.buttons["sound-use"].waitForExistence(timeout: 5))
        app.buttons["sound-use"].touch()
        let undo = app.buttons["sound-undo"]
        XCTAssertTrue(undo.waitForExistence(timeout: 15), "It lies in the large file now.")
        shot("Workshop, a sound inside a larger file")
        undo.touch()
        XCTAssertTrue(undo.waitForNonExistence(timeout: 15))
    }

    /// A remix has ten letters that make it again, and nonsense is refused.
    func testRemixCodes() {
        openGame("Sky Racer")
        openRow("game-remix")
        let comic = app.buttons["remix-comic"], make = app.buttons["remix-make"], code = app.staticTexts["remix-code"], enter = app.buttons["remix-type-code"]
        XCTAssertTrue(comic.waitForExistence(timeout: 10))
        bring(comic)
        comic.touch()
        bring(make)
        make.touch()
        XCTAssertTrue(app.alerts["The remix is ready"].waitForExistence(timeout: 60))
        app.alerts["The remix is ready"].buttons.firstMatch.touch()
        XCTAssertTrue(comic.waitForNonExistence(timeout: 5), "The page closes when the remix is ready, and the museum is behind it.")
        app.buttons["museum-remix"].touch()
        XCTAssertTrue(comic.waitForExistence(timeout: 10))
        bring(code)
        let letters = code.label
        XCTAssertEqual(letters.count, 11, letters)
        shot("Remix code")
        func type(_ text: String) {
            bring(enter)
            enter.touch()
            let field = app.alerts["Remix code"].textFields.firstMatch
            XCTAssertTrue(field.waitForExistence(timeout: 5))
            field.touch()
            if let old = field.value as? String, old.contains("AAAA") { field.typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: old.count)) }
            field.typeText(text)
            app.alerts["Remix code"].buttons["Make it"].touch()
        }
        type("AAAAA-AAAAA")
        let ok = app.alerts.buttons["OK"]
        XCTAssertTrue(ok.waitForExistence(timeout: 5))
        ok.touch()
        type(letters)
        XCTAssertTrue(app.alerts["The remix is ready"].waitForExistence(timeout: 60))
        app.alerts["The remix is ready"].buttons.firstMatch.touch()
        // Off again: with a mod on, the game has another save, and the tests after this one look at the normal one.
        XCTAssertTrue(comic.waitForNonExistence(timeout: 5))
        app.buttons["museum-remix"].touch()
        XCTAssertTrue(comic.waitForExistence(timeout: 10))
        let remove = app.buttons["remix-remove"]
        bring(remove)
        remove.touch()
        XCTAssertTrue(remove.waitForNonExistence(timeout: 30))
    }

    func testCapturedTexturesAndFocusedRemix() {
        openGame("Sky Racer")
        openRow("game-museum")
        let gallery = app.buttons["museum-captured"]
        XCTAssertTrue(gallery.waitForExistence(timeout: 10))
        gallery.touch()
        XCTAssertTrue(app.navigationBars["Captured textures"].waitForExistence(timeout: 5))
        app.buttons["catch-close"].touch()
        let remix = app.buttons["museum-remix"]
        XCTAssertTrue(remix.waitForExistence(timeout: 10))
        remix.touch()
        let focused = app.buttons["Focused"]
        bring(focused)
        focused.touch()
        XCTAssertTrue(focused.isSelected)
        let pictures = app.switches["remix-pictures"].firstMatch
        bring(pictures)
        XCTAssertTrue(pictures.comesTo("1"), "Focused should actually turn on picture swaps")
        shot("Focused remix")
    }

    func testRemix() {
        openGame("Sky Racer")
        openRow("game-museum")
        XCTAssertTrue(app.buttons["museum-remix"].waitForExistence(timeout: 10))
        app.buttons["museum-remix"].touch()
        XCTAssertTrue(app.buttons["remix-comic"].waitForExistence(timeout: 5))
        scroll(to: app.buttons["remix-comic"])
        app.buttons["remix-comic"].touch()
        shot("Remix, comic")
        // The planes give way to a picture of the other game.
        let list = app.collectionViews.firstMatch, mixed = app.switches["remix-pictures"].firstMatch
        scroll(to: mixed, in: list)
        mixed.coordinate(withNormalizedOffset: CGVector(dx: 0.93, dy: 0.5)).touch()
        XCTAssertTrue(mixed.comesTo("1"))
        for choice in ["remix-from-picked", "remix-game-Block Quest"] {
            scroll(to: app.buttons[choice], in: list)
            app.buttons[choice].touch()
        }
        shot("Remix, from another game")
        let make = app.buttons["remix-make"]
        scroll(to: make)
        make.touch()
        XCTAssertTrue(app.alerts["The remix is ready"].waitForExistence(timeout: 60))
        app.alerts.buttons["OK"].touch()
        XCTAssertTrue(app.buttons["museum-remix"].waitForExistence(timeout: 5))
        back()
        openRow("game-mods")
        XCTAssertTrue(app.switches["mod-switch-Remix: Comic, Mixed-up pictures from other games"].waitForExistence(timeout: 5))
        shot("A remix among the mods")
        back()
        // And off again. Its button on the game's page leads straight to it.
        openRow("game-remix")
        let remove = app.buttons["remix-remove"]
        XCTAssertTrue(app.buttons["remix-none"].waitForExistence(timeout: 10))
        scroll(to: remove)
        remove.touch()
        XCTAssertTrue(remove.waitForNonExistence(timeout: 30))
    }

    // MARK: Save editor and tweaks

    /// Coins with a tap, and back again, with the save as it was among the backups.
    func testTheSaveEditor() {
        openGame("Sky Racer")
        app.buttons["game-save-editor"].touch()
        let coins = value("Coins")
        XCTAssertTrue(coins.waitForExistence(timeout: 10))
        shot("Save editor")
        coins.touch()
        let field = app.textFields["value-field"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        shot("Save editor, another number")
        app.buttons["value-idea-999,999"].touch()
        app.buttons["value-change"].touch()
        XCTAssertTrue(app.staticTexts["Was 1,250"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.staticTexts["999,999"].exists)
        shot("Save editor, changed")
        app.buttons["value-undo-Coins"].touch()
        XCTAssertTrue(app.staticTexts["Was 1,250"].waitForNonExistence(timeout: 10))
        XCTAssertTrue(app.staticTexts["1,250"].exists)
        // A switch in the preferences
        app.buttons["save-file-test.hydrogenvm.skyracer.plist"].touch()
        XCTAssertTrue(value("Music").waitForExistence(timeout: 5))
        shot("Save editor, one file")
        back()
        back()
        openFiles()
        XCTAssertTrue(anything("Before editing").waitForExistence(timeout: 10))
    }

    /// A number in a file that only the game can read: the first step.
    func testFindingANumberInASave() {
        openGame("Sky Racer")
        app.buttons["game-save-editor"].touch()
        let hunt = app.buttons["save-hunt"]
        XCTAssertTrue(value("Coins").waitForExistence(timeout: 10))
        scroll(to: hunt)
        hunt.touch()
        let field = app.textFields["hunt-number"]
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.touch()
        field.typeText("4210")
        app.buttons["hunt-look"].touch()
        XCTAssertTrue(app.buttons["hunt-over"].waitForExistence(timeout: 10))
        shot("Save editor, a number to find")
        app.buttons["hunt-over"].touch()
        XCTAssertTrue(app.buttons["hunt-over"].waitForNonExistence(timeout: 5))
        app.buttons["Done"].firstMatch.touch()
    }

    /// Twice the damage is a mod, and gone again.
    func testGameTweaks() {
        openGame("Sky Racer")
        openRow("game-tweaks")
        let damage = app.buttons["tweak-damage"]
        XCTAssertTrue(damage.waitForExistence(timeout: 10))
        damage.touch()
        app.buttons["×2"].touch()
        shot("Game tweaks")
        let list = app.collectionViews.firstMatch, make = app.buttons["tweaks-make"]
        scroll(to: app.buttons["tweaks-fine-damage"], in: list)
        app.buttons["tweaks-fine-damage"].touch()
        app.buttons["tweaks-family-Damage"].touch()
        XCTAssertTrue(app.buttons["tweak-value-Red baron"].waitForExistence(timeout: 5))
        shot("Game tweaks, one by one")
        back()
        back()
        scroll(to: make, in: list)
        make.touch()
        XCTAssertTrue(app.alerts["The tweaks are on"].waitForExistence(timeout: 30))
        app.alerts.buttons["OK"].touch()
        back()
        openRow("game-mods")
        XCTAssertTrue(app.switches["mod-switch-Tweaks: Damage ×2"].waitForExistence(timeout: 5))
        back()
        openRow("game-tweaks")
        let remove = app.buttons["tweaks-remove"]
        XCTAssertTrue(damage.waitForExistence(timeout: 10))
        scroll(to: remove, in: list)
        remove.touch()
        XCTAssertTrue(remove.waitForNonExistence(timeout: 30))
    }

    /// The game was updated since its tweaks were made: the same ones can be made again. It is the game that
    /// `testDeletingAGameAsksFirst` deletes later on.
    func testAnUpdateAsksForTheTweaksAgain() {
        openGame("Cave Diver")
        let mods = app.buttons["game-mods"]
        XCTAssertTrue(mods.waitForExistence(timeout: 5))
        XCTAssertTrue(mods.label.contains("the game changed"), mods.label)
        openRow("game-mods")
        let again = app.buttons["Switch the mods on again"]
        XCTAssertTrue(again.waitForExistence(timeout: 5))
        again.touch()
        let notice = app.alerts.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "Make it again under Game tweaks")).firstMatch
        XCTAssertTrue(notice.waitForExistence(timeout: 30), "It says what to do.")
        shot("Mods after an update of the game")
        app.alerts.buttons["OK"].touch()
        let row = app.buttons["mods-tweaks"], make = app.buttons["tweaks-make"]
        scroll(to: row, in: app.collectionViews.firstMatch)
        row.touch()
        XCTAssertTrue(app.buttons["tweak-damage"].waitForExistence(timeout: 10))
        scroll(to: make, in: app.collectionViews.firstMatch)
        XCTAssertEqual(make.label, "Make them again")
        XCTAssertTrue(make.isEnabled)
        shot("Game tweaks after an update of the game")
        make.touch()
        XCTAssertTrue(app.alerts["The tweaks are on"].waitForExistence(timeout: 30))
        app.alerts.buttons["OK"].touch()
        let isOff = XCTNSPredicateExpectation(predicate: NSPredicate(format: "isEnabled == false"), object: make)
        XCTAssertEqual(XCTWaiter().wait(for: [isOff], timeout: 5), .completed, "They fit the game now.")
    }

    // MARK: Library and game page

    func testLibraryLeadsToTheGamePageAndItsFiles() {
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 15))
        XCTAssertTrue(button("Block Quest").exists)
        shot("Library")
        XCTAssertTrue(clockIsWhite(), "The bar under it is dark.")
        openGame("Sky Racer")
        XCTAssertTrue(app.buttons["Play"].isEnabled)
        XCTAssertTrue(clockIsWhite(), "The bar under it is dark.")
        XCTAssertGreaterThan(app.buttons["BackButton"].firstMatch.frame.width, 60, "It says where it leads.")
        XCTAssertTrue(app.staticTexts["To pause or quit, hold three fingers on the screen for a moment."].exists)
        shot("Game page")
        app.swipeUp()
        shot("Game page, lower part")
        app.swipeDown()
        openFiles()
        shot("Files")
        XCTAssertGreaterThan(app.buttons["BackButton"].firstMatch.frame.width, 60, "It says where it leads.")
        XCTAssertTrue(isListed("slot1.json"))
        XCTAssertTrue(isListed("test.hydrogenvm.skyracer.plist"))
        back()
        back()
        XCTAssertTrue(button("Block Quest").waitForExistence(timeout: 5))
    }

    func testAGameThatCannotRunSaysWhy() {
        openGame("Block Quest")
        XCTAssertFalse(app.buttons["Play"].isEnabled)
        let reason = app.staticTexts.matching(NSPredicate(format: "label CONTAINS '64-bit only'")).firstMatch
        XCTAssertTrue(reason.exists)
        shot("Game that can't run")
    }

    func testDeletingAGameAsksFirst() {
        func ask(_ picture: String? = nil) {
            button("Cave Diver").press(forDuration: 1.2)
            XCTAssertTrue(app.buttons["Delete…"].waitForExistence(timeout: 5))
            if let picture { shot(picture) }
            app.buttons["Delete…"].touch()
            XCTAssertTrue(app.buttons["Delete Game"].waitForExistence(timeout: 5))
        }
        XCTAssertTrue(button("Cave Diver").waitForExistence(timeout: 15))
        ask("Game menu")
        shot("Delete game question")
        app.alerts.buttons["Cancel"].touch()
        XCTAssertTrue(app.alerts.firstMatch.waitForNonExistence(timeout: 5))
        XCTAssertTrue(button("Cave Diver").exists, "Cancel keeps the game.")
        ask()
        app.buttons["Delete Game"].touch()
        XCTAssertTrue(button("Cave Diver").waitForNonExistence(timeout: 10))
        XCTAssertTrue(button("Sky Racer").exists)
    }

    func testSettingsHoldsEverythingForAllGames() {
        XCTAssertTrue(app.buttons["dock-settings"].waitForExistence(timeout: 15))
        app.buttons["dock-settings"].touch()
        XCTAssertTrue(app.switches["Keep imported files"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.switches["Retry crashed games in Safe Mode"].exists)
        shot("Settings")
        XCTAssertTrue(clockIsWhite(), "The bar under it is dark.")
        XCTAssertTrue(app.switches["settings-save-that"].exists)
        app.swipeUp()
        XCTAssertTrue(app.buttons["settings-backup-folder"].waitForExistence(timeout: 5))
        shot("Settings, lower part")
        let reports = app.buttons["Problem reports"]
        scroll(to: reports)
        reports.touch()
        XCTAssertTrue(app.navigationBars["Problem reports"].waitForExistence(timeout: 5))
        shot("Problem reports")
        back()
        app.buttons["Advanced"].touch()
        XCTAssertTrue(app.switches["Continue past missing functions"].waitForExistence(timeout: 5))
        shot("Advanced")
        back()
        scroll(to: app.buttons["Check this iPhone"])
        app.buttons["Check this iPhone"].touch()
        XCTAssertTrue(app.buttons["Run self-test"].waitForExistence(timeout: 5))
        app.tabBars.buttons["Library"].touch()
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 5))
    }

    func testTheWallpaperChanges() {
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 15))
        app.buttons["dock-settings"].touch()
        let row = app.buttons["settings-wallpaper"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.touch()
        let rain = app.buttons["wallpaper-rain"]
        XCTAssertTrue(rain.waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["wallpaper-ocean"].isSelected)
        rain.touch()
        XCTAssertTrue(rain.wait(for: \.isSelected, toEqual: true, timeout: 5))
        shot("Wallpapers")
        back()
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        XCTAssertTrue(row.label.contains("Rain"), row.label)
        app.tabBars.buttons["Library"].touch()
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 5))
        shot("Home screen with rain")
    }

    // MARK: Files

    func testADeletedSaveComesBackFromABackup() {
        openGame("Sky Racer")
        openFiles()
        app.buttons["files-back-up"].touch()
        XCTAssertTrue(app.buttons["Restore"].firstMatch.waitForExistence(timeout: 10))
        shot("Files with a backup")

        openDocuments()
        shot("Folder")
        button("slots").touch()
        XCTAssertTrue(button("slot1.json").waitForExistence(timeout: 5))
        button("slot1.json").swipeLeft()
        app.buttons["Delete"].firstMatch.touch()
        XCTAssertTrue(app.buttons["Delete File"].waitForExistence(timeout: 5), "Deleting asks first.")
        XCTAssertTrue(button("slot1.json").exists, "Nothing is gone before the answer.")
        shot("Delete file question")
        app.buttons["Delete File"].touch()
        XCTAssertTrue(button("slot1.json").waitForNonExistence(timeout: 10))
        back()
        back()

        // The page is still where it was left, at its end.
        for _ in 0..<4 where !app.buttons["Restore"].firstMatch.isHittable { app.swipeDown() }
        app.buttons["Restore"].firstMatch.touch()
        XCTAssertTrue(app.buttons["Restore Backup"].waitForExistence(timeout: 5))
        shot("Restore question")
        app.buttons["Restore Backup"].touch()
        // What the restore replaced is a backup of its own.
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Before a restore'")).firstMatch
            .waitForExistence(timeout: 10))
        XCTAssertTrue(isListed("slot1.json"))
    }

    func testResettingCanBackUpFirst() {
        openGame("Sky Racer")
        let reset = button("Reset game")
        for _ in 0..<4 where !reset.isHittable { app.swipeUp() }
        reset.touch()
        XCTAssertTrue(app.buttons["Back Up, Then Reset"].waitForExistence(timeout: 5))
        shot("Reset question")
        app.buttons["Back Up, Then Reset"].touch()
        for _ in 0..<4 where !app.buttons["game-files"].isHittable { app.swipeDown() }
        openFiles()
        XCTAssertFalse(button("slot1.json").exists)
        let backup = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Before reset'")).firstMatch
        XCTAssertTrue(backup.waitForExistence(timeout: 10))
        shot("Files after a reset")
        app.buttons["Restore"].firstMatch.touch()
        app.buttons["Restore Backup"].touch()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Before a restore'")).firstMatch
            .waitForExistence(timeout: 10))
        XCTAssertTrue(isListed("slot1.json"), "The backup brings the saves back.")
    }

    func testSelectingSeveralFiles() {
        openGame("Sky Racer")
        openFiles()
        openDocuments()
        app.buttons["folder-options"].touch()
        shot("Folder menu")
        app.buttons["Select"].touch()
        XCTAssertTrue(app.buttons["Select all"].waitForExistence(timeout: 5))
        app.buttons["Select all"].touch()
        XCTAssertTrue(app.navigationBars["3 selected"].waitForExistence(timeout: 5))
        shot("Selecting")
        app.buttons["Delete"].firstMatch.touch()
        XCTAssertTrue(app.buttons["Delete 3 Items"].waitForExistence(timeout: 5), "Deleting several asks first.")
    }

    func testFindingAndEditingAFile() {
        openGame("Sky Racer")
        openFiles()
        let search = app.searchFields["Find a file"]
        if !search.waitForExistence(timeout: 2) || !search.isHittable { app.swipeDown() }
        search.touch()
        search.typeText("SLOT1")
        XCTAssertTrue(app.staticTexts["1 found"].waitForExistence(timeout: 10))
        shot("Search")
        button("slot1.json").touch()
        XCTAssertTrue(app.buttons["save-changes"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.navigationBars["slot1.json"].exists, "The editor says which file is open.")
        shot("Editor")
        app.buttons["file-options"].touch()
        XCTAssertTrue(app.buttons["Earlier versions"].waitForExistence(timeout: 5))
        shot("Editor menu")
    }

    /// The workflow runs this one by itself, after it has switched the simulator to dark.
    func testDarkAppearance() {
        openGame("Sky Racer")
        XCTAssertLessThan(brightness(), 0.5, "The app follows the phone's dark appearance.")
        shot("Dark game page")
        openFiles()
        shot("Dark Files")
        app.tabBars.buttons["Settings"].touch()
        XCTAssertTrue(app.switches["Keep imported files"].waitForExistence(timeout: 5))
        shot("Dark Settings")
        app.tabBars.buttons["Library"].touch()
        for _ in 0..<3 where !app.buttons["library-diary"].exists { back() }
        app.buttons["library-diary"].touch()
        XCTAssertTrue(anything("in the last 7 days").waitForExistence(timeout: 5))
        shot("Dark play diary")
        // This test is the last one of all, so the diary can go: first each game, and then what couldn't be read.
        for game in ["skyracer", "blockquest"] {
            let row = app.descendants(matching: .any)["diary-game-test.hydrogenvm.\(game)"].firstMatch
            scroll(to: row)
            row.swipeLeft()
            let forget = app.buttons["Forget"].firstMatch
            if forget.waitForExistence(timeout: 3) { forget.touch() }   // a long swipe does it by itself
            XCTAssertTrue(row.waitForNonExistence(timeout: 5))
        }
        XCTAssertTrue(anything("Nothing here yet").waitForExistence(timeout: 5))
        let clear = app.buttons["diary-clear"]
        scroll(to: clear)
        XCTAssertTrue(clear.exists, "There is still one that can't be read.")
        clear.touch()
        XCTAssertTrue(app.alerts["Clear the diary?"].waitForExistence(timeout: 5))
        app.alerts.buttons["Clear It"].touch()
        XCTAssertTrue(clear.waitForNonExistence(timeout: 5), "Nothing is left to clear.")
    }

    // MARK: Helpers

    /// The average brightness of the whole screen, 0 (black) to 1 (white).
    private func brightness() -> Double {
        guard let picture = app.screenshot().image.cgImage,
              let context = CGContext(data: nil, width: 1, height: 1, bitsPerComponent: 8, bytesPerRow: 4,
                                      space: CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return 1 }
        context.interpolationQuality = .medium
        context.draw(picture, in: CGRect(x: 0, y: 0, width: 1, height: 1))
        guard let pixel = context.data?.assumingMemoryBound(to: UInt8.self) else { return 1 }
        return (Double(pixel[0]) + Double(pixel[1]) + Double(pixel[2])) / 765
    }

    /// A button whose label starts with `text`: rows read out their name first, then the details.
    private func button(_ text: String) -> XCUIElement {
        app.buttons.matching(NSPredicate(format: "label BEGINSWITH %@", text)).firstMatch
    }

    /// Whatever kind of element says that.
    private func anything(_ text: String) -> XCUIElement {
        app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", text)).firstMatch
    }

    /// A row of the save editor, by its own mark: what it says are several texts.
    private func value(_ name: String) -> XCUIElement { app.descendants(matching: .any).matching(identifier: "value-" + name).firstMatch }

    /// A row on this page or further down: a list only has the rows that show.
    private func isListed(_ name: String) -> Bool {
        if button(name).waitForExistence(timeout: 5) { return true }
        for _ in 0..<4 {
            app.swipeUp()
            if button(name).waitForExistence(timeout: 1) { return true }
        }
        return false
    }

    /// Down the page until it can be tapped: a list only has the rows that show, and the bar at the bottom covers some.
    private func scroll(to element: XCUIElement, in list: XCUIElement? = nil) {
        for _ in 0..<(list == nil ? 5 : 12) where !(element.exists && element.isHittable && (list == nil || element.frame.maxY < app.frame.maxY - 40)) {
            // At the lower edge the phone takes the touch itself. A swipe through a short list would go past it.
            if let list { drag(list, from: CGVector(dx: 0.5, dy: 0.6), to: CGVector(dx: 0.5, dy: 0.35)) } else { app.swipeUp() }
        }
    }

    /// From one place of it to another, from left to right in 0...1, slowly and to a stop.
    private func drag(_ element: XCUIElement, from: Double, to: Double) {
        drag(element, from: CGVector(dx: from, dy: 0.6), to: CGVector(dx: to, dy: 0.6))
    }

    private func drag(_ element: XCUIElement, from: CGVector, to: CGVector) {
        element.coordinate(withNormalizedOffset: from)
            .press(forDuration: 0.05, thenDragTo: element.coordinate(withNormalizedOffset: to), withVelocity: .slow, thenHoldForDuration: 0.3)
    }

    private func openGame(_ name: String) {
        XCTAssertTrue(button(name).waitForExistence(timeout: 15))
        button(name).touch()
        XCTAssertTrue(app.buttons["game-files"].waitForExistence(timeout: 5))
    }

    /// A row on the game's page, wherever it is: the page may have been left further down.
    private func openRow(_ id: String) {
        let row = app.buttons[id]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        bring(row)
        row.touch()
    }
    /// A long page makes its rows only when they come into sight: one that isn't there yet is further down.
    private func bring(_ row: XCUIElement) {
        for _ in 0..<12 where !(row.exists && row.isHittable) {
            let isAbove = row.exists && row.frame.midY < app.frame.midY
            drag(app, from: CGVector(dx: 0.5, dy: isAbove ? 0.4 : 0.6), to: CGVector(dx: 0.5, dy: isAbove ? 0.65 : 0.35))
        }
    }

    private func openFiles() {
        app.buttons["game-files"].touch()
        XCTAssertTrue(app.buttons["files-back-up"].waitForExistence(timeout: 5))
        _ = app.staticTexts["Preferences"].waitForExistence(timeout: 3)   // the lists are read in the background
    }

    private func openDocuments() {
        let place = app.buttons["files-place-documents"]
        for _ in 0..<4 where !place.isHittable { app.swipeUp() }
        place.touch()
        XCTAssertTrue(button("slots").waitForExistence(timeout: 5))
    }

    private func back() { app.buttons["BackButton"].firstMatch.touch() }

    /// White digits on the dark status strip, wherever they stand beside the camera.
    private func clockIsWhite() -> Bool {
        guard let screen = XCUIScreen.main.screenshot().image.cgImage else { return false }
        let strip = app.descendants(matching: .any)["device-status"].firstMatch
        guard strip.exists else { return false }
        let scale = CGFloat(screen.width) / app.frame.width
        let clock = strip.frame
        guard let part = screen.cropping(to: clock.applying(CGAffineTransform(scaleX: scale, y: scale))) else { return false }
        let wide = part.width, high = part.height
        var greys = [UInt8](repeating: 128, count: wide * high)
        let isDrawn = greys.withUnsafeMutableBytes { bytes in
            guard let paper = CGContext(data: bytes.baseAddress, width: wide, height: high, bitsPerComponent: 8, bytesPerRow: wide,
                                        space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue) else { return false }
            paper.draw(part, in: CGRect(x: 0, y: 0, width: wide, height: high))
            return true
        }
        return isDrawn && greys.count(where: { $0 > 225 }) > 10 && greys.count(where: { $0 < 170 }) > greys.count / 2
    }

    private func shot(_ name: String) {
        let picture = XCTAttachment(screenshot: app.screenshot())
        picture.name = name
        picture.lifetime = .keepAlways
        add(picture)
    }
}
