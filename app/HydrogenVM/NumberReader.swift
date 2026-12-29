import UIKit
import Vision

/// What iOS still lets the app take before it ends it.
enum FreeMemory {
    static var now: UInt64 {
        #if targetEnvironment(simulator)
        .max   // there is no limit on a Mac, and the question is answered with 0
        #else
        HVMCrashJournal.availableMemory()
        #endif
    }
}

/// Reads the numbers in a picture of the game, so that the player can tap one instead of typing it. All on this device.
///
/// The game is still in memory meanwhile, and iOS ends an app that takes too much of it. The careful reader wants several
/// hundred megabytes and keeps them, so the quick one, which is made for signs and digits, comes first, and one picture is
/// read at a time.
actor NumberReader {
    static let shared = NumberReader()
    /// What has to be free. With less than that the player types the number, as the page says anyway.
    private static let enough: UInt64 = 200 << 20, enoughForCare: UInt64 = 700 << 20

    /// `part`: only there, and larger. For small writing that wasn't read the first time.
    func read(_ picture: Still, part: CGRect? = nil) -> [NumberSpot] {
        for level in part == nil ? [VNRequestTextRecognitionLevel.fast] : [.fast, .accurate] {
            guard !Task.isCancelled, FreeMemory.now >= (level == .fast ? Self.enough : Self.enoughForCare) else { break }
            let found = autoreleasepool { Self.lines(in: picture.image, part: part ?? CGRect(x: 0, y: 0, width: 1, height: 1), level).flatMap(Self.numbers) }
            if !found.isEmpty { return found }
        }
        return []
    }

    func tooltip(_ picture: Still, area: CGRect) -> [(String, [NumberSpot])] {
        guard FreeMemory.now >= Self.enough else { return [] }
        let labels = Self.lines(in: picture.image, part: area, FreeMemory.now >= Self.enoughForCare ? .accurate : .fast)
        return labels.sorted { $0.whole.minY < $1.whole.minY }.prefix(24).map { ($0.text, Self.numbers(in: $0)) }
    }

    private struct Line { let text: String; let whole: CGRect; let box: (Range<String.Index>) -> CGRect? }

    private static func lines(in image: CGImage, part: CGRect, _ level: VNRequestTextRecognitionLevel) -> [Line] {
        let size = CGSize(width: image.width, height: image.height)
        let area = CGRect(x: part.minX * size.width, y: part.minY * size.height, width: part.width * size.width, height: part.height * size.height)
            .integral.intersection(CGRect(origin: .zero, size: size))
        guard area.width >= 8, area.height >= 8, let cut = image.cropping(to: area).flatMap(sized) else { return [] }
        let request = VNRecognizeTextRequest()
        request.recognitionLevel = level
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

    /// The pictures of the first games are small, and writing of a few pixels is hard to read. Those of today's phones are
    /// large, which only costs memory.
    private static func sized(_ image: CGImage) -> CGImage? {
        let much = 1600 / CGFloat(max(image.width, image.height))
        guard much > 1 || much < 0.8 else { return image }
        let width = Int(CGFloat(image.width) * min(much, 4)), height = Int(CGFloat(image.height) * min(much, 4))
        guard let paper = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpaceCreateDeviceRGB(),
                                    bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return image }
        paper.interpolationQuality = .high
        paper.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
        return paper.makeImage() ?? image
    }
}
