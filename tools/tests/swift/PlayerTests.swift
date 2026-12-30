import Foundation
#if canImport(CoreGraphics)
import CoreGraphics   // Apple platforms; Foundation on Linux exports the same geometry types
#endif

@main
@MainActor
struct PlayerTests {
    static var checks = 0
    static func check(_ condition: @autoclosure () -> Bool, _ message: String) {
        checks += 1
        precondition(condition(), message)
    }
    static func near(_ a: CGFloat, _ b: CGFloat) -> Bool { abs(a - b) < 0.00001 }
    static func main() {
        let tracedSize = CGSize(width: 320, height: 480)
        for facing in GuestOrientation.allCases {
            var trace = ActionTrace(area: CGRect(x: 0.1, y: 0.6, width: 0.2, height: 0.2), facing: facing)
            let target = NormalizedTargetPoint(u: 0.2, v: 0.7)
            let point = target.guestPoint(guestSize: tracedSize, orientation: facing)
            trace.begin(0, at: .zero, size: tracedSize)
            trace.begin(11, at: point, size: tracedSize)
            check(trace.finger == nil, "outside and automated touches ignored")
            trace.begin(2, at: point, size: tracedSize)
            check(trace.finish(1, cancelled: false) == nil && trace.finger == 2, "different finger")
            check(trace.finish(2, cancelled: true) == nil && trace.finger == nil, "cancel and retry")
            trace.begin(0, at: point, size: tracedSize)
            let hit = trace.finish(0, cancelled: false)!
            check(near(hit.u, target.u) && near(hit.v, target.v), "trace orientation")
        }
        let guest = CGSize(width: 320, height: 480)
        let pixels = CGSize(width: 640, height: 960)
        // Independent quarter-point expectations, not round trips through a
        // forward transform implemented by this same model.
        let expected = [CGPoint(x: 80, y: 120), CGPoint(x: 240, y: 360),
                        CGPoint(x: 80, y: 360), CGPoint(x: 240, y: 120)]
        for (i, orientation) in GuestOrientation.allCases.enumerated() {
            for mode in PlayerScaleMode.allCases {
                let g = PlayerGeometry(container: CGSize(width: 900, height: 700), guest: guest,
                                       pixels: pixels, orientation: orientation, mode: mode, displayScale: 3)
                let p = g.guestPoint(CGPoint(x: g.rect.minX + g.rect.width / 4,
                                             y: g.rect.minY + g.rect.height / 4))!
                check(near(p.x, expected[i].x) && near(p.y, expected[i].y), "orientation quarter point")
                let center = g.guestPoint(CGPoint(x: g.rect.midX, y: g.rect.midY))!
                check(near(center.x, 160) && near(center.y, 240), "center")
                check(g.guestPoint(CGPoint(x: -1, y: -1)) == nil, "outside begin ignored")
                let continued = g.guestPoint(CGPoint(x: -1, y: 10000), continuing: true)!
                check(continued.x >= 0 && continued.x < 320 && continued.y >= 0 && continued.y < 480, "continued touch clamped")
                if mode == .integer {
                    let widthPixels = (orientation.landscape ? pixels.height : pixels.width)
                    check(near(g.rect.width * 3 / widthPixels, floor(g.rect.width * 3 / widthPixels)), "whole source pixels")
                }
            }
        }
        let letterbox = PlayerGeometry(container: CGSize(width: 1000, height: 600), guest: guest,
                                       pixels: pixels, orientation: .portrait, mode: .fit, displayScale: 2)
        check(letterbox.rect == CGRect(x: 300, y: 0, width: 400, height: 600), "known aspect fit")
        check(letterbox.guestPoint(CGPoint(x: 20, y: 300)) == nil, "letterbox ignored")
        let small = PlayerGeometry(container: CGSize(width: 100, height: 100), guest: guest,
                                  pixels: pixels, orientation: .portrait, mode: .integer, displayScale: 2)
        check(small.rect.width <= 100 && small.rect.height <= 100, "integer fallback avoids crop")
        let invalid = PlayerGeometry(container: .zero, guest: guest, pixels: pixels,
                                    orientation: .portrait, mode: .fit, displayScale: 2)
        check(invalid.guestPoint(.zero) == nil, "zero layout")
        for orientation in GuestOrientation.allCases {
            let a = orientation.acceleration(x: 1, y: 2, z: 3, host: orientation)
            check(a.0 == 1 && a.1 == 2 && a.2 == 3, "matching host/guest axes stay device-fixed")
        }
        let left = GuestOrientation.landscapeLeft.acceleration(x: 1, y: 2, z: -1, host: .portrait)
        check(left.0 == -2 && left.1 == 1 && left.2 == -1, "left fallback axes")
        let right = GuestOrientation.landscapeRight.acceleration(x: 1, y: 2, z: -1, host: .portrait)
        check(right.0 == 2 && right.1 == -1 && right.2 == -1, "right fallback axes")

        var state = PlayerActivity()
        state.userPaused = true
        check(state.reconcile(ready: false, backgrounded: false, running: true) == nil, "wait for guest startup")
        check(state.reconcile(ready: true, backgrounded: false, running: true) == .background, "request pause")
        state.userPaused = false
        check(state.reconcile(ready: true, backgrounded: false, running: true) == nil, "fast resume waits for pause acknowledgement")
        check(!state.acceptsInput, "pending pause blocks input")
        check(state.reconcile(ready: true, backgrounded: true, running: true) == .foreground, "resume after acknowledgement")
        check(state.reconcile(ready: true, backgrounded: false, running: true) == nil && state.acceptsInput, "resumed")
        state.userPaused = true
        check(state.reconcile(ready: true, backgrounded: false, running: true) == .background, "pause again")
        state.hostBackgrounded = true
        check(state.reconcile(ready: true, backgrounded: true, running: true) == nil, "background acknowledgement")
        state.hostBackgrounded = false
        check(state.reconcile(ready: true, backgrounded: true, running: true) == nil && state.phase == .paused,
              "host foreground preserves user pause")
        state.userPaused = false
        state.hostBackgrounded = true
        check(state.reconcile(ready: true, backgrounded: true, running: true) == nil, "resume while host away stays paused")
        state.hostBackgrounded = false
        check(state.reconcile(ready: true, backgrounded: true, running: true) == .foreground, "foreground resumes")
        check(state.reconcile(ready: true, backgrounded: false, running: false) == nil && state.phase == .stopped,
              "exit resets status")

        // #279: Home Screen links (hydrogenvm://run/<id>) and the Web Clip profile.
        check(GameLink.gameID(from: URL(string: "hydrogenvm://run/com.example.game")!) == "com.example.game",
              "game link id")
        check(GameLink.gameID(from: URL(string: "HYDROGENVM://RUN/com.example.game")!) == "com.example.game",
              "scheme and host are case-insensitive")
        for bad in ["https://example.com/run/com.example.game",
                    "hydrogenvm://open/com.example.game",
                    "hydrogenvm://run",
                    "hydrogenvm://run/",
                    "hydrogenvm://run/com.example.game/extra",
                    "hydrogenvm://run/com.example%20game",
                    "hydrogenvm://run/com.example.game?source=clip"] {
            check(GameLink.gameID(from: URL(string: bad)!) == nil, "malformed link: \(bad)")
        }
        let installed = ["com.example.other", "com.example.game"]
        if case .success(let launched) = GameLink.resolve(URL(string: "hydrogenvm://run/COM.Example.Game")!,
                                                         installed: installed) {
            check(launched == "com.example.game", "resolves to the installed spelling of the id")
        } else {
            check(false, "installed game resolves")
        }
        if case .failure(let error) = GameLink.resolve(URL(string: "hydrogenvm://run/com.gone.game")!,
                                                       installed: installed) {
            check(error == .unknownGame("com.gone.game") && error.message.contains("com.gone.game"),
                  "a deleted or unknown game is reported by id")
        } else {
            check(false, "unknown game fails")
        }
        if case .failure(let error) = GameLink.resolve(URL(string: "https://example.com")!, installed: installed) {
            check(error == .malformed, "a foreign link is malformed, not an unknown game")
        } else {
            check(false, "malformed link fails")
        }
        let generated = GameLink.url(forGameID: "com.example.game")
        check(generated?.absoluteString == "hydrogenvm://run/com.example.game", "generated link")
        check(generated.flatMap(GameLink.gameID(from:)) == "com.example.game", "link round trip")
        check(GameLink.url(forGameID: "com.example game") == nil, "no link for an id with a space")
        check(GameLink.startDecision(wanted: "com.example.game", running: nil) == .start, "nothing running: start")
        check(GameLink.startDecision(wanted: "com.example.game", running: "COM.example.GAME") == .alreadyRunning,
              "a link for the running game needs nothing")
        check(GameLink.startDecision(wanted: "com.example.game", running: "com.example.other") == .busy,
              "a link for another game must wait while one is running")

        // #279: Add to Home Screen installs a web clip profile (LiveContainer's "Create App Clip").
        let icon = Data([0x89, 0x50, 0x4E, 0x47])
        let clip = WebClipProfile(gameID: "com.example.game", title: "Tom & Jerry <HD>",
                                 link: generated!, iconPNG: icon)
        let profile = clip.payload()
        check(profile.contains("<string>hydrogenvm://run/com.example.game</string>"), "clip opens the game")
        check(profile.contains("Tom &amp; Jerry &lt;HD&gt;"), "clip label is escaped")
        check(profile.contains("com.apple.webClip.managed") && profile.contains("<key>FullScreen</key>"), "web clip payload")
        check(profile.contains("<key>IgnoreManifestScope</key>"), "clip opens the custom scheme directly")
        check(profile.contains("<data>iVBORw==</data>"), "game icon is embedded")
        check(clip.payloadUUID != clip.configUUID, "payload identifiers differ")
        check(clip.filename == "Tom---Jerry--HD.mobileconfig", "file name is safe")
        check(WebClipProfile(gameID: "com.example.game", title: "Tom & Jerry <HD>", link: generated!, iconPNG: icon).payload() == profile,
              "the same game gives the same profile")
        check(WebClipProfile(gameID: "com.example.other", title: "Tom & Jerry <HD>", link: generated!, iconPNG: icon).payloadUUID != clip.payloadUUID,
              "a second clip for one game replaces it instead of piling up")
        let plain = WebClipProfile(gameID: "com.example.game", title: "", link: generated!, iconPNG: nil)
        check(!plain.payload().contains("<key>Icon</key>"), "no icon key when the game icon is missing")
        check(plain.filename == "Game.mobileconfig", "empty name falls back to a file name")
        let parsed: [String: Any]? = try? PropertyListSerialization.propertyList(from: Data(profile.utf8), options: [], format: nil) as? [String: Any]
        if let plist = parsed, let payload = (plist["PayloadContent"] as? [[String: Any]])?.first {
            check(plist["PayloadType"] as? String == "Configuration", "profile is a configuration")
            check(payload["URL"] as? String == "hydrogenvm://run/com.example.game", "web clip URL")
            check(payload["FullScreen"] as? Bool == true && payload["Label"] as? String == "Tom & Jerry <HD>", "label from the game name")
        } else {
            check(false, "profile parses as a property list")
        }
        // Shortcuts players already made ("Play <game>") keep working.

        check(GameShortcut.title(forGameNamed: "Tiny Wings") == "Play Tiny Wings", "shortcut title")
        check(GameShortcut.title(forGameNamed: "  ") == "Play Game", "a blank name still gives a title")
        check(GameShortcut.userInfo(forGameID: "com.example.game") == ["gameID": "com.example.game"], "activity carries the game id")
        check(GameShortcut.userInfo(forGameID: "com.example game") == nil, "no shortcut for an id a link cannot carry")
        check(GameShortcut.link(activityType: GameShortcut.activityType, userInfo: ["gameID": "com.example.game"])?.absoluteString
                  == "hydrogenvm://run/com.example.game", "the shortcut opens the game link")
        check(GameShortcut.link(activityType: "com.other.app.activity", userInfo: ["gameID": "com.example.game"]) == nil,
              "another app's activity is ignored")
        check(GameShortcut.link(activityType: GameShortcut.activityType, userInfo: ["gameID": "bad id/x"]) == nil,
              "a malformed id in the activity is ignored")
        check(GameShortcut.link(activityType: GameShortcut.activityType, userInfo: nil) == nil, "an activity without an id is ignored")
        var overlay = PlayerOverlay()
        check(!overlay.visible && !overlay.startsExpanded, "overlay hidden by default")
        overlay.summon()
        check(overlay.visible && overlay.startsExpanded, "gesture opens the expanded controls")
        overlay.minimize()
        check(!overlay.visible, "minimizing hides the overlay again when the setting is off")
        overlay.settingOn = true
        check(overlay.visible && !overlay.startsExpanded, "setting on keeps the minimized pill")
        overlay.summon(); overlay.minimize()
        check(overlay.visible, "setting on stays visible after minimize")
        check(PlayerOverlay.gestureTouches == 3 && PlayerOverlay.gestureHoldSeconds >= 0.5, "deliberate gesture")
        // #280: the setting starts off, so the gesture is the way to the controls and a
        // fresh player draws nothing over the game. Host-independent (no UIKit): this
        // is the part of the player that runs wherever Foundation does.
        check(PlayerOverlay.settingDefault == false, "the debug overlay setting defaults to off")
        var untouched = PlayerOverlay()
        check(!untouched.settingOn && !untouched.visible,
              "a default player draws nothing until the gesture arrives")
        untouched.summon()
        check(untouched.visible && untouched.startsExpanded, "the gesture opens the controls by itself")
        untouched.minimize()
        check(!untouched.visible, "minimizing after the gesture puts everything away again")
        var kept = PlayerOverlay()
        kept.settingOn = true
        check(kept.visible && !kept.startsExpanded, "with the setting on the pill is already on screen")
        // #281: fill and extended bars share this one layout with every other mode.
        let phone = CGSize(width: 390, height: 844)
        for orientation in GuestOrientation.allCases {
            let container = orientation.landscape ? CGSize(width: 844, height: 390) : phone
            for mode in PlayerScaleMode.allCases {
                let g = PlayerGeometry(container: container, guest: guest, pixels: pixels,
                                       orientation: orientation, mode: mode, displayScale: 3,
                                       focus: PlayerCropFocus.center.position, touchSafeArea: .zero)
                let center = g.guestPoint(CGPoint(x: container.width / 2, y: container.height / 2))!
                check(near(center.x, 160) && near(center.y, 240),
                      "display centre reaches the guest centre (\(mode.rawValue), \(orientation))")
                if mode.crops {
                    check(g.rect.minX <= 0.0001 && g.rect.minY <= 0.0001
                          && g.rect.maxX >= container.width - 0.0001 && g.rect.maxY >= container.height - 0.0001,
                          "fill covers the whole display (\(orientation))")
                    check(!g.hasBars, "fill has no bars (\(orientation))")
                } else {
                    check(g.rect.minX >= -0.0001 && g.rect.maxX <= container.width + 0.0001
                          && g.rect.minY >= -0.0001 && g.rect.maxY <= container.height + 0.0001,
                          "\(mode.rawValue) never crops (\(orientation))")
                }
            }
        }
        // The crop focus picks which edge survives; the guest sees the matching edge.
        let narrow = CGSize(width: 320, height: 800)
        let topFocus = PlayerGeometry(container: phone, guest: narrow, pixels: narrow, orientation: .portrait,
                                      mode: .fill, displayScale: 3, focus: PlayerCropFocus.top.position)
        check(near(topFocus.rect.minY, 0), "top focus keeps the top edge")
        check(near(topFocus.guestPoint(CGPoint(x: 195, y: 0))!.y, 0), "top of the display is the top of the guest")
        let bottomFocus = PlayerGeometry(container: phone, guest: narrow, pixels: narrow, orientation: .portrait,
                                         mode: .fill, displayScale: 3, focus: PlayerCropFocus.bottom.position)
        check(near(bottomFocus.rect.maxY, phone.height), "bottom focus keeps the bottom edge")
        check(near(bottomFocus.guestPoint(CGPoint(x: 195, y: phone.height - 0.001))!.y, 799.5),
              "bottom of the display is the end of the guest")
        // The notch and home indicator must stay over game pixels, for every focus.
        for orientation in GuestOrientation.allCases {
            let container = orientation.landscape ? CGSize(width: 844, height: 390) : phone
            let safeArea = orientation.landscape
                ? CGRect(x: 47, y: 21, width: 844 - 94, height: 390 - 42)
                : CGRect(x: 0, y: 59, width: 390, height: 844 - 93)
            for focus in PlayerCropFocus.allCases {
                let g = PlayerGeometry(container: container, guest: guest, pixels: pixels,
                                       orientation: orientation, mode: .fill, displayScale: 3,
                                       focus: focus.position, touchSafeArea: safeArea)
                check(g.rect.minX <= safeArea.minX + 0.0001 && g.rect.maxX >= safeArea.maxX - 0.0001
                      && g.rect.minY <= safeArea.minY + 0.0001 && g.rect.maxY >= safeArea.maxY - 0.0001,
                      "fill keeps the touch safe area covered (\(orientation), \(focus.rawValue))")
            }
        }
        // Extended bars: same picture as aspect fit, and the bars never swallow a touch.
        let extended = PlayerGeometry(container: phone, guest: guest, pixels: pixels, orientation: .portrait,
                                      mode: .extended, displayScale: 3)
        let fit = PlayerGeometry(container: phone, guest: guest, pixels: pixels, orientation: .portrait,
                                 mode: .fit, displayScale: 3)
        check(extended.rect == fit.rect && extended.hasBars, "extended bars keep the aspect-fit picture")
        check(extended.guestPoint(CGPoint(x: 195, y: 10)) == nil, "a tap in the bar does not reach the guest")
        check(extended.guestPoint(CGPoint(x: 195, y: 10), continuing: true) != nil,
              "a drag into the bar stays clamped on the guest edge")
        // Per-game setting with a global default.
        let suite = "hvm.player.settings.tests"
        let defaults = UserDefaults(suiteName: suite)!
        defaults.removePersistentDomain(forName: suite)
        check(PlayerSettings.scaleMode(bundleID: "com.one", defaults: defaults) == .fit, "no setting means aspect fit")
        defaults.set(PlayerScaleMode.fill.rawValue, forKey: PlayerSettings.scaleModeKey)
        check(PlayerSettings.scaleMode(bundleID: "com.one", defaults: defaults) == .fill, "the global default applies")
        PlayerSettings.setScaleMode(.extended, bundleID: "com.one", defaults: defaults)
        check(PlayerSettings.scaleMode(bundleID: "com.one", defaults: defaults) == .extended, "a game overrides the default")
        check(PlayerSettings.hasScaleOverride(bundleID: "com.one", defaults: defaults)
              && !PlayerSettings.hasScaleOverride(bundleID: "com.two", defaults: defaults),
              "only the game that chose a mode has an override")
        check(PlayerSettings.scaleMode(bundleID: "com.two", defaults: defaults) == .fill, "other games keep the default")
        PlayerSettings.clearScaleMode(bundleID: "com.one", defaults: defaults)
        check(PlayerSettings.scaleMode(bundleID: "com.one", defaults: defaults) == .fill, "clearing falls back to the default")
        check(!PlayerSettings.hasScaleOverride(bundleID: "com.one", defaults: defaults), "clearing removes the override")
        check(PlayerSettings.cropFocus(bundleID: "com.one", defaults: defaults) == .center, "crop focus defaults to centre")
        PlayerSettings.setCropFocus(.bottom, bundleID: "com.one", defaults: defaults)
        check(PlayerSettings.cropFocus(bundleID: "com.one", defaults: defaults) == .bottom, "crop focus is remembered per game")
        defaults.removePersistentDomain(forName: suite)
        // #281: a tap at a known screen point reaches the right guest point. The expected
        // values are worked out by hand from the cover and fit rules (480x960 and 960x480
        // displays, 320x480 guest), not read back from the model under test.
        func tap(_ g: PlayerGeometry, _ x: CGFloat, _ y: CGFloat, _ ex: CGFloat, _ ey: CGFloat, _ label: String) {
            if let p = g.guestPoint(CGPoint(x: x, y: y)) {
                check(near(p.x, ex) && near(p.y, ey), label)
            } else {
                check(false, label + " (tap ignored)")
            }
        }
        func fill(_ container: CGSize, _ orientation: GuestOrientation, _ focus: PlayerCropFocus) -> PlayerGeometry {
            PlayerGeometry(container: container, guest: guest, pixels: pixels, orientation: orientation,
                           mode: .fill, displayScale: 3, focus: focus.position)
        }
        let tall = CGSize(width: 480, height: 960), wide = CGSize(width: 960, height: 480)
        // Portrait on 480x960: scale 2, picture 640x960 placed at x = -80.
        tap(fill(tall, .portrait, .center), 0, 0, 40, 0, "fill portrait: display corner")
        tap(fill(tall, .portrait, .center), 120, 240, 100, 120, "fill portrait: interior point")
        tap(fill(tall, .upsideDown, .center), 120, 240, 220, 360, "fill upside down: interior point")
        // Landscape on 960x480: scale 2, picture 960x640. Centre focus puts it at y = -80.
        tap(fill(wide, .landscapeLeft, .center), 240, 80, 80, 360, "fill landscape left: interior point")
        tap(fill(wide, .landscapeRight, .center), 240, 80, 240, 120, "fill landscape right: interior point")
        // The crop focus moves the picture (y = 0, -80, -160), so the same tap reaches a different guest point.
        tap(fill(wide, .landscapeLeft, .top), 720, 240, 120, 120, "fill top focus: same tap, upper part of the guest")
        tap(fill(wide, .landscapeLeft, .center), 720, 240, 160, 120, "fill centre focus: same tap")
        tap(fill(wide, .landscapeLeft, .bottom), 720, 240, 200, 120, "fill bottom focus: same tap, lower part of the guest")
        // Extended bars on 480x960: aspect-fit picture 480x720 at y = 120.
        let barred = PlayerGeometry(container: tall, guest: guest, pixels: pixels, orientation: .portrait,
                                    mode: .extended, displayScale: 3)
        tap(barred, 120, 300, 80, 120, "extended bars: interior point")
        check(barred.guestPoint(CGPoint(x: 240, y: 60)) == nil, "extended bars: a tap in the top bar is ignored")
        // #281 modes 3 and 4: taller guest screen and safe-area insets.
        check(GuestScreenSettings.virtualHeight(display: CGSize(width: 390, height: 844)) == 692, "320 * 844 / 390 = 692.3")
        check(GuestScreenSettings.virtualHeight(display: CGSize(width: 844, height: 390)) == 692, "landscape display gives the same height")
        check(GuestScreenSettings.virtualHeight(display: CGSize(width: 320, height: 480)) == 480, "3:2 keeps 480")
        check(GuestScreenSettings.virtualHeight(display: CGSize(width: 100, height: 4000)) == nil, "absurd aspect is refused")
        check(GuestScreenSettings.virtualHeight(display: .zero) == nil, "zero display is refused")
        // Display top inset 47, bottom 34, left 3, right 5 at 390 wide: scale 320/390.
        let sc: CGFloat = 320 / 390
        func safe(_ o: GuestOrientation) -> String? {
            GuestScreenSettings.safeAreaValue(top: 47, left: 3, bottom: 34, right: 5, orientation: o, scale: sc)
        }
        check(safe(.portrait) == "39,2,28,4", "portrait insets (47,3,34,5) * 0.8205")
        check(safe(.upsideDown) == "28,4,39,2", "upside down swaps top/bottom and left/right")
        check(safe(.landscapeLeft) == "4,39,2,28", "landscape left: display right is guest top")
        check(safe(.landscapeRight) == "2,28,4,39", "landscape right: display left is guest top")
        check(GuestScreenSettings.safeAreaValue(top: -1, left: 0, bottom: 0, right: 0, orientation: .portrait, scale: 1) == nil,
              "negative inset refused")
        check(GuestScreenSettings.safeAreaValue(top: 500, left: 0, bottom: 0, right: 0, orientation: .portrait, scale: 1) == nil,
              "inset beyond the runtime limit refused")
        let screenSuite = UserDefaults(suiteName: "hvm.player.tests.281b")!
        screenSuite.removePersistentDomain(forName: "hvm.player.tests.281b")
        let crossy = "com.yodo1.crossyroad"
        check(GuestScreenSettings.effectiveVirtualScreen(bundleID: crossy, defaults: screenSuite), "Crossy Road starts with phone-shaped display")
        GuestScreenSettings.setVirtualScreen(false, bundleID: crossy, defaults: screenSuite)
        check(!GuestScreenSettings.effectiveVirtualScreen(bundleID: crossy, defaults: screenSuite), "Crossy Road respects a saved 16:9 override")
        let gid = "com.example.game"
        var env: [String: String?] = [:]
        func launch() {
            GuestScreenSettings.apply(bundleID: gid, display: CGSize(width: 390, height: 844),
                                      insets: (47, 0, 34, 0), orientation: .portrait, defaults: screenSuite) { env[$0] = $1 }
        }
        launch()
        check(env["HVM_VIRTUAL_SCREEN_HEIGHT"] == .some(nil) && env["HVM_SAFE_AREA"] == .some(nil), "off by default: both cleared")
        GuestScreenSettings.setVirtualScreen(true, bundleID: gid, defaults: screenSuite)
        launch()
        check(env["HVM_VIRTUAL_SCREEN_HEIGHT"] == .some("692") && env["HVM_SAFE_AREA"] == .some("39,0,28,0"), "opt-in sets both")
        GuestScreenSettings.setSafeArea(false, bundleID: gid, defaults: screenSuite)
        launch()
        check(env["HVM_VIRTUAL_SCREEN_HEIGHT"] == .some("692") && env["HVM_SAFE_AREA"] == .some(nil), "safe-area off switch")
        GuestScreenSettings.setRecord(.broken, bundleID: gid, defaults: screenSuite)
        launch()
        check(env["HVM_VIRTUAL_SCREEN_HEIGHT"] == .some(nil), "a game recorded as broken falls back to the previous screen")
        check(!GuestScreenSettings.virtualScreen(bundleID: "com.example.other", defaults: screenSuite), "settings are per game")
        // The same physical edges (47, 3, 34, 5) as seen in each host orientation.
        let sceneInsets: [(GuestOrientation, CGFloat, CGFloat, CGFloat, CGFloat)] = [
            (.portrait, 47, 3, 34, 5), (.upsideDown, 34, 5, 47, 3),
            (.landscapeLeft, 5, 47, 3, 34), (.landscapeRight, 3, 34, 5, 47)
        ]
        GuestScreenSettings.setRecord(.unknown, bundleID: gid, defaults: screenSuite)
        GuestScreenSettings.setSafeArea(true, bundleID: gid, defaults: screenSuite)
        for (host, top, left, bottom, right) in sceneInsets {
            let portrait = GuestScreenSettings.portraitInsets(top: top, left: left, bottom: bottom, right: right, host: host)
            GuestScreenSettings.apply(bundleID: gid, display: CGSize(width: 844, height: 390),
                                      insets: portrait, orientation: .portrait, defaults: screenSuite) { env[$0] = $1 }
            check(env["HVM_SAFE_AREA"] == .some("39,2,28,4"), "host orientation maps to portrait launch insets")
        }
        // The old phone look.
        do {
            screenSuite.set(true, forKey: "player.oldPhone.\(gid)")
            launch()
            check(env["HVM_VIRTUAL_SCREEN_HEIGHT"] == .some(nil) && env["HVM_SAFE_AREA"] == .some(nil) && GuestScreenSettings.virtualScreen(bundleID: gid, defaults: screenSuite),
                  "in an old phone the game has the screen it was made for, and Fill the screen is as it was afterwards")
            screenSuite.removeObject(forKey: "player.oldPhone.\(gid)")

            func near(_ a: CGFloat, _ b: CGFloat) -> Bool { abs(a - b) < 0.6 }
            let small = CGSize(width: 320, height: 480), tall = CGSize(width: 320, height: 568), pad = CGSize(width: 768, height: 1024)
            for (name, display, scale) in [("6.1 inch", CGSize(width: 393, height: 852), CGFloat(3)), ("6.9 inch", CGSize(width: 440, height: 956), 3),
                                           ("SE", CGSize(width: 375, height: 667), 2), ("5.4 inch", CGSize(width: 375, height: 812), 3)] {
                for guest in [small, tall, pad] {
                    for held in GuestOrientation.allCases {
                        let room = held.landscape ? CGSize(width: display.height, height: display.width) : display
                        guard let phone = OldPhoneLook(container: room, guest: guest, orientation: held, displayScale: scale) else { check(false, "\(name): there is a phone"); continue }
                        let all = CGRect(origin: .zero, size: room), what = "\(name), \(Int(guest.height)) points, held \(held)"
                        check(all.insetBy(dx: -0.6, dy: -0.6).contains(phone.body), "\(what): the phone is on the display")
                        check([phone.screen, phone.button, phone.earpiece].allSatisfy(phone.body.insetBy(dx: -0.01, dy: -0.01).contains), "\(what): its parts are on the phone")
                        check(!phone.button.intersects(phone.screen) && !phone.earpiece.intersects(phone.screen), "\(what): nothing covers the game")
                        let shape = held.landscape ? phone.screen.width / phone.screen.height : phone.screen.height / phone.screen.width
                        check(abs(shape - guest.height / guest.width) < 0.001, "\(what): the picture keeps its shape")
                        check(near(phone.screen.midX, phone.body.midX) && near(phone.screen.midY, phone.body.midY), "\(what): the screen is in the middle")
                        check(phone.button.width == phone.button.height && phone.button.width >= 44, "\(what): the button is round, and large enough for a thumb")
                        // Upright, the earpiece is above the screen and the button below; turned, on the sides that belong to that.
                        let up: (CGRect) -> CGFloat = switch held {
                            case .portrait: { -$0.midY }
                            case .upsideDown: { $0.midY }
                            case .landscapeRight: { -$0.midX }
                            case .landscapeLeft: { $0.midX }
                        }
                        check(up(phone.earpiece) > up(phone.screen) && up(phone.screen) > up(phone.button), "\(what): the earpiece is at the top")
                        let tallness = max(phone.body.width, phone.body.height) / min(phone.body.width, phone.body.height)
                        check(guest == pad || (tallness > 1.7 && tallness < (guest == tall ? 2.2 : 2.05)), "\(what): it has the shape of a phone, not \(tallness)")
                        check([phone.screen.minX, phone.screen.minY].allSatisfy { abs(($0 * scale).rounded() - $0 * scale) < 0.001 } || held != .portrait, "\(what): the picture starts on a pixel")
                        let points = min(phone.screen.width, phone.screen.height) * scale / guest.width
                        check(phone.pixelsPerPoint == 0 || abs(points - CGFloat(phone.pixelsPerPoint)) < 0.0001, "\(what): the grid is even")
                        check((phone.pixelsPerPoint == 0) == (guest == pad || (name == "SE" && guest == tall)), "\(what): there is one wherever it fits")
                        check(phone.body.width > room.width * 0.83 || phone.body.height > room.height * 0.83, "\(what): it isn't smaller than it has to be")
                        let below: Bool = switch held {
                        case .portrait: phone.button.minY > phone.screen.maxY
                        case .upsideDown: phone.button.maxY < phone.screen.minY
                        case .landscapeRight: phone.button.minX > phone.screen.maxX
                        case .landscapeLeft: phone.button.maxX < phone.screen.minX
                        }
                        check(below, "\(what): the button is on its side")
                    }
                }
            }
            check(OldPhoneLook(container: .zero, guest: small, orientation: .portrait, displayScale: 3) == nil
                  && OldPhoneLook(container: small, guest: CGSize(width: CGFloat.nan, height: 1), orientation: .portrait, displayScale: 3) == nil, "no phone without a size")
        }
        screenSuite.removePersistentDomain(forName: "hvm.player.tests.281b")
        buttonsOverTheGame()
        slowAndFast()
        helpingFinger()
        photos()
        outgoingFiles()
        print("Player geometry/activity: \(checks) checks passed")
    }

