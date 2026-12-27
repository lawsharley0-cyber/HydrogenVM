import UIKit
import Vision

/// Reads the numbers in a picture of the game, so that the player can tap one instead of typing it. All on this device.
enum NumberReader {
    /// `part`: only there, and larger. For small writing that wasn't read the first time.
    static func read(_ picture: Still, part: CGRect = CGRect(x: 0, y: 0, width: 1, height: 1)) async -> [NumberSpot] {
        await Task.detached(priority: .userInitiated) { lines(in: picture.image, part: part).flatMap(numbers) }.value
    }

    private struct Line { let text: String; let whole: CGRect; let box: (Range<String.Index>) -> CGRect? }

    private static func lines(in image: CGImage, part: CGRect) -> [Line] {
        let size = CGSize(width: image.width, height: image.height)
        let area = CGRect(x: part.minX * size.width, y: part.minY * size.height, width: part.width * size.width, height: part.height * size.height)
            .integral.intersection(CGRect(origin: .zero, size: size))
        guard area.width >= 8, area.height >= 8, let cut = image.cropping(to: area).flatMap(enlarged) else { return [] }
        let request = VNRecognizeTextRequest()
        request.recognitionLevel = .accurate
        request.usesLanguageCorrection = false   // it would make words of the numbers
        request.minimumTextHeight = 0.012
        do { try VNImageRequestHandler(cgImage: cut).perform([request]) } catch { return [] }
        // Vision counts from the lower left corner.
        func place(_ box: CGRect) -> CGRect {
            CGRect(x: (area.minX + box.minX * area.width) / size.width, y: (area.minY + (1 - box.maxY) * area.height) / size.height,
                   width: box.width * area.width / size.width, height: box.height * area.height / size.height)
        }
        return (request.results ?? []).compactMap { seen in
            guard let best = seen.topCandidates(1).first else { return nil }
            return Line(text: best.string, whole: place(seen.boundingBox)) { range in
                (try? best.boundingBox(for: range)).map { place($0.boundingBox) }
            }
        }
    }

    private static func numbers(in line: Line) -> [NumberSpot] {
        ScreenNumber.all(in: line.text).map { NumberSpot(number: $0.number, place: line.box($0.range) ?? line.whole) }
    }

    /// The pictures of the first games are small, and writing of a few pixels is hard to read.
    private static func enlarged(_ image: CGImage) -> CGImage? {
        let much = 1600 / CGFloat(max(image.width, image.height))
        guard much > 1 else { return image }
        let width = Int(CGFloat(image.width) * min(much, 4)), height = Int(CGFloat(image.height) * min(much, 4))
        guard let paper = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpaceCreateDeviceRGB(),
                                    bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return image }
        paper.interpolationQuality = .high
        paper.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
        return paper.makeImage() ?? image
    }
}
