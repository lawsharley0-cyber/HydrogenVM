import Foundation
#if canImport(CoreGraphics)
import CoreGraphics   // Apple platforms; Foundation on Linux exports the same geometry types
#endif

/// Values match UIKit's UIInterfaceOrientation (the guest's, and the host scene's
/// effectiveGeometry): LandscapeRight is 3 (home button on the right) and LandscapeLeft
/// is 4. Every rule below is written against the case names, so only these numbers tie
/// the player to the emulator and to the phone.
enum GuestOrientation: Int, CaseIterable {
    // Declaration order (allCases) stays portrait, upside down, left, right; only the raw values follow UIKit.
    case portrait = 1, upsideDown = 2, landscapeLeft = 4, landscapeRight = 3

    var landscape: Bool { self == .landscapeLeft || self == .landscapeRight }
    /// Clockwise quarter turns from the guest's upright UI to its portrait framebuffer.
    var quarterTurns: Int {
        switch self {
        case .portrait: 0
        case .upsideDown: 2
        case .landscapeLeft: 3
        case .landscapeRight: 1
        }
    }
    var displayAngle: Double { -Double(quarterTurns) * .pi / 2 }

    /// CoreMotion and UIAcceleration both use device-fixed, y-up axes. Only the
    /// difference between the actual host scene and guest orientation is applied.
    /// When the host follows the guest, raw acceleration is already correct.
    func acceleration(x: Double, y: Double, z: Double, host: GuestOrientation) -> (Double, Double, Double) {
        switch (quarterTurns - host.quarterTurns + 4) % 4 {
        case 1: (y, -x, z)
        case 2: (-x, -y, z)
        case 3: (-y, x, z)
        default: (x, y, z)
        }
    }
}

enum PlayerScaleMode: String, CaseIterable, Identifiable {
    case fit = "Aspect Fit"
    case integer = "Integer Pixels"
    case stretch = "Stretch"
    case fill = "Fill (Crop)"
    case extended = "Extended Bars"
    var id: String { rawValue }

    /// Covers the whole display and crops the overflow (issue #281, mode 1).
    var crops: Bool { self == .fill }
    /// Keeps the aspect-fit picture and paints the bars with the game's own pixels
    /// (issue #281, mode 2).
    var extendsBars: Bool { self == .extended }
}

enum PlayerFilter: String, CaseIterable, Identifiable {
    case linear = "Bilinear", nearest = "Nearest Neighbor"
    var id: String { rawValue }
}

/// Where the crop sits when the picture is larger than the display (issue #281, mode 1).
enum PlayerCropFocus: String, CaseIterable, Identifiable {
    case top = "Top", center = "Center", bottom = "Bottom"
    var id: String { rawValue }

    /// 0 keeps the picture's top edge, 1 its bottom edge.
    var vertical: CGFloat {
        switch self {
        case .top: 0
        case .center: 0.5
        case .bottom: 1
        }
    }

    var position: CGPoint { CGPoint(x: 0.5, y: vertical) }
}

/// Normalized position (0...1 in the upright guest viewport) where a virtual control
/// lands on the guest screen.
struct NormalizedTargetPoint: Codable, Equatable {
    var u: Double
    var v: Double

    /// `margin`: how far it stays away from the edges. A stick or a button needs room around it.
    init(u: Double, v: Double, margin: Double = 0.04) {
        self.u = min(max(u, margin), 1 - margin)
        self.v = min(max(v, margin), 1 - margin)
    }

    /// Converts upright normalized `(u, v)` into the portrait framebuffer guest points
    /// expected by `HVMSession.touch(_:x:y:finger:)`, matching `PlayerGeometry.guestPoint`.
    func guestPoint(guestSize: CGSize, orientation: GuestOrientation) -> CGPoint {
        let clampedU = min(max(u, 0), 1)
        let clampedV = min(max(v, 0), 1)
        let normalized: CGPoint
        switch orientation {
        case .portrait: normalized = CGPoint(x: clampedU, y: clampedV)
        case .upsideDown: normalized = CGPoint(x: 1 - clampedU, y: 1 - clampedV)
        case .landscapeLeft: normalized = CGPoint(x: clampedV, y: 1 - clampedU)
        case .landscapeRight: normalized = CGPoint(x: 1 - clampedV, y: clampedU)
        }
        return CGPoint(
            x: min(normalized.x * guestSize.width, max(0, guestSize.width - 0.5)),
            y: min(normalized.y * guestSize.height, max(0, guestSize.height - 0.5))
        )
    }
}