    static func buttonsOverTheGame() {
        // A tap switches, holding switches for as long as it lasts, and dragging switches nothing.
        for wasOn in [false, true] {
            var button = ToolButton(isOn: wasOn)
            button.down(at: 10)
            check(button.isOn != wasOn && button.isPressed, "a button works as soon as the finger is down")
            button.move(by: CGSize(width: 9, height: 9))
            button.up(at: 10.2)
            check(button.isOn != wasOn && !button.isPressed, "a tap, also of a finger that isn't quite still, switches it")
            button = ToolButton(isOn: wasOn)
            button.down(at: 10)
            button.up(at: 11)
            check(button.isOn == wasOn, "after holding it all is as before")
            button.down(at: 20)
            button.move(by: CGSize(width: 30, height: 0))
            check(button.isOn == wasOn && button.isDragged, "a finger that moves the button switches nothing")
            button.move(by: .zero)
            button.up(at: 20.1)
            check(button.isOn == wasOn && !button.isDragged, "also when it comes back and is quick")
            button.up(at: 21)
            button.down(at: 22)
            button.down(at: 22.3)   // a second finger on it
            button.up(at: 22.34)
            check(button.isOn != wasOn, "one finger counts")
        }

        let upright = CGSize(width: 393, height: 759), turned = CGSize(width: 734, height: 372)
        for screen in [upright, turned] {
            for place in [ToolPlace(x: 0, y: 0), ToolPlace(x: 1, y: 1), ToolPlace(x: 0.3, y: 0.7), GameSpeed.usualPlace, HelpingFinger.usualPlace] {
                let center = place.center(in: screen), half = ToolPlace.size / 2 + ToolPlace.margin - 0.001
                check(CGRect(origin: .zero, size: screen).insetBy(dx: half, dy: half).contains(center), "a button is whole on the screen")
                let again = ToolPlace(center: center, in: screen)
                check(abs(again.x - place.x) < 1e-9 && abs(again.y - place.y) < 1e-9, "and stays where it was put")
            }
            check(ToolPlace(center: CGPoint(x: -500, y: 9999), in: screen) == ToolPlace(x: 0, y: 1), "one that is dragged away stops at the edge")
            let speed = GameSpeed.usualPlace.center(in: screen), finger = HelpingFinger.usualPlace.center(in: screen)
            check(abs(speed.y - finger.y) > ToolPlace.size + 4, "the two don't cover each other at first")
        }
        check(ToolPlace(center: CGPoint(x: 5, y: 5), in: .zero) == ToolPlace(x: 0, y: 0) && ToolPlace(x: .nan, y: .infinity) == ToolPlace(x: 1, y: 0.5), "no place is nowhere")

        let name = "hvm.player.tests.tools", kept = UserDefaults(suiteName: name)!
        kept.removePersistentDomain(forName: name)
        check(ToolPlace.load("speed", "a.b", usual: GameSpeed.usualPlace, defaults: kept) == GameSpeed.usualPlace, "a new game has the usual place")
        ToolPlace(x: 0.25, y: 0.5).save("speed", "a.b", defaults: kept)
        check(ToolPlace.load("speed", "a.b", usual: GameSpeed.usualPlace, defaults: kept) == ToolPlace(x: 0.25, y: 0.5)
              && ToolPlace.load("finger", "a.b", usual: HelpingFinger.usualPlace, defaults: kept) == HelpingFinger.usualPlace
              && ToolPlace.load("speed", "a.c", usual: GameSpeed.usualPlace, defaults: kept) == GameSpeed.usualPlace, "each button of each game has its own")
        kept.set([3.5], forKey: ToolPlace.key("speed", "a.b"))
        check(ToolPlace.load("speed", "a.b", usual: GameSpeed.usualPlace, defaults: kept) == GameSpeed.usualPlace, "half a place is none")
        kept.set([-4.0, 1e300], forKey: ToolPlace.key("speed", "a.b"))
        check(ToolPlace.load("speed", "a.b", usual: GameSpeed.usualPlace, defaults: kept) == ToolPlace(x: 0, y: 1), "a wrong one is on the screen as well")

        var finger = HelpingFinger()
        finger.mode = .tap
        finger.spot = NormalizedTargetPoint(u: 0.25, v: 0.75)
        finger.button = ToolButton(isOn: true)
        finger.save("a.b", defaults: kept)
        let back = HelpingFinger.load("a.b", defaults: kept)
        check(back.mode == .tap && back.spot == finger.spot && !back.button.isOn, "the helping finger is there again next time, and waits to be asked")
        check(HelpingFinger.load("a.c", defaults: kept) == HelpingFinger(), "but not in another game")
        finger.spot = NormalizedTargetPoint(u: 0, v: 1.2, margin: 0)
        finger.save("a.b", defaults: kept)
        let corner = HelpingFinger.load("a.b", defaults: kept).spot
        check(corner?.u == 0 && corner?.v == 1 && NormalizedTargetPoint(u: 0, v: 1.2).v == 0.96, "it reaches the corners of the game; the controller's buttons keep their distance")
        var elsewhere = finger
        elsewhere.spot = NormalizedTargetPoint(u: 0.5, v: 0.5)
        check(finger.letsGo(for: elsewhere) && !finger.letsGo(for: finger), "a finger that is down lets go before it goes somewhere else")
        PlayerTools.forget("a.b", defaults: kept)
        check(kept.dictionaryRepresentation().keys.allSatisfy { !$0.hasSuffix(".a.b") }, "nothing of a deleted game stays")
        kept.removePersistentDomain(forName: name)
    }

