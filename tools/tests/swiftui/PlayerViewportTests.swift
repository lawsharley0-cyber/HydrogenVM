import XCTest
import UIKit
import CoreFoundation
import Observation
@testable import SaveEditorHarness

final class PlayerViewportTests: XCTestCase {
    @MainActor
    func testPhotoDeliveryAndDismissalRequireTheActiveRequest() throws {
        let root = URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent(UUID().uuidString)
        let model = RunModel(app: InstalledApp(dataDir: root, bundleDir: root, title: "Photo test"))
        model.start(keepGoing: false)
        defer { model.teardown() }
        let session = try XCTUnwrap(PlayerProbe.shared.session)
        session.onPhotoPicker?(HVMPhotoPickerRequest(active: true, requestId: 7))
        XCTAssertEqual(model.photoPicker?.id, 7)
        session.onPhotoPicker?(HVMPhotoPickerRequest(active: false, requestId: 6))
        XCTAssertEqual(model.photoPicker?.id, 7)
        model.finishPhoto(Data([1, 2]), requestId: 6)
        XCTAssertTrue(session.submittedPhotos.isEmpty)
        model.finishPhoto(nil, requestId: 7)
        XCTAssertEqual(session.submittedPhotos.count, 1)
        XCTAssertEqual(session.submittedPhotos.first?.id, 7)
        XCTAssertNil(session.submittedPhotos.first?.data)
        session.onPhotoPicker?(HVMPhotoPickerRequest(active: false, requestId: 7))
        XCTAssertNil(model.photoPicker)
        model.finishPhoto(Data([3]), requestId: 7)
        XCTAssertEqual(session.submittedPhotos.count, 1)
    }

    /// SwiftUI makes a RunModel whenever it looks at the page that shows the game, and that page listens to settings. One
    /// that changes there has it look again, without end, and the game's screen never comes.
    @MainActor
    func testMakingThePlayerChangesNoSetting() {
        let root = URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent(UUID().uuidString)
        let app = InstalledApp(dataDir: root, bundleDir: root, title: "Settings test")
        for name in PlaySettings.Name.allCases { UserDefaults.standard.removeObject(forKey: PlaySettings.key(name, app.info.bundleIdentifier)) }
        let before = UserDefaults.standard.dictionaryRepresentation() as NSDictionary
        let model = RunModel(app: app)
        XCTAssertEqual(UserDefaults.standard.dictionaryRepresentation() as NSDictionary, before)
        model.setMusicLevel(0.25)
        XCTAssertEqual(PlaySettings.choice(app.info.bundleIdentifier).musicLevel, 0.25)
        XCTAssertEqual(RunModel(app: app).musicLevel, 0.25)
        model.setMusicLevel(1)
    }

    /// The player looks ten times a second whether it has to pause. The page must not hear of it while nothing changes: it
    /// was made anew each time, also under a finger that was choosing something in the controls.
    @MainActor
    func testAPlayerThatJustRunsLeavesThePageAlone() async throws {
        final class Heard: @unchecked Sendable { var changes = 0 }
        let root = URL(fileURLWithPath: NSTemporaryDirectory()).appendingPathComponent(UUID().uuidString)
        let model = RunModel(app: InstalledApp(dataDir: root, bundleDir: root, title: "Quiet test"))
        model.start(keepGoing: false)
        defer { model.teardown() }
        for _ in 0..<50 where !model.inputEnabled { try await Task.sleep(for: .milliseconds(100)) }
        XCTAssertTrue(model.inputEnabled)
        let heard = Heard(), looks = model.pictureLooks
        withObservationTracking { _ = model.activity.phase } onChange: { heard.changes += 1 }
        for _ in 0..<50 where model.pictureLooks < looks + 2 { try await Task.sleep(for: .milliseconds(100)) }
        XCTAssertGreaterThanOrEqual(model.pictureLooks, looks + 2, "The picture is still looked at every second.")
        XCTAssertEqual(heard.changes, 0)
        model.togglePause()
        XCTAssertEqual(heard.changes, 1, "A real change is heard.")
    }

    @MainActor
    func testSyntheticFrameCounterAdvancesOncePerDelivery() {
        let session = HVMSession(bundlePath: "/synthetic/app", homePath: "/synthetic/home")
        XCTAssertEqual(session.framesPresented, 0)
        session.deliverFrame()
        XCTAssertEqual(session.framesPresented, 1)
        session.deliverFrame()
        XCTAssertEqual(session.framesPresented, 2)
    }

    @MainActor
    func testAccessibilityActionUsesOverlayCallback() throws {
        let view = EmulatorScreen.ScreenView(frame: .zero)
        var calls = 0
        view.onOverlayGesture = { calls += 1 }
        let action = try XCTUnwrap(view.accessibilityCustomActions?.first)
        XCTAssertEqual(action.name, "Open Player Controls")
        let selector = try XCTUnwrap(action.selector)
        let target = try XCTUnwrap(action.target)
        XCTAssertTrue(UIApplication.shared.sendAction(selector, to: target, from: action, for: nil))
        XCTAssertEqual(calls, 1)
        view.onOverlayGesture = nil
        XCTAssertNil(view.accessibilityCustomActions)
    }

    @MainActor
    func testBackdropThrottlesDistinctFramesAndRedrawsAfterBeingDisabled() throws {
        let view = EmulatorScreen.ScreenView(frame: CGRect(x: 0, y: 0, width: 320, height: 480))
        var now: CFTimeInterval = 10
        view.backdropClock = { now }
        let backdrop = try XCTUnwrap(view.layer.sublayers?.first)

        func frame(_ color: UIColor) -> CGImage {
            UIGraphicsImageRenderer(size: CGSize(width: 4, height: 4)).image { context in
                color.setFill()
                context.fill(CGRect(x: 0, y: 0, width: 4, height: 4))
            }.cgImage!
        }
        func configure(_ image: CGImage?, _ mode: PlayerScaleMode) {
            view.configure(image: image, glLayer: nil, guest: CGSize(width: 320, height: 480),
                           orientation: .portrait, mode: mode, filter: .linear, enabled: true)
        }
        func backdropImage() -> CGImage? {
            guard let contents = backdrop.contents else { return nil }
            guard CFGetTypeID(contents as CFTypeRef) == CGImage.typeID else {
                XCTFail("Backdrop contents must be a CGImage")
                return nil
            }
            return (contents as! CGImage)
        }

        configure(frame(.red), .extended)
        XCTAssertFalse(backdrop.isHidden)
        let first = try XCTUnwrap(backdropImage())
        now = 10.1
        configure(frame(.green), .extended)
        XCTAssertTrue(first === (try XCTUnwrap(backdropImage())))
        now = 10.3
        configure(frame(.blue), .extended)
        let second = try XCTUnwrap(backdropImage())
        XCTAssertFalse(first === second)

        now = 10.31
        configure(frame(.red), .fit)
        XCTAssertTrue(backdrop.isHidden)
        now = 10.32
        configure(frame(.green), .extended)
        XCTAssertFalse(backdrop.isHidden)
        let afterReenable = try XCTUnwrap(backdropImage())
        XCTAssertFalse(second === afterReenable)
    }
}