/// One layout is shared by drawing and inverse input mapping. Coordinates sent
/// to the runtime always remain in the portrait framebuffer's guest points.
struct PlayerGeometry: Equatable {
    let guestSize: CGSize
    let orientation: GuestOrientation
    let mode: PlayerScaleMode
    let containerSize: CGSize
    let rect: CGRect
    let focus: CGPoint
    /// The part of the container that must stay visible for touches (notch, home
    /// indicator). Fill keeps it inside the picture whenever the picture is big enough.
    let touchSafeArea: CGRect

    init(container: CGSize, guest: CGSize, pixels: CGSize, orientation: GuestOrientation,
         mode: PlayerScaleMode, displayScale: CGFloat,
         focus: CGPoint = CGPoint(x: 0.5, y: 0.5), touchSafeArea: CGRect = .zero) {
        guestSize = guest
        self.orientation = orientation
        self.mode = mode
        containerSize = container
        self.focus = focus
        self.touchSafeArea = touchSafeArea
        guard [container.width, container.height, guest.width, guest.height,
               pixels.width, pixels.height, displayScale].allSatisfy({ $0.isFinite && $0 > 0 }) else {
            rect = .zero
            return
        }
        let upright = orientation.landscape ? CGSize(width: guest.height, height: guest.width) : guest
        var size = container
        var origin = CGPoint.zero
        switch mode {
        case .stretch:
            break
        case .fill:
            // Cover: the smaller scale that still reaches both edges, so the crop only
            // ever removes picture, never adds empty space.
            let cover = max(container.width / upright.width, container.height / upright.height)
            size = CGSize(width: upright.width * cover, height: upright.height * cover)
            let fx = min(max(focus.x, 0), 1), fy = min(max(focus.y, 0), 1)
            origin = CGPoint(x: (container.width - size.width) * fx,
                             y: (container.height - size.height) * fy)
            // Never crop the touch-safe area away when the picture is large enough to
            // keep it: clamp the placed picture so the safe area stays inside it.
            if touchSafeArea.width > 0, size.width >= touchSafeArea.width {
                origin.x = min(max(origin.x, touchSafeArea.maxX - size.width), touchSafeArea.minX)
            }
            if touchSafeArea.height > 0, size.height >= touchSafeArea.height {
                origin.y = min(max(origin.y, touchSafeArea.maxY - size.height), touchSafeArea.minY)
            }
        case .fit, .integer, .extended:
            // Extended bars keep the whole picture and paint behind the bars instead.
            let fit = min(container.width / upright.width, container.height / upright.height)
            size = CGSize(width: upright.width * fit, height: upright.height * fit)
            if mode == .integer {
                let source = orientation.landscape ? CGSize(width: pixels.height, height: pixels.width) : pixels
                let multiple = floor(min(container.width * displayScale / source.width,
                                         container.height * displayScale / source.height))
                // If even 1x source pixels cannot fit, preserve the full image.
                if multiple >= 1 {
                    size = CGSize(width: source.width * multiple / displayScale,
                                  height: source.height * multiple / displayScale)
                }
            }
            origin = CGPoint(x: (container.width - size.width) / 2,
                             y: (container.height - size.height) / 2)
        }
        rect = CGRect(origin: origin, size: size)
    }

    /// True when something other than the picture is visible: the bars.
    var hasBars: Bool {
        guard rect.width > 0, rect.height > 0, containerSize.width > 0, containerSize.height > 0 else { return false }
        return rect.minX > 0.0001 || rect.minY > 0.0001
            || rect.maxX < containerSize.width - 0.0001 || rect.maxY < containerSize.height - 0.0001
    }

    func guestPoint(_ point: CGPoint, continuing: Bool = false) -> CGPoint? {
        guard rect.width > 0, rect.height > 0, point.x.isFinite, point.y.isFinite,
              continuing || rect.contains(point) else { return nil }
        let u = min(max((point.x - rect.minX) / rect.width, 0), 1)
        let v = min(max((point.y - rect.minY) / rect.height, 0), 1)
        let normalized: CGPoint
        switch orientation {
        case .portrait: normalized = CGPoint(x: u, y: v)
        case .upsideDown: normalized = CGPoint(x: 1 - u, y: 1 - v)
        case .landscapeLeft: normalized = CGPoint(x: v, y: 1 - u)
        case .landscapeRight: normalized = CGPoint(x: 1 - v, y: u)
        }
        return CGPoint(x: min(normalized.x * guestSize.width, max(0, guestSize.width - 0.5)),
                       y: min(normalized.y * guestSize.height, max(0, guestSize.height - 0.5)))
    }
}