    static func slowAndFast() {
        var speed = GameSpeed()
        check(speed.now == 1 && !speed.hasButton, "a game starts at its own speed, with nothing over it")
        speed.choose(0.25)
        check(speed.now == 0.25 && speed.hasButton, "a chosen speed is there at once, with its button")
        speed.button.down(at: 0); speed.button.up(at: 0.1)
        check(speed.now == 1 && speed.hasButton, "a tap goes back to the game's own speed")
        speed.button.down(at: 5)
        check(speed.now == 0.25, "holding it is slow motion for a moment")
        speed.button.up(at: 7)
        check(speed.now == 1, "until the finger is up")
        speed.choose(4)
        speed.choose(3)
        speed.choose(.nan)
        check(speed.now == 4, "only what there is to choose")
        speed.choose(1)
        check(speed.now == 1 && !speed.hasButton, "normal speed takes the button away")
        check(GameSpeed.choices.map(GameSpeed.title) == ["¼×", "½×", "1×", "2×", "4×"] && GameSpeed.title(2.64) == "2.6×", "names of the speeds")
        check(Set(GameSpeed.choices.map(GameSpeed.spoken)).count == GameSpeed.choices.count, "and what VoiceOver says")
        speed.choose(4)
        check(speed.slowed(to: 2.5) == 2.5 && speed.slowed(to: 3.9) == nil && speed.slowed(to: 0.2) == 1, "a phone that can't keep up says how fast it is")
        speed.choose(0.5)
        check(speed.slowed(to: 0.5) == nil && speed.slowed(to: 0.1) == nil, "slow motion is never too slow")
    }

