import XCTest

extension XCUIElement {
    /// Whether its value is this, or gets there: a busy machine can take seconds to pass a tap on.
    @MainActor func comesTo(_ value: String) -> Bool {
        if self.value as? String == value { return true }
        let there = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", value), object: self)
        return XCTWaiter().wait(for: [there], timeout: 10) == .completed
    }
}

/// One touch, as long as a finger's. `tap()` lifts after 0.05 s, and a simulator that lags behind
/// sometimes misses that completely: the finger was in the right place and nothing happened.
/// Nothing here tries a second time.
extension XCUIElement {
    @MainActor func touch() { press(forDuration: 0.1) }
}

extension XCUICoordinate {
    @MainActor func touch() { press(forDuration: 0.1) }
}

@MainActor
final class EditorUITests: XCTestCase {
    var app: XCUIApplication!

    override func setUpWithError() throws {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        app = XCUIApplication()
        app.launch()
    }

    func openNestedJSON() {
        app.buttons["Open JSON"].touch()
        let nested = app.buttons["json-container-nested"]
        XCTAssertTrue(nested.waitForExistence(timeout: 10))
        nested.touch()
        XCTAssertTrue(app.switches["enabled"].waitForExistence(timeout: 5))
    }

    func turnOn(_ control: XCUIElement) {
        print("Switch before tap: \(control.debugDescription)")
        // SwiftUI can expose the label and thumb as one accessibility element.
        // Tap the actual thumb rather than the center of the label's row.
        control.coordinate(withNormalizedOffset: CGVector(dx: 0.92, dy: 0.5)).touch()
        XCTAssertTrue(control.comesTo("1"), "The switch must change before testing persistence.")
    }

    func testSaveAndCloseFromNestedJSONPersistsOnReopen() {
        openNestedJSON()
        turnOn(app.switches["enabled"])
        XCTAssertTrue(app.buttons["save-changes"].wait(for: \.isEnabled, toEqual: true, timeout: 5))
        app.buttons["editor-close"].touch()
        app.buttons["Save & Close"].touch()
        XCTAssertTrue(app.staticTexts["disk-json"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["disk-json"].label, "nested=true")
        openNestedJSON()
        XCTAssertEqual(app.switches["enabled"].value as? String, "1")
    }

    func testDiscardFromNestedJSONPreservesDisk() {
        openNestedJSON()
        turnOn(app.switches["enabled"])
        app.buttons["editor-close"].touch()
        app.buttons["Discard Changes"].touch()
        XCTAssertTrue(app.staticTexts["disk-json"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["disk-json"].label, "nested=false")
    }

    /// Also: with a game still in memory, Save Changes says so first.
    func testReturningFromNestedJSONKeepsEdits() {
        app.launchEnvironment["EDITOR_GAME_RUNNING"] = "1"
        app.launch()
        openNestedJSON()
        turnOn(app.switches["enabled"])
        app.buttons["BackButton"].touch()
        // The root must retain the edited model and a reachable Save button.
        let save = app.buttons["save-changes"]
        XCTAssertTrue(save.wait(for: \.isEnabled, toEqual: true, timeout: 5))
        save.touch()
        XCTAssertTrue(app.buttons["Save Anyway"].waitForExistence(timeout: 5))
        app.buttons["Save Anyway"].touch()
        app.buttons["editor-close"].touch()
        XCTAssertTrue(app.staticTexts["disk-json"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["disk-json"].label, "nested=true")
    }

    func testSavingAsksNothingWhenNoGameIsInMemory() {
        openNestedJSON()
        turnOn(app.switches["enabled"])
        app.buttons["save-changes"].touch()
        XCTAssertFalse(app.buttons["Save Anyway"].waitForExistence(timeout: 2))
        app.buttons["editor-close"].touch()
        XCTAssertTrue(app.staticTexts["disk-json"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["disk-json"].label, "nested=true")
    }

    func testAutoSaveFromNestedJSON() {
        openNestedJSON()
        turnOn(app.switches["Auto-save edits"])
        turnOn(app.switches["enabled"])
        let saved = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "Saved ✓")).firstMatch
        XCTAssertTrue(saved.waitForExistence(timeout: 10))
        app.buttons["editor-close"].touch()
        XCTAssertTrue(app.staticTexts["disk-json"].waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["disk-json"].label, "nested=true")
    }

    func testKeyboardSavePersistsText() {
        app.buttons["Open Text"].touch()
        let editor = app.textViews["plain-text-editor"]
        XCTAssertTrue(editor.waitForExistence(timeout: 10))
        editor.coordinate(withNormalizedOffset: CGVector(dx: 0.15, dy: 0.3)).touch()
        editor.typeText("edited")
        XCTAssertTrue((editor.value as? String)?.contains("edited") == true, "Native text input must arrive before saving.")
        let save = app.buttons["keyboard-save"]
        XCTAssertTrue(save.waitForExistence(timeout: 5))
        XCTAssertTrue(save.isHittable)
        save.touch()
        app.buttons["Done"].touch()
        app.buttons["editor-close"].touch()
        XCTAssertTrue(app.staticTexts["disk-text"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["disk-text"].label.contains("edited"))
    }
}
