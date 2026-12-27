import Foundation

/// Cloth, wood, leather and wallpapers (Surfaces.swift): no seams, the same each time, and words can be read on them.
@main
enum SurfaceTests {
    nonisolated(unsafe) static var checks = 0

    static func check(_ ok: Bool, _ what: String) {
        guard ok else { print("FAILED  \(what)"); exit(1) }
        checks += 1
    }

    static func main() {
        for surface in Surface.allCases { tile(surface) }
        words()
        wallpapers()
        print("surfaces: \(checks) checks passed")
    }

    static func tile(_ surface: Surface) {
        let name = surface.rawValue, tile = surface.tile(scale: 3)
        check(tile.width > 0 && tile.height > 0 && tile.bytes.count == tile.width * tile.height * 4, "\(name) has all its pixels")
        check(opaque(tile), "\(name) covers what is under it")
        check(tile == surface.tile(scale: 3), "\(name) is the same each time")
        check(tile.width <= 512 && tile.height <= 512, "\(name) is small enough to be kept")
        // From the last column to the first of the next tile is a step like all others, and so it is from row to row.
        let columns = (0..<tile.width).map { x in (0..<tile.height).reduce(0.0) { $0 + abs(light(tile, x, $1) - light(tile, (x + 1) % tile.width, $1)) } / Double(tile.height) }
        let rows = (0..<tile.height).map { y in (0..<tile.width).reduce(0.0) { $0 + abs(light(tile, $1, y) - light(tile, $1, (y + 1) % tile.height)) } / Double(tile.width) }
        check(columns.last! <= columns.dropLast().max()! * 1.05 + 0.001, "\(name) goes on to the right without a seam: \(columns.last!), \(columns.dropLast().max()!)")
        check(rows.last! <= rows.dropLast().max()! * 1.05 + 0.001, "\(name) goes on downwards without a seam: \(rows.last!), \(rows.dropLast().max()!)")
    }

    /// 4.5 to 1 is what the guidelines for the web ask of small words.
    static func words() {
        for (surface, ink) in [(Surface.stripes, Surface.Ink.day), (.stripes, Surface.Ink.dayWarning), (.nightStripes, Surface.Ink.night), (.nightStripes, Surface.Ink.nightWarning),
                               (.felt, Surface.Ink.night), (.wood, Surface.Ink.night), (.leather, Surface.Ink.night)] {
            let ratio = contrast(ink, average(surface.tile(scale: 3)))
            check(ratio >= 4.5, "words on \(surface.rawValue) can be read: \(ratio)")
        }
        check(abs(contrast(0xffffff, 0) - 21) < 0.01 && contrast(0x777777, 0x777777 as UInt32) == 1, "the measure itself")
    }

    static func wallpapers() {
        check(Wallpaper(rawValue: "photo") == nil, "the player's own has another name")
        for one in Wallpaper.allCases where one.surface == nil {
            let picture = one.picture(width: 195, height: 422)
            check(opaque(picture) && picture == one.picture(width: 195, height: 422), "\(one.title) is the same each time")
            check(Set(stride(from: 0, to: picture.bytes.count, by: 4).map { picture.bytes[$0 + 2] }).count > 30, "\(one.title) is a picture")
            for (width, height) in [(1, 1), (3, 200), (300, 2), (422, 195)] {
                let odd = one.picture(width: width, height: height)
                check(odd.bytes.count == width * height * 4, "\(one.title) in \(width) by \(height)")
            }
        }
        check(Set(Wallpaper.allCases.map(\.title)).count == Wallpaper.allCases.count, "each has a name of its own")
    }

    // MARK: Measuring

    static func opaque(_ pixels: Surface.Pixels) -> Bool { stride(from: 3, to: pixels.bytes.count, by: 4).allSatisfy { pixels.bytes[$0] == 255 } }

    static func light(_ pixels: Surface.Pixels, _ x: Int, _ y: Int) -> Double {
        let at = (y * pixels.width + x) * 4
        return (Double(pixels.bytes[at]) + Double(pixels.bytes[at + 1]) + Double(pixels.bytes[at + 2])) / 765
    }

    static func average(_ pixels: Surface.Pixels) -> UInt32 {
        var sum = [0, 0, 0]
        for at in stride(from: 0, to: pixels.bytes.count, by: 4) { for part in 0..<3 { sum[part] += Int(pixels.bytes[at + part]) } }
        return sum.reduce(UInt32(0)) { $0 << 8 | UInt32($1 / (pixels.bytes.count / 4)) }
    }

    static func contrast(_ one: UInt32, _ other: UInt32) -> Double {
        func luminance(_ color: UInt32) -> Double {
            let parts = [16, 8, 0].map { shift -> Double in
                let part = Double(color >> UInt32(shift) & 0xff) / 255
                return part <= 0.04045 ? part / 12.92 : pow((part + 0.055) / 1.055, 2.4)
            }
            return 0.2126 * parts[0] + 0.7152 * parts[1] + 0.0722 * parts[2]
        }
        let (a, b) = (luminance(one), luminance(other))
        return (max(a, b) + 0.05) / (min(a, b) + 0.05)
    }
}