/// An old phone around the game's picture: where its body, screen, round button and earpiece are, in the container's points.
/// It lies the way the game wants to be held, and is as large as the display allows.
struct OldPhoneLook: Equatable {
    let body: CGRect
    let screen: CGRect
    /// The round button is where it was: below the screen of a game that is held upright.
    let button: CGRect
    let earpiece: CGRect
    let corner: CGFloat
    /// The display's pixels for each of the game's points, for the grid that early screens had; 0 if they don't come out even.
    let pixelsPerPoint: Int

    init?(container: CGSize, guest: CGSize, orientation: GuestOrientation, displayScale: CGFloat) {
        let width = min(guest.width, guest.height), height = max(guest.width, guest.height)
        guard [container.width, container.height, width, height, displayScale].allSatisfy({ $0.isFinite && $0 > 0 }) else { return nil }
        let room = orientation.landscape ? CGSize(width: container.height, height: container.width) : container
        // Of the screen's width: the edge beside it, and the part above and below. A taller screen left less of that.
        var side = 0.094, end = height / width > 1.6 ? 0.36 : 0.418
        var scale = min(room.width / (width * (1 + 2 * side)), room.height / (height + width * 2 * end))
        // Every point of the game the same number of pixels, so that the grid is even: a little larger inside a slimmer
        // phone, or a little smaller. Not if that phone had no edge left, or were much smaller than the display.
        var even = 0
        let exact = scale * displayScale
        for pixels in [exact.rounded(.up), exact.rounded(.down)] where pixels >= 2 && pixels >= exact * 0.8 {
            let wide = width * pixels / displayScale, high = height * pixels / displayScale
            let sideLeft = (room.width - wide) / 2 / wide, endLeft = (room.height - high) / 2 / wide
            guard sideLeft >= 0.05, endLeft >= 0.27 else { continue }
            (even, scale, side, end) = (Int(pixels), pixels / displayScale, min(side, sideLeft), min(end, endLeft))
            break
        }
        pixelsPerPoint = even

        let picture = CGSize(width: width * scale, height: height * scale), ends = picture.width * end
        let whole = CGSize(width: picture.width * (1 + 2 * side), height: picture.height + 2 * ends)
        func pixel(_ value: CGFloat) -> CGFloat { (value * displayScale).rounded() / displayScale }
        let origin = CGPoint(x: pixel((room.width - picture.width) / 2), y: pixel((room.height - picture.height) / 2))
        let upright = CGRect(origin: origin, size: picture)
        // Held another way, the whole phone is turned with it.
        func place(_ r: CGRect) -> CGRect {
            switch orientation {
            case .portrait: r
            case .upsideDown: CGRect(x: room.width - r.maxX, y: room.height - r.maxY, width: r.width, height: r.height)
            case .landscapeRight: CGRect(x: r.minY, y: room.width - r.maxX, width: r.height, height: r.width)
            case .landscapeLeft: CGRect(x: room.height - r.maxY, y: r.minX, width: r.height, height: r.width)
            }
        }
        let round = ends * 0.56, slot = CGSize(width: picture.width * 0.19, height: max(3, picture.width * 0.017))
        screen = place(upright)
        body = place(CGRect(x: upright.midX - whole.width / 2, y: upright.midY - whole.height / 2, width: whole.width, height: whole.height))
        button = place(CGRect(x: upright.midX - round / 2, y: upright.maxY + (ends - round) / 2, width: round, height: round))
        earpiece = place(CGRect(x: upright.midX - slot.width / 2, y: upright.minY - ends * 0.55 - slot.height / 2, width: slot.width, height: slot.height))
        corner = whole.width * 0.15
    }
}

/// Per-game player settings with a global default. The game's bundle identifier
/// selects the override; no title checks and no per-game code paths.
enum PlayerSettings {
    static let scaleModeKey = "player.scaleMode"
    static let cropFocusKey = "player.cropFocus"

    static func perGameKey(_ key: String, bundleID: String) -> String { "\(key).\(bundleID)" }

    static func scaleMode(bundleID: String, defaults: UserDefaults = .standard) -> PlayerScaleMode {
        if let raw = defaults.string(forKey: perGameKey(scaleModeKey, bundleID: bundleID)),
           let mode = PlayerScaleMode(rawValue: raw) {
            return mode
        }
        guard let raw = defaults.string(forKey: scaleModeKey), let mode = PlayerScaleMode(rawValue: raw) else {
            return .fit
        }
        return mode
    }

    static func setScaleMode(_ mode: PlayerScaleMode, bundleID: String, defaults: UserDefaults = .standard) {
        defaults.set(mode.rawValue, forKey: perGameKey(scaleModeKey, bundleID: bundleID))
    }

