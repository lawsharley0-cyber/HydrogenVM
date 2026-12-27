import CoreImage
import ImageIO
import SwiftUI
import Vision

/// A photo of the player's, made ready for a game.
enum PhotoCutter {
    /// The photo, upright and no larger than a game's picture needs it.
    static func read(_ data: Data) -> Still? {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        let how: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true,
                                    kCGImageSourceThumbnailMaxPixelSize: 2048]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, how as CFDictionary).map(Still.init)
    }

    /// The person, pet or thing in it without what is around it, as Photos does it. nil: nothing stands out.
    static func cutOut(_ photo: Still) -> Still? {
        let request = VNGenerateForegroundInstanceMaskRequest()
        let handler = VNImageRequestHandler(cgImage: photo.image)
        guard (try? handler.perform([request])) != nil, let found = request.results?.first, !found.allInstances.isEmpty,
              let buffer = try? found.generateMaskedImage(ofInstances: found.allInstances, from: handler, croppedToInstancesExtent: true) else { return nil }
        let image = CIImage(cvPixelBuffer: buffer)
        return CIContext().createCGImage(image, from: image.extent).map(Still.init)
    }
}
