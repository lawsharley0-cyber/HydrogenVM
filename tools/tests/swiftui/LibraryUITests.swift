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

    func testWhatsNewShowsOnceAfterAnUpdate() {
        app.terminate()
        app.launchArguments = ["-whatsNew.seen", "2000-01-01"]
        app.launch()
        XCTAssertTrue(app.navigationBars["What's New"].waitForExistence(timeout: 15))
        shot("What's new")
        app.buttons["Done"].tap()
        XCTAssertTrue(app.navigationBars["What's New"].waitForNonExistence(timeout: 5))
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 5))
    }

    // MARK: Mods

    func testAModIsSwitchedOnAndOff() {
        openGame("Sky Racer")
        let mods = app.buttons["game-mods"]
        XCTAssertTrue(mods.waitForExistence(timeout: 5))
        XCTAssertTrue(mods.label.contains("1 added, all off"), mods.label)
        mods.tap()
        let night = app.switches["mod-switch-Night sky"].firstMatch
        XCTAssertTrue(night.waitForExistence(timeout: 5))
        shot("Mods")
        // The row's middle is its name; the switch itself is at the right end.
        night.coordinate(withNormalizedOffset: CGVector(dx: 0.93, dy: 0.5)).tap()
        XCTAssertTrue(app.buttons["Start the modded save over…"].waitForExistence(timeout: 10), "The modded game has its own save.")
        XCTAssertEqual(night.value as? String, "1")
        shot("A mod that is on")
        // Its save has backups and files of its own.
        app.buttons["mods-files"].tap()
        XCTAssertTrue(app.navigationBars["Modded Files & Saves"].waitForExistence(timeout: 5))
        XCTAssertTrue(button("slot1.json").waitForExistence(timeout: 5), "It started as a copy of the normal save.")
        app.buttons["files-back-up"].tap()
        XCTAssertTrue(app.buttons["Restore"].firstMatch.waitForExistence(timeout: 10))
        shot("Modded files and saves")
        back()
        XCTAssertTrue(night.waitForExistence(timeout: 5))
        back()
        XCTAssertTrue(app.buttons["game-mods"].label.contains("1 of 1 on"), app.buttons["game-mods"].label)
        app.buttons["game-mods"].tap()
        night.coordinate(withNormalizedOffset: CGVector(dx: 0.93, dy: 0.5)).tap()
        XCTAssertTrue(NSPredicate(format: "value == '0'").evaluate(with: night) || XCTWaiter().wait(for: [
            XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == '0'"), object: night)], timeout: 10) == .completed)
    }

    // MARK: Players, time machine, trophies

    func testEveryPlayerHasASaveOfTheirOwn() {
        openGame("Sky Racer")
        // The page looks for the time in the save's files, which takes a moment.
        let saved = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS 'Saved'"), object: app.buttons["game-files"])
        XCTAssertEqual(XCTWaiter().wait(for: [saved], timeout: 5), .completed, app.buttons["game-files"].label)
        app.buttons["game-players"].tap()
        XCTAssertTrue(app.buttons["players-new"].waitForExistence(timeout: 5))
        app.buttons["players-new"].tap()
        let name = app.alerts.textFields.firstMatch
        XCTAssertTrue(name.waitForExistence(timeout: 5))
        name.typeText("Lea")
        app.alerts.buttons["Start"].tap()
        XCTAssertTrue(button("Lea").waitForExistence(timeout: 10))
        XCTAssertTrue(button("Lea").isSelected, "The new save plays next.")
        XCTAssertFalse(button("First save").isSelected)
        shot("Who plays")
        back()
        let players = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS 'Lea'"), object: app.buttons["game-players"])
        XCTAssertEqual(XCTWaiter().wait(for: [players], timeout: 5), .completed)
        openFiles()
        XCTAssertTrue(app.navigationBars["Files of Lea"].exists)
        XCTAssertFalse(button("slot1.json").exists, "It starts empty.")
        back()

        app.buttons["game-players"].tap()
        XCTAssertTrue(button("First save").waitForExistence(timeout: 5))
        button("First save").tap()
        XCTAssertTrue(button("First save").wait(for: \.isSelected, toEqual: true, timeout: 5))
        app.buttons["More for Lea"].tap()
        app.buttons["Delete…"].tap()
        XCTAssertTrue(app.alerts.buttons["Delete Save"].waitForExistence(timeout: 5), "Deleting asks first.")
        shot("Delete a save")
        app.alerts.buttons["Delete Save"].tap()
        XCTAssertTrue(button("Lea").waitForNonExistence(timeout: 10))
        back()
        openFiles()
        XCTAssertTrue(isListed("slot1.json"), "The first save is as it was.")
    }

    func testTimeMachineAndTrophies() {
        openGame("Sky Racer")
        app.buttons["game-trophies"].tap()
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
        date.tap()
        XCTAssertTrue(button("Christmas").waitForExistence(timeout: 5))
        button("Christmas").tap()
        if !app.buttons["date-today"].waitForExistence(timeout: 5) { button("Halloween").tap() }   // today is Christmas
        XCTAssertTrue(app.buttons["date-today"].waitForExistence(timeout: 5))
        shot("Time machine")
        app.buttons["date-today"].tap()
        XCTAssertTrue(app.buttons["date-today"].waitForNonExistence(timeout: 5))
    }

    // MARK: Library and game page

    func testLibraryLeadsToTheGamePageAndItsFiles() {
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 15))
        XCTAssertTrue(button("Block Quest").exists)
        shot("Library")
        openGame("Sky Racer")
        XCTAssertTrue(app.buttons["Play"].isEnabled)
        XCTAssertTrue(app.staticTexts["To pause or quit, hold three fingers on the screen for a moment."].exists)
        shot("Game page")
        app.swipeUp()
        shot("Game page, lower part")
        app.swipeDown()
        openFiles()
        shot("Files")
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
            app.buttons["Delete…"].tap()
            XCTAssertTrue(app.buttons["Delete Game"].waitForExistence(timeout: 5))
        }
        XCTAssertTrue(button("Cave Diver").waitForExistence(timeout: 15))
        ask("Game menu")
        shot("Delete game question")
        app.alerts.buttons["Cancel"].tap()
        XCTAssertTrue(app.alerts.firstMatch.waitForNonExistence(timeout: 5))
        XCTAssertTrue(button("Cave Diver").exists, "Cancel keeps the game.")
        ask()
        app.buttons["Delete Game"].tap()
        XCTAssertTrue(button("Cave Diver").waitForNonExistence(timeout: 10))
        XCTAssertTrue(button("Sky Racer").exists)
    }

    func testSettingsHoldsEverythingForAllGames() {
        app.tabBars.buttons["Settings"].tap()
        XCTAssertTrue(app.switches["Keep imported files"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.switches["Retry crashed games in Safe Mode"].exists)
        shot("Settings")
        XCTAssertTrue(app.switches["settings-save-that"].exists)
        app.swipeUp()
        XCTAssertTrue(app.buttons["settings-backup-folder"].waitForExistence(timeout: 5))
        shot("Settings, lower part")
        app.buttons["Problem reports"].tap()
        XCTAssertTrue(app.navigationBars["Problem reports"].waitForExistence(timeout: 5))
        shot("Problem reports")
        back()
        app.buttons["Advanced"].tap()
        XCTAssertTrue(app.switches["Continue past missing functions"].waitForExistence(timeout: 5))
        shot("Advanced")
        back()
        app.buttons["Check this iPhone"].tap()
        XCTAssertTrue(app.buttons["Run self-test"].waitForExistence(timeout: 5))
        app.tabBars.buttons["Library"].tap()
        XCTAssertTrue(button("Sky Racer").waitForExistence(timeout: 5))
    }

    // MARK: Files

    func testADeletedSaveComesBackFromABackup() {
        openGame("Sky Racer")
        openFiles()
        app.buttons["files-back-up"].tap()
        XCTAssertTrue(app.buttons["Restore"].firstMatch.waitForExistence(timeout: 10))
        shot("Files with a backup")

        openDocuments()
        shot("Folder")
        button("slots").tap()
        XCTAssertTrue(button("slot1.json").waitForExistence(timeout: 5))
        button("slot1.json").swipeLeft()
        app.buttons["Delete"].firstMatch.tap()
        XCTAssertTrue(app.buttons["Delete File"].waitForExistence(timeout: 5), "Deleting asks first.")
        XCTAssertTrue(button("slot1.json").exists, "Nothing is gone before the answer.")
        shot("Delete file question")
        app.buttons["Delete File"].tap()
        XCTAssertTrue(button("slot1.json").waitForNonExistence(timeout: 10))
        back()
        back()

        // The page is still where it was left, at its end.
        for _ in 0..<4 where !app.buttons["Restore"].firstMatch.isHittable { app.swipeDown() }
        app.buttons["Restore"].firstMatch.tap()
        XCTAssertTrue(app.buttons["Restore Backup"].waitForExistence(timeout: 5))
        shot("Restore question")
        app.buttons["Restore Backup"].tap()
        // What the restore replaced is a backup of its own.
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Before a restore'")).firstMatch
            .waitForExistence(timeout: 10))
        XCTAssertTrue(isListed("slot1.json"))
    }

    func testResettingCanBackUpFirst() {
        openGame("Sky Racer")
        let reset = button("Reset game")
        for _ in 0..<4 where !reset.isHittable { app.swipeUp() }
        reset.tap()
        XCTAssertTrue(app.buttons["Back Up, Then Reset"].waitForExistence(timeout: 5))
        shot("Reset question")
        app.buttons["Back Up, Then Reset"].tap()
        for _ in 0..<4 where !app.buttons["game-files"].isHittable { app.swipeDown() }
        openFiles()
        XCTAssertFalse(button("slot1.json").exists)
        let backup = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Before reset'")).firstMatch
        XCTAssertTrue(backup.waitForExistence(timeout: 10))
        shot("Files after a reset")
        app.buttons["Restore"].firstMatch.tap()
        app.buttons["Restore Backup"].tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH 'Before a restore'")).firstMatch
            .waitForExistence(timeout: 10))
        XCTAssertTrue(isListed("slot1.json"), "The backup brings the saves back.")
    }

    func testSelectingSeveralFiles() {
        openGame("Sky Racer")
        openFiles()
        openDocuments()
        app.buttons["folder-options"].tap()
        shot("Folder menu")
        app.buttons["Select"].tap()
        XCTAssertTrue(app.buttons["Select all"].waitForExistence(timeout: 5))
        app.buttons["Select all"].tap()
        XCTAssertTrue(app.navigationBars["2 selected"].waitForExistence(timeout: 5))
        shot("Selecting")
        app.buttons["Delete"].firstMatch.tap()
        XCTAssertTrue(app.buttons["Delete 2 Items"].waitForExistence(timeout: 5), "Deleting several asks first.")
    }

    func testFindingAndEditingAFile() {
        openGame("Sky Racer")
        openFiles()
        let search = app.searchFields["Find a file"]
        if !search.waitForExistence(timeout: 2) || !search.isHittable { app.swipeDown() }
        search.tap()
        search.typeText("SLOT1")
        XCTAssertTrue(app.staticTexts["1 found"].waitForExistence(timeout: 10))
        shot("Search")
        button("slot1.json").tap()
        XCTAssertTrue(app.buttons["save-changes"].waitForExistence(timeout: 10))
        XCTAssertTrue(app.navigationBars["slot1.json"].exists, "The editor says which file is open.")
        shot("Editor")
        app.buttons["file-options"].tap()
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
        app.tabBars.buttons["Settings"].tap()
        XCTAssertTrue(app.switches["Keep imported files"].waitForExistence(timeout: 5))
        shot("Dark Settings")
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

    /// A row on this page or further down: a list only has the rows that show.
    private func isListed(_ name: String) -> Bool {
        if button(name).waitForExistence(timeout: 5) { return true }
        for _ in 0..<4 {
            app.swipeUp()
            if button(name).waitForExistence(timeout: 1) { return true }
        }
        return false
    }

    private func openGame(_ name: String) {
        XCTAssertTrue(button(name).waitForExistence(timeout: 15))
        button(name).tap()
        XCTAssertTrue(app.buttons["game-files"].waitForExistence(timeout: 5))
    }

    private func openFiles() {
        app.buttons["game-files"].tap()
        XCTAssertTrue(app.buttons["files-back-up"].waitForExistence(timeout: 5))
        _ = app.staticTexts["Preferences"].waitForExistence(timeout: 3)   // the lists are read in the background
    }

    private func openDocuments() {
        let place = app.buttons["files-place-documents"]
        for _ in 0..<4 where !place.isHittable { app.swipeUp() }
        place.tap()
        XCTAssertTrue(button("slots").waitForExistence(timeout: 5))
    }

    private func back() { app.buttons["BackButton"].firstMatch.tap() }

    private func shot(_ name: String) {
        let picture = XCTAttachment(screenshot: app.screenshot())
        picture.name = name
        picture.lifetime = .keepAlways
        add(picture)
    }
}
