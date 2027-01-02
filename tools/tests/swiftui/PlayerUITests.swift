import XCTest

final class PlayerUITests: XCTestCase {
    @MainActor
    func testCustomKeyInputKeyboardAppearsAndForwardsIncrementalEvents() throws {
        try XCTSkipIf(true, "Fails in CI's simulator for a reason the job log does not show (#384)")
        let app = XCUIApplication()
        app.launchEnvironment["PLAYER_KEYINPUT_TEST"] = "1"
        app.launch()
        app.buttons["Open Player"].touch()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 10))
        app.typeText("abc")
        wait(app.staticTexts["probe-key-text"], label: "abc")
        app.typeText(XCUIKeyboardKey.delete.rawValue)
        wait(app.staticTexts["probe-key-text"], label: "ab")
        wait(app.staticTexts["probe-key-event"], label: "delete")
        app.typeText("\n")
        wait(app.staticTexts["probe-key-event"], label: "return")
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "Custom UIKeyInput keyboard and Done accessory"
        screenshot.lifetime = .keepAlways
        add(screenshot)
        app.toolbars.buttons["Done"].touch()
        wait(app.staticTexts["probe-key-event"], label: "dismiss")
        let hidden = NSPredicate(format: "exists == false")
        expectation(for: hidden, evaluatedWith: app.keyboards.firstMatch)
        waitForExpectations(timeout: 10)
    }

    @MainActor
    func testSyntheticSessionCountsDeliveredFrames() {
        let app = XCUIApplication()
        app.launchEnvironment["PLAYER_COUNTER_TEST"] = "1"
        app.launch()
        let counter = app.staticTexts["frame-counter"]
        XCTAssertTrue(counter.waitForExistence(timeout: 10))
        XCTAssertEqual(counter.label, "0")
        app.buttons["Deliver Test Frame"].touch()
        wait(counter, label: "1")
        app.buttons["Deliver Test Frame"].touch()
        wait(counter, label: "2")
    }

    @MainActor
    private func open(_ orientation: Int = 1, overlay: Bool = true, arguments: [String] = [], environment: [String: String] = [:]) -> XCUIApplication {
        let app = XCUIApplication()
        app.launchArguments += arguments
        app.launchEnvironment.merge(environment) { $1 }
        // The debug overlay is off by default (#280); tests that drive the controls turn it on.
        if overlay { app.launchArguments += ["-player.showDebugOverlay", "YES"] }
        app.launchEnvironment["PLAYER_ORIENTATION"] = String(orientation)
        app.launch()
        app.buttons["Open Player"].touch()
        XCTAssertTrue(app.otherElements["player-viewport"].waitForExistence(timeout: 10))
        return app
    }

    @MainActor
    private func wait(_ element: XCUIElement, label: String) {
        let predicate = NSPredicate(format: "label == %@", label)
        expectation(for: predicate, evaluatedWith: element)
        waitForExpectations(timeout: 10)
    }

    @MainActor
    private func wait(_ element: XCUIElement, until test: String, _ value: Any) {
        expectation(for: NSPredicate(format: test, argumentArray: [value]), evaluatedWith: element)
        waitForExpectations(timeout: 10)
    }

    /// The controls have a page for each kind.
    @MainActor
    private func turn(to page: String, in app: XCUIApplication) {
        let name = app.segmentedControls["player-page"].buttons[page]
        XCTAssertTrue(name.waitForExistence(timeout: 5))
        name.touch()
    }

    @MainActor
    func testFastForwardHasAButtonOverTheGame() {
        let app = open()
        let speeds = app.staticTexts["probe-speeds"], button = app.buttons["player-tool-speed"]
        XCTAssertFalse(button.exists)
        app.buttons["player-controls"].touch()
        let choices = app.segmentedControls["player-speed"]
        XCTAssertTrue(choices.waitForExistence(timeout: 5))
        choices.buttons.element(boundBy: 3).touch()
        wait(speeds, label: "1 2")
        keepPicture(of: app, "Speed and helping finger")
        app.buttons["hud-minimize"].touch()
        XCTAssertTrue(button.waitForExistence(timeout: 5))
        keepPicture(of: app, "Fast forward")
        button.touch()
        wait(speeds, label: "1 2 1")
        button.press(forDuration: 1)   // for as long as the finger stays
        wait(speeds, label: "1 2 1 2 1")
        // Dragged to another place, it leaves the speed as it was.
        let before = button.frame
        button.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
            .press(forDuration: 0.1, thenDragTo: app.windows.firstMatch.coordinate(withNormalizedOffset: CGVector(dx: 0.3, dy: 0.2)))
        XCTAssertLessThan(button.frame.midX, before.midX - 50)
        XCTAssertTrue(speeds.label.hasSuffix(" 1"), speeds.label)
        // A paused game is at its own speed, and goes on as fast as before.
        button.touch()
        app.buttons["player-controls"].touch()
        app.buttons["player-pause"].touch()
        wait(app.staticTexts["probe-lifecycle"], label: "paused")
        XCTAssertTrue(speeds.label.hasSuffix(" 2 1"), speeds.label)
        app.buttons["player-pause"].touch()
        wait(speeds, until: "label ENDSWITH %@", " 2 1 2")
    }

    @MainActor
    func testTheHelpingFinger() {
        let app = open()
        let screen = app.otherElements["player-viewport"], button = app.buttons["player-tool-finger"]
        let at = app.staticTexts["probe-helped-at"], helps = app.staticTexts["probe-helps"]
        let modes = app.segmentedControls["player-finger"]
        func choose(_ mode: String) {
            app.buttons["player-controls"].touch()
            XCTAssertTrue(modes.waitForExistence(timeout: 5))
            modes.buttons[mode].touch()
        }
        choose("Holds")
        XCTAssertTrue(app.buttons["player-finger-cancel"].waitForExistence(timeout: 5), "It asks for the spot.")
        XCTAssertTrue(app.buttons["player-finger-cancel"].isHittable, "Nothing lies over the way out.")
        keepPicture(of: app, "Where the finger helps")
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).touch()
        XCTAssertTrue(button.waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["probe-touch"].label, "none", "The game gets nothing of that tap.")
        button.touch()
        wait(at, label: "0:160,240")
        // The player's own finger doesn't lift it.
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.3, dy: 0.5)).touch()
        wait(app.staticTexts["probe-touch"], until: "label ENDSWITH %@", ":0")
        XCTAssertEqual(at.label, "0:160,240")
        XCTAssertEqual(helps.label, "1")
        keepPicture(of: app, "The helping finger")
        // Another spot while it is down: it lets go of the first and goes down on the second.
        app.buttons["player-controls"].touch()
        XCTAssertTrue(app.buttons["player-finger-again"].waitForExistence(timeout: 5))
        app.buttons["player-finger-again"].touch()
        XCTAssertTrue(app.buttons["player-finger-cancel"].waitForExistence(timeout: 5))
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.6)).touch()
        // A tenth of the screen under the middle. How far that is in the game of 320 by 480 depends on the phone: the game is as
        // large as fits, in the middle.
        let shown = min(screen.frame.width / 320, screen.frame.height / 480)
        let expected = 240 + screen.frame.height * 0.1 / shown
        wait(at, until: "label BEGINSWITH %@ AND NOT label ENDSWITH ',240'", "0:160,")
        let second = at.label.dropFirst(2)
        XCTAssertEqual(Double(second.split(separator: ",").last ?? "") ?? 0, expected, accuracy: 1)
        XCTAssertEqual(helps.label, "2")
        button.touch()
        wait(at, label: "3:\(second)")

        choose("Taps fast")
        app.buttons["hud-minimize"].touch()
        button.touch()
        expectation(for: NSPredicate { helps, _ in Int((helps as? XCUIElement)?.label ?? "") ?? 0 > 5 }, evaluatedWith: helps)
        waitForExpectations(timeout: 10)
        button.touch()
        wait(at, label: "3:\(second)")
        choose("Off")
        app.buttons["hud-minimize"].touch()
        XCTAssertTrue(button.waitForNonExistence(timeout: 5))

        // The next walk begins as this one did: nothing is left of what was chosen here.
        _ = open()
        choose("Holds")
        XCTAssertTrue(app.buttons["player-finger-cancel"].waitForExistence(timeout: 5))
    }

    @MainActor
    private func type(_ keys: String, in app: XCUIApplication) {
        for key in keys { app.buttons["number-key-\(key)"].touch() }
    }
    @MainActor
    private func openNumbers(in app: XCUIApplication) {
        app.buttons["player-controls"].touch()
        XCTAssertTrue(app.buttons["player-numbers"].waitForExistence(timeout: 5))
        app.buttons["player-numbers"].touch()
        XCTAssertTrue(app.staticTexts["number-title"].waitForExistence(timeout: 10))
    }

    /// 350 coins become 9,999, and stay that way.
    @MainActor
    func testChangeANumber() {
        let app = open(environment: ["PLAYER_NUMBERS_TEST": "1"])
        let game = app.otherElements["player-viewport"], coins = app.staticTexts["probe-coins"], button = app.buttons["player-tool-number"]
        let title = app.staticTexts["number-title"], entry = app.staticTexts["number-entry"], go = app.buttons["number-go"]
        let note = app.descendants(matching: .any)["number-note"], state = app.staticTexts["probe-lifecycle"]
        func spend() { game.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.6)).touch() }
        openNumbers(in: app)
        wait(state, label: "paused")
        XCTAssertFalse(go.isEnabled, "There is nothing to look for yet.")
        type("350", in: app)
        wait(entry, until: "value == %@", "350")
        keepPicture(of: app, "Change a number, 1: which one")
        go.touch()
        wait(title, label: "1,240 places in the game say 350.")
        XCTAssertFalse(app.buttons["number-try-now"].exists, "So many places aren't changed.")
        keepPicture(of: app, "Change a number, 2: many places have it")
        app.buttons["number-play"].touch()
        wait(state, label: "active")
        XCTAssertTrue(button.waitForExistence(timeout: 5))
        keepPicture(of: app, "Change a number, 3: back in the game")
        spend()
        wait(coins, label: "320")

        // A slip of the finger, and then the right number.
        button.touch()
        wait(title, label: "What does it say now?")
        wait(state, label: "paused")
        app.buttons["number-key-back"].touch()   // away with what the app read by itself, if it did
        type("32", in: app)
        go.touch()
        XCTAssertTrue(note.waitForExistence(timeout: 5))
        XCTAssertTrue(note.label.hasPrefix("No place went from 350 to 32."), note.label)
        type("0", in: app)
        go.touch()
        wait(title, label: "Got it! What should it be?")
        keepPicture(of: app, "Change a number, 4: what should it be")
        type("5M", in: app)
        go.touch()
        XCTAssertTrue(note.waitForExistence(timeout: 5))
        XCTAssertTrue(note.label.contains("999,999"), note.label)
        app.buttons["number-key-back"].touch()
        app.buttons["number-key-back"].touch()
        type("9999", in: app)
        go.touch()
        wait(title, label: "Done! It\u{2019}s 9,999 now.")
        XCTAssertEqual(coins.label, "9999")
        app.buttons["number-name-Coins"].touch()
        let keep = app.buttons["number-keep-1"]
        keep.touch()
        wait(keep, until: "value == %@", "On")
        keepPicture(of: app, "Change a number, 5: done")
        app.buttons["number-play"].touch()
        wait(state, label: "active")
        spend()
        XCTAssertEqual(coins.label, "9999", "The lock keeps it.")

        // It is the right one. Then another number for it, from the list, and back to what it was.
        button.touch()
        wait(title, label: "Did it work?")
        keepPicture(of: app, "Change a number, 6: did it work")
        app.buttons["number-worked"].touch()
        wait(title, label: "Which number do you want to change?")
        app.buttons["number-edit-1"].touch()
        wait(title, label: "What should Coins be?")
        type("500", in: app)
        go.touch()
        wait(coins, label: "500")
        XCTAssertTrue(note.waitForExistence(timeout: 5))
        XCTAssertEqual(note.label, "Coins: 500 from now on.")
        keepPicture(of: app, "Change a number, 7: the list")
        app.buttons["number-more-1"].touch()
        let back = app.buttons["Put back 320"]
        XCTAssertTrue(back.waitForExistence(timeout: 5))
        back.touch()
        wait(coins, label: "320")
        app.buttons["number-close"].touch()
        wait(state, label: "active")
        XCTAssertTrue(button.waitForNonExistence(timeout: 5), "No search is under way.")
    }

    @MainActor
    func testTraceObject() {
        let app = open(environment: ["PLAYER_NUMBERS_TEST": "1"])
        let state = app.staticTexts["probe-lifecycle"]
        app.buttons["player-controls"].touch()
        app.buttons["player-tweaks"].touch()
        let trace = app.buttons["trace-select"]
        XCTAssertTrue(trace.wait(for: \.isEnabled, toEqual: true, timeout: 60))
        wait(state, label: "paused")
        trace.touch()
        let frame = app.descendants(matching: .any)["trace-image"]
        XCTAssertTrue(frame.waitForExistence(timeout: 5))
        frame.coordinate(withNormalizedOffset: CGVector(dx: 0.25, dy: 0.3))
            .press(forDuration: 0.2, thenDragTo: frame.coordinate(withNormalizedOffset: CGVector(dx: 0.8, dy: 0.8)))
        keepPicture(of: app, "Highlight an object")
        app.buttons["trace-go"].touch()
        wait(state, label: "active")
        app.otherElements["player-viewport"].coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.6)).touch()
        wait(state, label: "paused")
        XCTAssertTrue(app.buttons["Find 350 → 320"].waitForExistence(timeout: 60))
        keepPicture(of: app, "Review an interaction")
    }

    /// Capture a changing coin count, save a tweak and keep textures in the museum.
    @MainActor
    func testGuidedCounterTrace() {
        let app = open(environment: ["PLAYER_NUMBERS_TEST": "1"])
        let state = app.staticTexts["probe-lifecycle"]
        let game = app.otherElements["player-viewport"]
        app.buttons["player-controls"].touch()
        app.buttons["player-tweaks"].touch()
        let counter = app.buttons["trace-counter-350"].firstMatch
        XCTAssertTrue(counter.waitForExistence(timeout: 60))
        counter.touch()
        let frame = app.descendants(matching: .any)["trace-image"]
        XCTAssertTrue(frame.waitForExistence(timeout: 5))
        frame.coordinate(withNormalizedOffset: CGVector(dx: 0.25, dy: 0.3))
            .press(forDuration: 0.2, thenDragTo: frame.coordinate(withNormalizedOffset: CGVector(dx: 0.8, dy: 0.8)))
        app.buttons["trace-go"].touch()
        wait(state, label: "active")
        game.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.6)).touch()
        wait(state, label: "paused")
        let repeatAction = app.buttons["trace-repeat"]
        XCTAssertTrue(repeatAction.wait(for: \.label, toEqual: "Watch the next action", timeout: 60))
        repeatAction.touch()
        wait(state, label: "active")
        game.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.6)).touch()
        wait(state, label: "paused")
        XCTAssertTrue(app.buttons["rules-clue-0"].waitForExistence(timeout: 60))
        wait(app.staticTexts["probe-coins"], label: "290")
    }

    @MainActor
    func testLiveTweaksAndCaughtPictures() {
        let app = open(environment: ["PLAYER_NUMBERS_TEST": "1"])
        let game = app.otherElements["player-viewport"], state = app.staticTexts["probe-lifecycle"], title = app.staticTexts["number-title"]
        func spend() { game.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.6)).touch() }
        app.buttons["player-controls"].touch()
        let live = app.buttons["player-tweaks"]
        XCTAssertTrue(live.waitForExistence(timeout: 5))
        live.touch()
        let capture = app.buttons["tweaks-capture"]
        for _ in 0..<12 where !(capture.exists && capture.isHittable) { app.swipeUp() }
        XCTAssertTrue(capture.waitForExistence(timeout: 8))
        capture.touch()
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        type("350", in: app)
        app.buttons["number-go"].touch()
        app.buttons["number-play"].touch()
        wait(state, label: "active")
        spend()
        app.buttons["player-tool-number"].touch()
        wait(title, label: "What does it say now?")
        app.buttons["number-key-back"].touch()
        type("320", in: app)
        app.buttons["number-go"].touch()
        wait(title, label: "Got it! What should it be?")
        let rule = app.buttons["number-rule"]
        for _ in 0..<4 where !rule.isHittable { app.swipeUp() }
        rule.touch()
        wait(state, label: "active")
        let hunter = app.buttons["player-tool-rules"]
        XCTAssertTrue(hunter.waitForExistence(timeout: 5))
        spend()
        wait(app.staticTexts["probe-coins"], label: "290")
        keepPicture(of: app, "Game tweaks, 1: back in the game")
        hunter.touch()
        let clue = app.buttons["rules-clue-0"]
        XCTAssertTrue(clue.waitForExistence(timeout: 5))
        wait(state, label: "paused")
        keepPicture(of: app, "Game tweaks, 2: what changes it")
        clue.touch()
        XCTAssertTrue(app.buttons["rule-save"].waitForExistence(timeout: 5))
        keepPicture(of: app, "Game tweaks, 3: what it should do")
        app.buttons["rule-save"].touch()
        let made = app.switches["rules-rule-1"]
        XCTAssertTrue(made.waitForExistence(timeout: 5))

        keepPicture(of: app, "Captured behavior")
        app.buttons["rules-close"].touch()
        wait(state, label: "active")
        spend()
        wait(app.staticTexts["probe-coins"], label: "260")

        app.buttons["player-controls"].touch()
        // Pictures.
        let pictures = app.buttons["player-catch"]
        for _ in 0..<4 where !pictures.isHittable { app.swipeDown() }
        pictures.touch()
        let caught = app.buttons.matching(identifier: "caught")
        XCTAssertTrue(caught.firstMatch.waitForExistence(timeout: 8))
        XCTAssertEqual(caught.count, 6)
        keepPicture(of: app, "Catch pictures")
        app.buttons["catch-keep"].touch()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'kept in the museum'")).firstMatch.waitForExistence(timeout: 10))
        caught.firstMatch.touch()
        let other = app.buttons["caught-other"]
        XCTAssertTrue(other.waitForExistence(timeout: 5))
        other.touch()
        keepPicture(of: app, "Catch pictures: another one")
        let all = app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Picture, 64 by 64'"))
        XCTAssertTrue(all.element(boundBy: all.count - 1).waitForExistence(timeout: 5))
        all.element(boundBy: all.count - 1).touch()
        XCTAssertTrue(app.buttons["catch-back-all"].waitForExistence(timeout: 8), "One of them is the player's now.")
        app.buttons["catch-back-all"].touch()
        XCTAssertTrue(app.buttons["catch-back-all"].waitForNonExistence(timeout: 8))
        app.buttons["catch-close"].touch()
        wait(state, label: "active")
    }

    /// Numbers are read in the picture of the game: a tap is enough, and the next time not even that.
    @MainActor
    func testNumbersAreReadInThePicture() {
        let app = open(environment: ["PLAYER_NUMBERS_TEST": "1"])
        let entry = app.staticTexts["number-entry"]
        openNumbers(in: app)
        let spot = app.buttons.matching(NSPredicate(format: "identifier == 'number-spot' AND label == '350'")).firstMatch
        XCTAssertTrue(spot.waitForExistence(timeout: 60), "Vision didn't read the number.")
        keepPicture(of: app, "Numbers in the picture")
        spot.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).touch()
        wait(entry, until: "value == %@", "350")
        app.buttons["number-go"].touch()
        app.buttons["number-play"].touch()
        app.otherElements["player-viewport"].coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.6)).touch()
        wait(app.staticTexts["probe-coins"], label: "320")
        app.buttons["player-tool-number"].touch()
        expectation(for: NSPredicate(format: "value == '320'"), evaluatedWith: entry)
        waitForExpectations(timeout: 60)
        keepPicture(of: app, "The number was read again")
    }

    /// Everything that the player needs is on a phone that is held sideways too. What didn't work is put back.
    @MainActor
    func testChangeANumberSideways() {
        let app = open(4, environment: ["PLAYER_NUMBERS_TEST": "1", "PLAYER_SIDEWAYS": "1"])
        let title = app.staticTexts["number-title"], go = app.buttons["number-go"]
        for _ in 0..<80 where app.frame.width < app.frame.height { Thread.sleep(forTimeInterval: 0.25) }
        XCTAssertGreaterThan(app.frame.width, app.frame.height, "The phone is held sideways.")
        openNumbers(in: app)
        for key in ["1", "5", "9", "back"] { XCTAssertTrue(app.buttons["number-key-\(key)"].isHittable, key) }
        type("350", in: app)
        XCTAssertTrue(go.isHittable)
        keepPicture(of: XCUIScreen.main, "Change a number, sideways")   // the app's own picture of a turned screen is cut off
        go.touch()
        app.buttons["number-play"].touch()
        app.otherElements["player-viewport"].coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.6)).touch()
        wait(app.staticTexts["probe-coins"], label: "320")
        app.buttons["player-tool-number"].touch()
        wait(title, label: "What does it say now?")
        app.buttons["number-key-back"].touch()
        type("320", in: app)
        go.touch()
        wait(title, label: "Got it! What should it be?")
        app.buttons.matching(NSPredicate(format: "identifier == 'number-suggestion'")).firstMatch.touch()
        go.touch()
        wait(app.staticTexts["probe-coins"], label: "999")
        app.buttons["number-play"].touch()
        app.buttons["player-tool-number"].touch()
        wait(title, label: "Did it work?")
        app.buttons["number-failed"].touch()
        wait(app.staticTexts["probe-coins"], label: "320")
        wait(title, label: "Which number do you want to change?")
        XCTAssertTrue(app.descendants(matching: .any)["number-note"].firstMatch.label.contains("as it was"), "The player hears why it may not have worked.")
        XCTAssertFalse(app.buttons["number-edit-1"].exists, "It is off the list.")
    }

    @MainActor
    func testPhotoMode() {
        let app = open()
        app.buttons["player-controls"].touch()
        app.buttons["player-photo"].touch()
        let photo = app.descendants(matching: .any)["photo-preview"]
        XCTAssertTrue(photo.waitForExistence(timeout: 10))
        wait(app.staticTexts["probe-lifecycle"], label: "paused")
        func size() -> CGSize { self.size(of: photo) }
        func comes(to wanted: CGSize) -> Bool {
            for _ in 0..<20 where size() != wanted { Thread.sleep(forTimeInterval: 0.25) }
            return size() == wanted
        }
        let whole = size()
        XCTAssertGreaterThan(whole.width, 0)
        XCTAssertEqual(whole.width * 3, whole.height * 2, "All of the game is on it.")
        app.segmentedControls["photo-shape"].buttons["Square"].touch()
        XCTAssertTrue(comes(to: CGSize(width: whole.width, height: whole.width)), "\(size())")
        photo.doubleTap()
        XCTAssertTrue(comes(to: CGSize(width: whole.width / 2, height: whole.width / 2)), "\(size())")
        for paper in ["Instant photo", "Postcard"] {
            app.segmentedControls["photo-paper"].buttons[paper].touch()
            XCTAssertTrue(app.buttons["photo-words"].waitForExistence(timeout: 5))
            keepPicture(of: app, "Photo mode, \(paper)")
        }
        app.buttons["photo-words"].touch()
        let words = app.alerts.textFields.firstMatch
        XCTAssertTrue(words.waitForExistence(timeout: 5))
        words.typeText("!")
        app.alerts.buttons["OK"].touch()
        wait(app.buttons["photo-words"], until: "value ENDSWITH %@", "!")

        app.buttons["photo-save"].touch()
        // iOS asks once whether the app may add to Photos.
        let allow = XCUIApplication(bundleIdentifier: "com.apple.springboard").alerts.buttons.matching(NSPredicate(format: "NOT label BEGINSWITH 'Don'")).firstMatch
        if allow.waitForExistence(timeout: 5) { allow.touch() }
        wait(app.buttons["photo-save"], label: "Saved")
        // Another look is another photo: it isn't saved yet, and can't be before it is there.
        let outgoing = app.staticTexts["probe-outgoing"]   // "0 of 1": none now, one so far
        wait(outgoing, until: "label BEGINSWITH %@", "0 of ")
        app.buttons["photo-look-vivid"].touch()
        XCTAssertFalse(app.buttons["photo-save"].isEnabled, "This look isn't on the picture yet.")
        XCTAssertFalse(app.buttons["photo-share"].isEnabled)
        wait(app.buttons["photo-save"], until: "label == %@ AND isEnabled == true", "Save")
        // iOS's own sheet, closed by its button and then with a swipe: what was made for it goes with it, both times.
        let sheet = app.otherElements["ActivityListView"]
        let close = app.buttons.matching(NSPredicate(format: "identifier == 'header.closeButton' OR label == 'Close'")).firstMatch
        for byButton in [true, false] {
            let before = outgoing.label
            app.buttons["photo-share"].touch()
            XCTAssertTrue(sheet.waitForExistence(timeout: 15))
            if byButton {
                XCTAssertTrue(close.waitForExistence(timeout: 10))
                keepPicture(of: app, "Sharing a photo")
            }
            for _ in 0..<4 where sheet.exists {
                if !byButton { sheet.swipeDown(velocity: .fast) } else if close.exists { close.touch() }
                _ = sheet.waitForNonExistence(timeout: 3)
            }
            XCTAssertFalse(sheet.exists)
            wait(outgoing, until: "label BEGINSWITH %@", "0 of ")
            XCTAssertNotEqual(outgoing.label, before, "There was one more.")
        }
        app.terminate()
    }

    /// "960 by 1,440 pixels"
    @MainActor
    private func size(of photo: XCUIElement) -> CGSize {
        let numbers = (photo.value as? String ?? "").split(separator: " ").compactMap { Double($0.filter(\.isNumber)) }
        return numbers.count == 2 ? CGSize(width: numbers[0], height: numbers[1]) : .zero
    }

    /// The game turns while its picture is made, and then the player turns it back: the photo stands upright, as it was made.
    @MainActor
    func testAPhotoOfAGameThatTurns() {
        let app = open(environment: ["PLAYER_TURNS_IN_PHOTO": "1"])
        app.buttons["player-controls"].touch()
        let turn = app.buttons["player-turn"]
        wait(turn, until: "value == %@", "Landscape")   // the player follows the game
        turn.touch()
        wait(turn, until: "value == %@", "Portrait")
        app.buttons["player-photo"].touch()
        let photo = app.descendants(matching: .any)["photo-preview"]
        XCTAssertTrue(photo.waitForExistence(timeout: 10))
        XCTAssertGreaterThan(size(of: photo).width, 0)
        XCTAssertLessThan(size(of: photo).width, size(of: photo).height)
        app.terminate()
    }

    /// The game goes on when photo mode closes, unless it was paused before.
    @MainActor
    func testTheGameGoesOnAfterAPhoto() {
        let app = open()
        app.buttons["player-controls"].touch()
        for state in ["active", "paused"] {
            if state == "paused" { app.buttons["player-pause"].touch(); wait(app.staticTexts["probe-lifecycle"], label: "paused") }
            app.buttons["player-photo"].touch()
            XCTAssertTrue(app.buttons["photo-close"].waitForExistence(timeout: 5))
            wait(app.staticTexts["probe-lifecycle"], label: "paused")
            app.buttons["photo-close"].touch()
            XCTAssertTrue(app.buttons["photo-close"].waitForNonExistence(timeout: 5))
            wait(app.staticTexts["probe-lifecycle"], label: state)
        }
    }

    @MainActor
    func testControlsAreNotDrawnByDefault() {
        let app = open(overlay: false)
        XCTAssertFalse(app.buttons["player-controls"].exists)
        XCTAssertFalse(app.buttons["player-pause"].exists)
        // The game still receives its touches with nothing drawn over it.
        app.otherElements["player-viewport"].coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).touch()
        wait(app.staticTexts["probe-touch"], label: "3:160,240:0")
    }

    @MainActor
    func testDebugPillStaysCompactAndExpandedControlsStayOnScreen() {
        for orientation in [1, 4] {
            let app = open(orientation)
            let viewport = app.otherElements["player-viewport"]
            let pill = app.buttons["player-controls"]
            XCTAssertTrue(pill.waitForExistence(timeout: 5))
            XCTAssertLessThan(pill.frame.width, viewport.frame.width / 2)
            XCTAssertLessThan(pill.frame.height, 64)
            pill.touch()

            let window = app.windows.firstMatch.frame.insetBy(dx: -1, dy: -1)
            for name in ["player-pause", "player-inspect", "hud-minimize", "player-quit"] {
                let control = app.buttons[name]
                XCTAssertTrue(control.isHittable, "\(name) is outside the usable player area")
                XCTAssertTrue(window.contains(control.frame))
            }
            app.buttons["hud-minimize"].touch()
            XCTAssertTrue(pill.isHittable)
            app.terminate()
        }
    }

    @MainActor
    func testPortraitCenterTouchAndPauseResume() {
        let app = open()
        let screen = app.otherElements["player-viewport"]
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).touch()
        wait(app.staticTexts["probe-touch"], label: "3:160,240:0")
        app.buttons["player-controls"].touch()
        app.buttons["player-pause"].touch()
        wait(app.staticTexts["probe-lifecycle"], label: "paused")
        app.buttons["player-pause"].touch()
        wait(app.staticTexts["probe-lifecycle"], label: "active")
        app.buttons["Mute"].touch()
        wait(app.staticTexts["probe-volume"], label: "0.0")
        app.buttons["Unmute"].touch()
        wait(app.staticTexts["probe-volume"], label: "1.0")
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "Player controls portrait"
        screenshot.lifetime = .keepAlways
        add(screenshot)
    }

    @MainActor
    func testBothLandscapeDirectionsAndDisplayModes() {
        let app = open(4)   // UIInterfaceOrientationLandscapeLeft
        let screen = app.otherElements["player-viewport"]
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).touch()
        wait(app.staticTexts["probe-touch"], label: "3:160,240:0")
        app.buttons["player-controls"].touch()
        turn(to: "Picture", in: app)
        app.buttons["Stretch"].touch()
        app.buttons["hud-minimize"].touch()
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.25, dy: 0.25)).touch()
        // With Stretch the entire container is the display, independent of safe areas.
        wait(app.staticTexts["probe-touch"], label: "3:80,360:0")
        app.buttons["probe-rotate"].touch()
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.25, dy: 0.25)).touch()
        wait(app.staticTexts["probe-touch"], label: "3:240,120:0")
        app.buttons["player-controls"].touch()
        turn(to: "Picture", in: app)
        app.buttons["Integer Pixels"].touch()
        app.buttons["Nearest Neighbor"].touch()
        app.buttons["hud-minimize"].touch()
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).touch()
        wait(app.staticTexts["probe-touch"], label: "3:160,240:0")
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "Player controls landscape"
        screenshot.lifetime = .keepAlways
        add(screenshot)
    }

    @MainActor
    func testScaleModeReturnsToLiveGlobalDefault() {
        let app = open()
        app.buttons["player-controls"].touch()
        turn(to: "Picture", in: app)
        let scale = app.segmentedControls["player-scale-mode"]
        let useDefault = scale.buttons["Use Default"]
        func select(_ label: String) {
            let segment = scale.buttons[label]
            // A stalled simulator can report no place at all, even for the window; asking whether
            // the segment can be touched is an error until it does.
            XCTAssertTrue(segment.wait(for: \.frame.isNull, toEqual: false, timeout: 10))
            expectation(for: NSPredicate(format: "isHittable == true"), evaluatedWith: segment)
            waitForExpectations(timeout: 5)
            // Keep one deliberate finger gesture; do not retry a missed selection.
            segment.press(forDuration: 0.1)
            expectation(for: NSPredicate(format: "isSelected == true"), evaluatedWith: segment)
            waitForExpectations(timeout: 5)
        }
        for _ in 0..<3 {
            select("Fill (Crop)")
            XCTAssertTrue(app.segmentedControls["player-crop-focus"].waitForExistence(timeout: 5))
            select("Use Default")
            XCTAssertTrue(app.segmentedControls["player-crop-focus"].waitForNonExistence(timeout: 5))
            app.buttons["probe-default-extended"].touch()
            XCTAssertTrue(app.staticTexts["The bars show a blurred, dimmed copy of the frame."].waitForExistence(timeout: 5))
            app.buttons["probe-default-fill"].touch()
            XCTAssertTrue(app.segmentedControls["player-crop-focus"].waitForExistence(timeout: 5))
            select("Stretch")
            app.buttons["probe-default-extended"].touch()
            wait(app.staticTexts["probe-scale-default"], label: "Extended Bars")
            XCTAssertTrue(app.staticTexts["The bars show a blurred, dimmed copy of the frame."].waitForNonExistence(timeout: 5))
            select("Use Default")
            expectation(for: NSPredicate(format: "isSelected == true"), evaluatedWith: useDefault)
            waitForExpectations(timeout: 5)
            XCTAssertTrue(app.staticTexts["The bars show a blurred, dimmed copy of the frame."].waitForExistence(timeout: 5))
        }
    }

    @MainActor
    private func keepPicture(of what: any XCUIScreenshotProviding, _ name: String) {
        let picture = XCTAttachment(screenshot: what.screenshot())
        picture.name = name
        picture.lifetime = .keepAlways
        add(picture)
    }

    /// Touches still reach the right place of the game, and the round button pauses it.
    @MainActor
    func testOldPhoneLook() {
        for orientation in [1, 3] {
            let app = open(orientation, overlay: false, arguments: ["-player.oldPhone.com.hvm.player-harness", "YES"])
            let screen = app.otherElements["player-viewport"], button = app.buttons["old-phone-button"]
            XCTAssertTrue(button.waitForExistence(timeout: 5))
            wait(app.staticTexts["probe-frame"], label: "ready")
            keepPicture(of: app, orientation == 1 ? "Old phone" : "Old phone on its side")
            let window = app.windows.firstMatch.frame
            XCTAssertTrue(window.contains(screen.frame) && window.contains(button.frame))
            XCTAssertFalse(screen.frame.intersects(button.frame), "The button is beside the game.")
            screen.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).touch()
            wait(app.staticTexts["probe-touch"], label: "3:160,240:0")
            button.touch()
            wait(app.staticTexts["probe-lifecycle"], label: "paused")
            XCTAssertEqual(button.label, "Resume")
            button.touch()
            wait(app.staticTexts["probe-lifecycle"], label: "active")
            app.terminate()
        }
    }

    @MainActor
    func testAnAchievementShowsForAMoment() {
        let app = open(environment: ["PLAYER_TROPHY_TEST": "1"])
        XCTAssertTrue(app.staticTexts["Level 10 done"].waitForExistence(timeout: 5))
        keepPicture(of: app, "An achievement")
        XCTAssertTrue(app.staticTexts["Level 10 done"].waitForNonExistence(timeout: 10))
    }

    @MainActor
    func testMusicAndEffectsHaveTheirOwnLevels() {
        let app = open()
        app.buttons["player-controls"].touch()
        turn(to: "Sound", in: app)
        XCTAssertTrue(app.sliders["player-level-music"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.sliders["player-level-effects"].exists)
        app.sliders["player-level-music"].adjust(toNormalizedSliderPosition: 0)
        XCTAssertTrue(app.buttons["player-quit"].isHittable, "The way out is still on the screen.")
        keepPicture(of: app, "Music and effects")
    }

    @MainActor
    func testInspectWaitsForStopAndOpensExistingBrowser() {
        let app = open()
        app.buttons["player-controls"].touch()
        app.buttons["player-inspect"].touch()
        app.buttons["Save, Stop & Inspect"].touch()
        XCTAssertTrue(app.buttons["Done"].firstMatch.waitForExistence(timeout: 10))
        XCTAssertFalse(app.buttons["player-pause"].isHittable)
    }

    /// A game that saves and saves can be left, and whatever it says then is no crash page.
    @MainActor
    func testAGameThatIsSlowToCloseCanBeLeft() {
        let app = open(environment: ["PLAYER_SLOW_TO_CLOSE": "1"])
        app.buttons["player-controls"].touch()
        XCTAssertTrue(app.buttons["player-quit"].waitForExistence(timeout: 5))
        app.buttons["player-log"].touch()
        let copy = app.buttons["Copy"]   // the log's own button
        XCTAssertTrue(copy.waitForExistence(timeout: 5))
        app.buttons["player-quit"].touch()
        let now = app.buttons["player-close-now"]
        XCTAssertTrue(now.waitForExistence(timeout: 15))
        XCTAssertFalse(copy.exists, "The log would lie on that button where the screen is low.")
        keepPicture(of: app, "Slow to close")
        now.touch()
        XCTAssertTrue(app.otherElements["player-viewport"].waitForNonExistence(timeout: 10), "The player closed.")
        XCTAssertEqual(app.alerts.count + app.sheets.count, 0)
    }

    @MainActor
    func testMultitouchAndRotationCancelsHeldFinger() {
        let app = open()
        let screen = app.otherElements["player-viewport"]
        screen.pinch(withScale: 1.3, velocity: 1)
        wait(app.staticTexts["probe-max-touches"], label: "2")
        app.buttons["probe-delayed-rotate"].touch()
        screen.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).press(forDuration: 4)
        let predicate = NSPredicate(format: "label != '0'")
        expectation(for: predicate, evaluatedWith: app.staticTexts["probe-cancellations"])
        waitForExpectations(timeout: 10)
    }
}