    static func photos() {
        let upright = CGSize(width: 1179, height: 2556), wide = CGSize(width: 960, height: 640)
        for size in [upright, wide, CGSize(width: 1, height: 1)] {
            let all = CGRect(origin: .zero, size: size)
            for shape in PhotoShape.allCases {
                var frame = PhotoFrame(size)
                frame.shape = shape
                check(all.contains(frame.rect) && (frame.rect.width == size.width || frame.rect.height == size.height), "\(shape): as much of the game as there is room for")
                if size.width > 1, let ratio = shape.ratio { check(abs(frame.rect.width / frame.rect.height - ratio) < 0.003, "\(shape): it has its shape") }
                if shape == .whole { check(frame.rect == all && !frame.isZoomed, "all of the game") }
                for (zoom, x, y) in [(2.0, 400.0, 0.0), (6, -9000, 9000), (99, 9000, -9000), (0.1, 5, 5), (1.7, 0, 0)] {
                    let start = frame
                    frame.zoom(to: zoom)
                    frame.drag(from: start, by: CGSize(width: x, height: y), shown: 300)
                    check(all.contains(frame.rect) && frame.rect.width >= 1 && frame.rect.height >= 1, "\(shape): never past an edge of the picture")
                    check(frame.zoom >= 1 && frame.zoom <= PhotoFrame.closest, "\(shape): not nearer than one can see")
                }
            }
        }
        var frame = PhotoFrame(CGSize(width: 1000, height: 500))
        frame.zoom(to: 2)
        check(frame.rect == CGRect(x: 250, y: 125, width: 500, height: 250) && frame.isZoomed, "twice as near is the middle half")
        let start = frame
        frame.drag(from: start, by: CGSize(width: 50, height: -25), shown: 250)
        check(frame.rect == CGRect(x: 150, y: 175, width: 500, height: 250), "the picture goes with the finger, by just as much")
        frame.drag(from: start, by: CGSize(width: 10, height: 0), shown: 0)
        frame.zoom(to: .nan)
        check(frame.rect == CGRect(x: 150, y: 175, width: 500, height: 250), "nothing comes of nothing")
        frame.zoom(to: 1)
        check(frame.rect == CGRect(x: 0, y: 0, width: 1000, height: 500), "back again")

        for paper in PhotoPaper.allCases {
            for size in [upright, wide] {
                let (whole, picture) = paper.layout(size)
                check(picture.size == size && CGRect(origin: .zero, size: whole).contains(picture), "\(paper): the picture is on the paper, as large as it is")
                check(abs(picture.minX - (whole.width - picture.maxX)) < 0.001, "\(paper): in the middle")
                check(paper == .none ? whole == size : whole.height - picture.maxY > picture.minY * 2, "\(paper): with room to write below it")
            }
        }

        // The picture that is upright for `told` is turned on by what the player turned it.
        for told in GuestOrientation.allCases {
            check(told.turns(after: told) == 0, "nothing to turn")
            for held in GuestOrientation.allCases {
                let degrees = held.displayAngle - told.displayAngle   // as the game on the screen, clockwise
                let turns = Double(held.turns(after: told)) * .pi / 2
                check(abs(sin(degrees) - sin(turns)) < 1e-9 && abs(cos(degrees) - cos(turns)) < 1e-9, "a photo is held as the game is")
                check(told.photoTurns(chosen: held) == held.turns(after: told), "also when the player has turned it")
            }
            check(told.photoTurns(chosen: nil) == 0, "and upright when nobody did, whatever the game was told since")
        }

        var work = PhotoWork()
        check(!work.isReady(for: "") && !work.isReady(for: "vivid"), "no photo before there is a picture")
        work.drawn = ""
        check(work.isReady(for: "") && !work.isReady(for: "vivid"), "nor with a look that isn't on it yet")
        let first = work.save()
        check(work.saving == .going, "on its way to Photos")
        work.changed()
        check(work.saving == .no, "the next one can be saved while the first is on its way")
        work.ended(first, well: true)
        check(work.saving == .no, "and isn't taken for saved when the first is")
        let second = work.save()
        work.ended(first, well: false)
        check(work.saving == .going, "nor for failed")
        work.ended(second, well: true)
        check(work.saving == .done, "until it is saved itself")
        work.changed()
        let third = work.save()
        work.ended(third, well: false)
        check(work.saving == .no, "one that didn't work can be tried again")
    }

