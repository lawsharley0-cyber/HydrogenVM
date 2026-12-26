import Foundation

/// A recording made in the workshop, on its way into a game: the quiet before and after it goes, as a bird has to cry the
/// moment it flies, and it is made about as loud as the game's own sounds.
enum Recording {
    /// Louder than this at its loudest, or nothing was said (of 32767).
    static let faintest = 330
    static let peak = 29_000.0
    static let mostGain = 12.0

    /// `wave`: a .wav with 16 bits a sample. nil: it is something else, or there is only silence in it.
    static func tidied(_ wave: Data) -> Data? {
        guard let sound = read(wave) else { return nil }
        let count = sound.samples.count / sound.channels
        let loudest = sound.samples.lazy.map { abs(Int($0)) }.max() ?? 0
        guard count > 0, loudest >= faintest else { return nil }
        // What a room sounds like is far below what is said in it.
        let quiet = max(loudest / 25, 120)
        func isLoud(_ frame: Int) -> Bool { (0..<sound.channels).contains { abs(Int(sound.samples[frame * sound.channels + $0])) >= quiet } }
        let first = max(0, (0..<count).first(where: isLoud)! - sound.rate / 100)
        let last = min(count, (0..<count).last(where: isLoud)! + 1 + sound.rate / 12)
        let gain = min(peak / Double(loudest), mostGain), fade = min(sound.rate / 200, (last - first) / 2)
        var out: [Int16] = []
        out.reserveCapacity((last - first) * sound.channels)
        for frame in first..<last {
            // Without a click where it is cut.
            let edge = min(frame - first, last - 1 - frame), level = edge < fade ? gain * Double(edge) / Double(fade) : gain
            for channel in 0..<sound.channels {
                out.append(Int16(min(max(Double(sound.samples[frame * sound.channels + channel]) * level, -32_768), 32_767)))
            }
        }
        return write(out, rate: sound.rate, channels: sound.channels)
    }

    static func read(_ wave: Data) -> (samples: [Int16], rate: Int, channels: Int)? {
        let bytes = [UInt8](wave)
        func le(_ at: Int, _ count: Int) -> Int { (0..<count).reduce(0) { $0 | Int(bytes[at + $1]) << (8 * $1) } }
        guard bytes.count >= 12, bytes.starts(with: Array("RIFF".utf8)), bytes[8..<12].elementsEqual("WAVE".utf8) else { return nil }
        var at = 12, form: (rate: Int, channels: Int)?
        // iOS puts a piece of nothing before the sound, so that it starts at a round number.
        while at + 8 <= bytes.count {
            let size = le(at + 4, 4), start = at + 8
            if bytes[at..<start - 4].elementsEqual("fmt ".utf8), size >= 16, start + 16 <= bytes.count {
                let kind = le(start, 2)
                guard kind == 1 || kind == 0xFFFE, le(start + 14, 2) == 16, (1...2).contains(le(start + 2, 2)), (4_000...192_000).contains(le(start + 4, 4)) else { return nil }
                form = (le(start + 4, 4), le(start + 2, 2))
            } else if bytes[at..<start - 4].elementsEqual("data".utf8), let form {
                let end = min(bytes.count, start + size), whole = (end - start) / (2 * form.channels) * form.channels
                return ((0..<whole).map { Int16(truncatingIfNeeded: le(start + 2 * $0, 2)) }, form.rate, form.channels)
            }
            at = start + size + size % 2
        }
        return nil
    }

    static func write(_ samples: [Int16], rate: Int, channels: Int) -> Data {
        var out = Data()
        func text(_ text: String) { out.append(contentsOf: text.utf8) }
        func number(_ value: Int, _ count: Int) { for index in 0..<count { out.append(UInt8(truncatingIfNeeded: value >> (8 * index))) } }
        text("RIFF"); number(36 + samples.count * 2, 4); text("WAVEfmt "); number(16, 4)
        number(1, 2); number(channels, 2); number(rate, 4); number(rate * channels * 2, 4); number(channels * 2, 2); number(16, 2)
        text("data"); number(samples.count * 2, 4)
        for sample in samples { number(Int(sample), 2) }
        return out
    }
}
