import UIKit

/// A picture that can go from one thread to another: an image never changes.
struct Still: @unchecked Sendable, Equatable {
    let image: CGImage

    /// Clockwise, in quarters.
    func turned(_ quarters: Int) -> Still {
        let orientations: [UIImage.Orientation] = [.up, .right, .down, .left]
        let source = UIImage(cgImage: image, scale: 1, orientation: orientations[((quarters % 4) + 4) % 4])
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = true
        let drawn = UIGraphicsImageRenderer(size: source.size, format: format).image { _ in source.draw(at: .zero) }
        return drawn.cgImage.map(Still.init) ?? self
    }
}