    static func outgoingFiles() {
        let fm = FileManager.default, place = fm.temporaryDirectory.appending(path: "outgoing-\(UUID().uuidString)")
        defer { try? fm.removeItem(at: place) }
        func folders() -> Int { ((try? fm.contentsOfDirectory(atPath: place.path)) ?? []).count }
        var sheet = try? OutgoingFile(Data("one".utf8), named: "My game.png", in: place)
        var other = try? OutgoingFile(Data("two".utf8), named: "My game.png", in: place)
        let one = sheet?.url, two = other?.url
        check(one?.lastPathComponent == "My game.png" && two?.lastPathComponent == "My game.png" && folders() == 2, "two of the same name don't get in each other's way")
        check((try? Data(contentsOf: one!)) == Data("one".utf8) && (try? Data(contentsOf: two!)) == Data("two".utf8), "each has its own")
        sheet = nil   // the share sheet has closed
        check(!fm.fileExists(atPath: one!.path) && fm.fileExists(atPath: two!.path) && folders() == 1, "one that was sent is deleted, and only that one")
        other = nil
        check(folders() == 0, "nothing is left behind")
        check((try? OutgoingFile(Data(), named: "a/b.png", in: place)) == nil && folders() == 0, "not even by one that couldn't be written")

        // iOS's sheet was closed, but somebody goes on holding the file. Or another app has it, and nobody here holds it.
        let held = try? OutgoingFile(Data("five".utf8), named: "My game.png", in: place)
        held?.delete()
        check(held != nil && folders() == 0, "one that was not sent is deleted at once")
        var given = try? OutgoingFile(Data("six".utf8), named: "My game.png", in: place)
        let there = given?.url
        given?.handOn()
        given = nil
        check((try? Data(contentsOf: there!)) == Data("six".utf8), "one that another app has stays")
        let year = try? OutgoingFile(Data("seven".utf8), named: "My year.png", .ofTheDiary, in: place)
        year?.handOn()
        OutgoingFile.deleteLeftovers(.ofTheDiary, in: place)
        check(!fm.fileExists(atPath: year!.url.path) && fm.fileExists(atPath: there!.path), "a year's picture goes with the diary, and a photo stays")
        OutgoingFile.deleteLeftovers(in: place)
        check(folders() == 0, "until the next start")

        // The app was ended while one was on its way: nobody lets go of it.
        let lost = place.appending(path: "Outgoing-\(UUID().uuidString)"), another = place.appending(path: "Another file")
        try? fm.createDirectory(at: lost, withIntermediateDirectories: true)
        try? Data("three".utf8).write(to: lost.appending(path: "My year.png"))
        try? Data("four".utf8).write(to: another)
        OutgoingFile.deleteLeftovers(in: place)
        check(!fm.fileExists(atPath: lost.path) && fm.fileExists(atPath: another.path), "the next start deletes what was left of it, and nothing else")
    }