    /// Back to the global default.
    static func clearScaleMode(bundleID: String, defaults: UserDefaults = .standard) {
        defaults.removeObject(forKey: perGameKey(scaleModeKey, bundleID: bundleID))
    }

    /// True when this game has chosen its own mode, so a later change of the global default does not reach it.
    static func hasScaleOverride(bundleID: String, defaults: UserDefaults = .standard) -> Bool {
        defaults.string(forKey: perGameKey(scaleModeKey, bundleID: bundleID)) != nil
    }

    static func cropFocus(bundleID: String, defaults: UserDefaults = .standard) -> PlayerCropFocus {
        guard let raw = defaults.string(forKey: perGameKey(cropFocusKey, bundleID: bundleID)),
              let focus = PlayerCropFocus(rawValue: raw) else {
            return .center
        }
        return focus
    }

    static func setCropFocus(_ focus: PlayerCropFocus, bundleID: String, defaults: UserDefaults = .standard) {
        defaults.set(focus.rawValue, forKey: perGameKey(cropFocusKey, bundleID: bundleID))
    }
}

/// How a game copes with the taller virtual screen (issue #281, mode 3).
enum GuestScreenRecord: String, CaseIterable, Identifiable {
    case unknown = "Not tried", works = "Works", broken = "Broken"
    var id: String { rawValue }
}

/// The taller guest screen (mode 3) and the safe-area insets (mode 4) are opt-in per game and
/// reach the runtime as environment variables set for one launch. The runtime ignores values
/// it cannot use, so a game falls back to the previous screen rather than failing.
enum GuestScreenSettings {
    static let virtualKey = "player.virtualScreen"
    static let safeAreaKey = "player.safeArea"
    static let recordKey = "player.virtualScreenRecord"
    static let oldPhoneKey = "player.oldPhone"
    static let heightVariable = "HVM_VIRTUAL_SCREEN_HEIGHT"
    static let safeAreaVariable = "HVM_SAFE_AREA"

    static func virtualScreen(bundleID: String, defaults: UserDefaults = .standard) -> Bool {
        let key = PlayerSettings.perGameKey(virtualKey, bundleID: bundleID)
        // The Android release renders a narrow 640x1136 surface even on taller phones.
        return defaults.object(forKey: key) as? Bool ?? (bundleID == "com.yodo1.crossyroad")
    }

    static func setVirtualScreen(_ on: Bool, bundleID: String, defaults: UserDefaults = .standard) {
        defaults.set(on, forKey: PlayerSettings.perGameKey(virtualKey, bundleID: bundleID))
    }

    /// Safe-area insets follow the taller screen unless the player switched them off.
    static func safeArea(bundleID: String, defaults: UserDefaults = .standard) -> Bool {
        let key = PlayerSettings.perGameKey(safeAreaKey, bundleID: bundleID)
        return defaults.object(forKey: key) as? Bool ?? virtualScreen(bundleID: bundleID, defaults: defaults)
    }

    static func setSafeArea(_ on: Bool, bundleID: String, defaults: UserDefaults = .standard) {
        defaults.set(on, forKey: PlayerSettings.perGameKey(safeAreaKey, bundleID: bundleID))
    }

    static func record(bundleID: String, defaults: UserDefaults = .standard) -> GuestScreenRecord {
        defaults.string(forKey: PlayerSettings.perGameKey(recordKey, bundleID: bundleID))
            .flatMap(GuestScreenRecord.init(rawValue:)) ?? .unknown
    }

    static func setRecord(_ record: GuestScreenRecord, bundleID: String, defaults: UserDefaults = .standard) {
        defaults.set(record.rawValue, forKey: PlayerSettings.perGameKey(recordKey, bundleID: bundleID))
    }

    /// The game plays inside the picture of an old phone (OldPhoneLook).
    static func oldPhone(bundleID: String, defaults: UserDefaults = .standard) -> Bool {
        defaults.bool(forKey: PlayerSettings.perGameKey(oldPhoneKey, bundleID: bundleID))
    }

    /// A game recorded as broken goes back to the previous screen even if the switch is still on. An old phone has the
    /// screen that the game was made for.
    static func effectiveVirtualScreen(bundleID: String, defaults: UserDefaults = .standard) -> Bool {
        virtualScreen(bundleID: bundleID, defaults: defaults) && !oldPhone(bundleID: bundleID, defaults: defaults) && record(bundleID: bundleID, defaults: defaults) != .broken
    }

