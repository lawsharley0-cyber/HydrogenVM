import Foundation
#if canImport(CoreGraphics)
import CoreGraphics   // Apple platforms; Foundation on Linux exports the same geometry types
#endif

// Photo mode's choices. No UI here: tools/tests/swift/PlayerTests.swift tests it.

/// The shape of the photo.
enum PhotoShape: String, CaseIterable, Identifiable {
    case whole, square, tall, wide
    var id: String { rawValue }
    var title: String {
        switch self {
        case .whole: "Whole"
        case .square: "Square"
        case .tall: "Tall"
        case .wide: "Wide"
        }
    }
    /// Width by height; nil: that of the game.
    var ratio: CGFloat? {
        switch self {
        case .whole: nil
        case .square: 1
        case .tall: 9 / 16
        case .wide: 16 / 9
        }
    }
}

/// What the photo is printed on.
enum PhotoPaper: String, CaseIterable, Identifiable {
    case none, instant, postcard
    var id: String { rawValue }
    var title: String {
        switch self {
        case .none: "Just the picture"
        case .instant: "Instant photo"
        case .postcard: "Postcard"
        }
    }
    /// The white around the picture, as a part of its longer side: at the sides and the top, and below it.
    var border: (side: CGFloat, bottom: CGFloat) {
        switch self {
        case .none: (0, 0)
        case .instant: (0.05, 0.17)
        case .postcard: (0.035, 0.2)
        }
    }

    /// The whole print for a picture of this size, and where the picture is on it.
    func layout(_ picture: CGSize) -> (paper: CGSize, picture: CGRect) {
        let long = max(picture.width, picture.height), side = long * border.side
        return (CGSize(width: picture.width + 2 * side, height: picture.height + side + long * border.bottom),
                CGRect(origin: CGPoint(x: side, y: side), size: picture))
    }
}

/// Which part of the game's picture is on the photo.
struct PhotoFrame: Equatable {
    static let closest: CGFloat = 6
    /// Of the game's picture, in pixels.
    let size: CGSize
    var shape = PhotoShape.whole { didSet { center = clamped(center) } }
    private(set) var zoom: CGFloat = 1
    /// The middle of the photo, in pixels.
    private(set) var center: CGPoint

    init(_ size: CGSize) {
        self.size = size
        center = CGPoint(x: size.width / 2, y: size.height / 2)
    }

    private var cut: CGSize {
        let ratio = shape.ratio ?? size.width / max(size.height, 1)
        let whole = ratio * size.height <= size.width ? CGSize(width: ratio * size.height, height: size.height) : CGSize(width: size.width, height: size.width / ratio)
        return CGSize(width: whole.width / zoom, height: whole.height / zoom)
    }
    private func clamped(_ point: CGPoint) -> CGPoint {
        let cut = cut
        return CGPoint(x: min(max(point.x, cut.width / 2), size.width - cut.width / 2), y: min(max(point.y, cut.height / 2), size.height - cut.height / 2))
    }

    /// The part, in whole pixels, never past an edge.
    var rect: CGRect {
        let cut = cut, width = max(1, cut.width.rounded()), height = max(1, cut.height.rounded())
        return CGRect(x: min(max((center.x - cut.width / 2).rounded(), 0), max(size.width - width, 0)),
                      y: min(max((center.y - cut.height / 2).rounded(), 0), max(size.height - height, 0)), width: width, height: height)
    }
    var isZoomed: Bool { zoom > 1.01 }

    mutating func zoom(to next: CGFloat) {
        guard next.isFinite else { return }
        zoom = min(max(next, 1), Self.closest)
        center = clamped(center)
    }
    /// The fingers dragged the picture this far, on a photo that is shown this wide.
    mutating func drag(from start: PhotoFrame, by distance: CGSize, shown width: CGFloat) {
        guard width > 0 else { return }
        let pixels = cut.width / width
        center = clamped(CGPoint(x: start.center.x - distance.width * pixels, y: start.center.y - distance.height * pixels))
    }
}

/// What was done with the photo that is on the screen: "Saved" is said of that one, not of one before it.
struct PhotoWork: Equatable {
    enum Saving { case no, going, done }
    private(set) var saving = Saving.no
    /// The look that the picture has by now. nil: there is no picture yet.
    var drawn: String?
    private var photo = 0

    /// The picture has the look that is chosen: only then it may go anywhere.
    func isReady(for look: String) -> Bool { drawn == look }
    /// Another look, another part, other words: another photo.
    mutating func changed() {
        photo += 1
        saving = .no
    }
    mutating func save() -> Int {
        saving = .going
        return photo
    }
    mutating func ended(_ saved: Int, well: Bool) {
        if saved == photo { saving = well ? .done : .no }
    }
}

extension GuestOrientation {
    /// Clockwise quarter turns for a picture that is upright for `told`, when the player holds the game like this.
    func turns(after told: GuestOrientation) -> Int { (told.quarterTurns - quarterTurns + 4) % 4 }
    /// The same for a photo: `self` is what the game was told when the picture was taken, `chosen` how the player has it turned.
    func photoTurns(chosen: GuestOrientation?) -> Int { chosen?.turns(after: self) ?? 0 }
}