    static func helpingFinger() {
        var finger = HelpingFinger()
        check(!finger.hasButton && finger.next(isDown: false, speed: 1).move == .wait, "nobody asked for a helping finger")
        finger.mode = .hold
        check(!finger.hasButton, "it needs a spot")
        finger.spot = NormalizedTargetPoint(u: 0.5, v: 0.5)
        check(finger.hasButton && !finger.works && finger.next(isDown: false, speed: 1).move == .wait, "and waits until it is switched on")
        finger.button = ToolButton(isOn: true)
        check(finger.next(isDown: false, speed: 1).move == .press && finger.next(isDown: true, speed: 1).move == .wait, "it goes down once and stays")
        finger.mode = .tap
        check(!finger.works, "another way of helping starts switched off")
        check(finger.next(isDown: true, speed: 1).move == .lift, "and lets go of the game")
        finger.button = ToolButton(isOn: true)
        // One second of tapping, at each speed of the game.
        for speed in GameSpeed.choices {
            var time = 0.0, down = false, presses = 0
            while time < 0.999 {
                let step = finger.next(isDown: down, speed: speed)
                check(step.move == (down ? .lift : .press), "down and up in turns")
                check(step.seconds * speed >= 1 / 30.0, "each long enough for the game to see")
                if !down { presses += 1 }
                down.toggle()
                time += step.seconds
            }
            check(presses == Int((10 * speed).rounded(.up)), "ten times in a second of the game, not \(presses) at \(speed)")
        }
        check(finger.next(isDown: false, speed: 0).seconds == HelpingFinger.tapSeconds, "a wrong speed is no reason to stop")
    }
}