    /// Portrait guest points (width 320) that match the display's aspect, or nil when the
    /// result is outside what the runtime accepts (480...1024).
    static func virtualHeight(display: CGSize, guestWidth: CGFloat = 320) -> Int? {
        let short = min(display.width, display.height), long = max(display.width, display.height)
        guard short.isFinite, long.isFinite, short > 0 else { return nil }
        let height = Int((guestWidth * long / short).rounded(.down))
        return (480...1024).contains(height) ? height : nil
    }

    /// Convert scene-edge insets back to portrait display edges before starting the guest.
    static func portraitInsets(top: CGFloat, left: CGFloat, bottom: CGFloat, right: CGFloat,
                               host: GuestOrientation) -> (top: CGFloat, left: CGFloat, bottom: CGFloat, right: CGFloat) {
        switch host {
        case .portrait: (top, left, bottom, right)
        case .upsideDown: (bottom, right, top, left)
        case .landscapeLeft: (left, bottom, right, top)
        case .landscapeRight: (right, top, left, bottom)
        }
    }

    /// Display-edge insets expressed as "top,left,bottom,right" in the portrait framebuffer's
    /// points. `scale` is guest points per display point. Which display edge is which guest
    /// edge follows the same quarter turns as `PlayerGeometry.guestPoint`.
    static func safeAreaValue(top: CGFloat, left: CGFloat, bottom: CGFloat, right: CGFloat,
                              orientation: GuestOrientation, scale: CGFloat) -> String? {
        guard scale.isFinite, scale > 0, [top, left, bottom, right].allSatisfy({ $0.isFinite && $0 >= 0 }) else { return nil }
        let guest: (CGFloat, CGFloat, CGFloat, CGFloat)
        switch orientation {
        case .portrait: guest = (top, left, bottom, right)
        case .upsideDown: guest = (bottom, right, top, left)
        case .landscapeLeft: guest = (right, top, left, bottom)
        case .landscapeRight: guest = (left, bottom, right, top)
        }
        let values = [guest.0, guest.1, guest.2, guest.3].map { Int(($0 * scale).rounded()) }
        guard values.allSatisfy({ $0 <= 200 }) else { return nil }
        return values.map(String.init).joined(separator: ",")
    }

    /// Sets or clears the variables for the launch about to start.
    static func apply(bundleID: String, display: CGSize, insets: (top: CGFloat, left: CGFloat, bottom: CGFloat, right: CGFloat),
                      orientation: GuestOrientation, defaults: UserDefaults = .standard,
                      environment: (String, String?) -> Void) {
        let height = effectiveVirtualScreen(bundleID: bundleID, defaults: defaults)
            ? virtualHeight(display: display) : nil
        environment(heightVariable, height.map(String.init))
        var safe: String?
        if safeArea(bundleID: bundleID, defaults: defaults), height != nil {
            let portraitWidth = min(display.width, display.height)
            safe = safeAreaValue(top: insets.top, left: insets.left, bottom: insets.bottom, right: insets.right,
                                 orientation: orientation, scale: portraitWidth > 0 ? 320 / portraitWidth : 0)
        }
        environment(safeAreaVariable, safe)
    }
}

/// Coordinates from the frozen, upright game image. Only a real finger that starts
/// in the selection can complete the trace. A cancelled touch can be retried.
struct ActionTrace {
    let area: CGRect
    let facing: GuestOrientation
    private(set) var finger: Int?
    private(set) var target: NormalizedTargetPoint?

    init(area: CGRect, facing: GuestOrientation) {
        self.area = area.standardized.intersection(CGRect(x: 0, y: 0, width: 1, height: 1))
        self.facing = facing
    }

    mutating func begin(_ index: Int, at point: CGPoint, size: CGSize) {
        guard finger == nil, index >= 0, index < 6, size.width > 0, size.height > 0 else { return }
        let x = point.x / size.width, y = point.y / size.height
        let spot: CGPoint = switch facing {
        case .portrait: CGPoint(x: x, y: y)
        case .upsideDown: CGPoint(x: 1-x, y: 1-y)
        case .landscapeLeft: CGPoint(x: 1-y, y: x)
        case .landscapeRight: CGPoint(x: y, y: 1-x)
        }
        guard area.contains(spot) else { return }
        finger = index
        target = NormalizedTargetPoint(u: spot.x, v: spot.y, margin: 0)
    }

    mutating func finish(_ index: Int, cancelled: Bool) -> NormalizedTargetPoint? {
        guard finger == index else { return nil }
        defer { finger = nil; target = nil }
        return cancelled ? nil : target
    }
}
