import Foundation

/// Cloth, wood, leather and wallpapers, worked out number by number. No picture in here was made by someone else,
/// and nothing of this is stored in the app.
enum Surface: String, CaseIterable, Sendable {
    /// The ground of every list, light and dark.
    case stripes, nightStripes
    /// Behind the Home screen's icons.
    case linen
    /// The table that trophies stand on.
    case felt
    /// The museum's wall.
    case wood
    /// The play diary's cover.
    case leather

    /// Drawn with every pixel of the screen; the coarser ones look softer at two for a point.
    var isFine: Bool { self == .stripes || self == .nightStripes || self == .linen }

    /// Words that stand on a ground: dark ones on the pale stripes, light ones on everything else.
    enum Ink {
        static let day: UInt32 = 0x434d62, dayWarning: UInt32 = 0x7a3d00
        static let night: UInt32 = 0xf1f4f8, nightWarning: UInt32 = 0xf0b45c
    }

    /// Red, green, blue and full cover for every pixel, row by row from the top.
    struct Pixels: Sendable, Equatable {
        let width: Int, height: Int
        var bytes: [UInt8]

        init(width: Int, height: Int) {
            self.width = width
            self.height = height
            bytes = Array(repeating: 255, count: width * height * 4)
        }

        fileprivate mutating func set(_ x: Int, _ y: Int, _ color: Shade) {
            let at = (y * width + x) * 4
            bytes[at] = Shade.byte(color.red)
            bytes[at + 1] = Shade.byte(color.green)
            bytes[at + 2] = Shade.byte(color.blue)
        }
    }

    /// One tile that goes on without a seam in all directions. `scale` is how many pixels the screen has for a point.
    func tile(scale: Int = 2) -> Pixels {
        switch self {
        case .stripes: Self.stripes(scale, Shade(0xc5ccd4), Shade(0xcbd2d9))
        case .nightStripes: Self.stripes(scale, Shade(0x15181d), Shade(0x1a1e24))
        case .linen: Self.linen()
        case .felt: Self.felt()
        case .wood: Self.wood()
        case .leather: Self.leather()
        }
    }

    // MARK: The materials

    /// Seven points: five of the ground, two of a paler stripe.
    private static func stripes(_ scale: Int, _ ground: Shade, _ stripe: Shade) -> Pixels {
        var out = Pixels(width: 7 * scale, height: 32 * scale)   // tall: fewer tiles to draw
        for y in 0..<out.height { for x in 0..<out.width { out.set(x, y, x < 5 * scale ? ground : stripe) } }
        return out
    }

    /// Threads that run across and threads that run down, each a little lighter or darker along its way.
    private static func linen() -> Pixels {
        let side = 256
        var chance = Chance(seed: 6)
        let across = Threads(count: side, length: side, step: 32, &chance), down = Threads(count: side, length: side, step: 32, &chance)
        var out = Pixels(width: side, height: side)
        for y in 0..<side {
            for x in 0..<side {
                let light = across.at(y, x) * 0.075 + down.at(x, y) * 0.055 + (chance.next() - 0.5) * 0.02
                out.set(x, y, Shade(0x4b515b).lit(light))
            }
        }
        return out
    }

    /// Short fibres in every direction over soft patches.
    private static func felt() -> Pixels {
        let side = 256
        var chance = Chance(seed: 12)
        let fibres = Field(side: side, step: 2, &chance), tufts = Field(side: side, step: 8, &chance), patches = Field(side: side, step: 64, &chance)
        var out = Pixels(width: side, height: side)
        for y in 0..<side {
            for x in 0..<side {
                let light = fibres.at(x, y) * 0.10 + tufts.at(x, y) * 0.05 + patches.at(x, y) * 0.04 + (chance.next() - 0.5) * 0.10
                out.set(x, y, Shade(0x2c6a3c).lit(light))
            }
        }
        return out
    }

    /// Four boards, one above the other, with their grain and a dark gap between them.
    private static func wood() -> Pixels {
        let side = 512, board = side / 4
        var chance = Chance(seed: 21)
        let grain = Threads(count: side, length: side, step: 128, &chance), fine = Threads(count: side, length: side, step: 64, &chance)
        let sway = Field(side: side, step: 128, &chance)
        let tones = (0..<4).map { _ in (chance.next() - 0.5) * 0.07 }
        let shifts = (0..<4).map { _ in chance.whole(side) }
        var out = Pixels(width: side, height: side)
        for y in 0..<side {
            let number = y / board, inside = y % board
            for x in 0..<side {
                let along = (x + shifts[number]) % side
                // The grain isn't straight: it wanders by a few pixels, and it stays on its board.
                let row = min(max(Double(inside) + sway.at(along, y) * 7, 0), Double(board - 1))
                let lines = grain.between(Double(number * board) + row, along, wrap: number * board..<(number + 1) * board)
                var light = tones[number] + lines * 0.09 + fine.at(y, along) * 0.03
                if inside < 2 { light = -0.35 } else if inside == 2 { light += 0.10 } else if inside > board - 4 { light -= 0.08 }
                out.set(x, y, Shade(0x8f6038).lit(light))
            }
        }
        return out
    }

    /// Small bumps, lit from above.
    private static func leather() -> Pixels {
        let side = 256, cell = 12.8, cells = 20
        var chance = Chance(seed: 33)
        let spots = (0..<cells * cells).map { _ in (chance.next(), chance.next()) }
        let patches = Field(side: side, step: 64, &chance)
        /// How high the leather is there: up in the middle of a bump, down in the fold between two.
        func height(_ x: Double, _ y: Double) -> Double {
            let column = Int((x / cell).rounded(.down)), row = Int((y / cell).rounded(.down))
            var nearest = 9.0, second = 9.0
            for r in row - 1...row + 1 {
                for c in column - 1...column + 1 {
                    let spot = spots[((r + cells) % cells) * cells + (c + cells) % cells]
                    let dx = (Double(c) + spot.0) - x / cell, dy = (Double(r) + spot.1) - y / cell
                    let far = (dx * dx + dy * dy).squareRoot()
                    if far < nearest { (nearest, second) = (far, nearest) } else if far < second { second = far }
                }
            }
            return min((second - nearest) * 2.2, 1)
        }
        var heights = Array(repeating: 0.0, count: side * side)
        for y in 0..<side { for x in 0..<side { heights[y * side + x] = height(Double(x), Double(y)) } }
        var out = Pixels(width: side, height: side)
        for y in 0..<side {
            for x in 0..<side {
                let here = heights[y * side + x], above = heights[(y + side - 1) % side * side + x]
                let light = (here - above) * 0.16 + (here - 0.7) * 0.10 + patches.at(x, y) * 0.03 + (chance.next() - 0.5) * 0.02
                out.set(x, y, Shade(0x6a4128).lit(light))
            }
        }
        return out
    }
}

/// What the Home screen's icons lie on.
enum Wallpaper: String, CaseIterable, Identifiable, Sendable {
    case ocean, linen, rain, stars, wood
    static let key = "library.wallpaper"
    var id: String { rawValue }

    var title: String {
        switch self {
        case .ocean: "Ocean"
        case .linen: "Linen"
        case .rain: "Rain"
        case .stars: "Night sky"
        case .wood: "Wood"
        }
    }

    /// What is repeated. nil: this one is a whole picture.
    var surface: Surface? {
        switch self {
        case .linen: .linen
        case .wood: .wood
        case .ocean, .rain, .stars: nil
        }
    }

    func picture(width: Int, height: Int) -> Surface.Pixels {
        if self == .ocean { return Self.ocean(width, height) }
        return self == .rain ? Self.rain(width, height) : Self.stars(width, height)
    }

    /// Long, wind-blown reflections with more visible ripples toward the foreground.
    private static func ocean(_ width: Int, _ height: Int) -> Surface.Pixels {
        var out = Surface.Pixels(width: width, height: height)
        var chance = Chance(seed: 61)
        let water = Field(side: 512, step: 8, &chance)
        let glints = Field(side: 512, step: 4, &chance)
        for y in 0..<height {
            let depth = Double(y) / Double(max(1, height - 1))
            let base = depth < 0.36
                ? Shade(0xa5c3df).mixed(with: Shade(0x467da8), depth / 0.36)
                : Shade(0x467da8).mixed(with: Shade(0x06141f), (depth - 0.36) / 0.64)
            let row = 490 * log(1 + 2.6 * depth)
            for x in 0..<width {
                let u = Double(x) / Double(width)
                let col = 36 * u
                let bend = 2 * sin(4 * u + depth * 18) + sin(9 * u - depth * 27)
                let swell = water.sample(col, row + bend + 512)
                let ripple = glints.sample(col * 3, row * 2 + bend + 512)
                let light = (swell * 0.12 + ripple * 0.04) * (0.5 + 0.4 * sin(depth * .pi))
                out.set(x, y, base.lit(light - 0.09 * abs(u - 0.5)))
            }
        }
        return out
    }

    /// Drops of water on a blue pane: dark at the top, light at the bottom, with a small shine.
    private static func rain(_ width: Int, _ height: Int) -> Surface.Pixels {
        var out = Surface.Pixels(width: width, height: height)
        var chance = Chance(seed: 7)
        let glow = Field(side: 256, step: 128, &chance)
        var shades = Array(repeating: Shade(0), count: width * height)
        for y in 0..<height {
            let down = Double(y) / Double(max(height - 1, 1))
            for x in 0..<width {
                shades[y * width + x] = Shade(0x2d5f86).mixed(with: Shade(0x0e2a45), down).lit(glow.at(x * 256 / max(width, 1) % 256, y * 256 / max(height, 1) % 256) * 0.05)
            }
        }
        // As many as the pane is large, from many small ones to a few big ones that lie on top.
        let unit = Double(width) / 390, count = Int(Double(width * height) / (unit * unit * 330))
        var drops = (0..<count).map { _ -> (x: Double, y: Double, r: Double) in
            let size = chance.next()
            return (chance.next() * Double(width), chance.next() * Double(height), (1.2 + pow(size, 9) * 17) * unit)
        }
        drops.sort { $0.r < $1.r }
        for drop in drops {
            let tall = drop.r * (1 + chance.next() * 0.25), reach = Int(tall + 3)
            let left = Int(drop.x) - reach, top = Int(drop.y) - reach
            for y in max(top, 0)..<max(min(top + 2 * reach, height), max(top, 0)) {
                for x in max(left, 0)..<max(min(left + 2 * reach, width), max(left, 0)) {
                    let dx = (Double(x) + 0.5 - drop.x) / drop.r, dy = (Double(y) + 0.5 - drop.y) / tall
                    let far = (dx * dx + dy * dy).squareRoot()
                    let at = y * width + x
                    if far < 1 {
                        let edge = min((1 - far) * drop.r, 1)                               // a soft rim, one pixel wide
                        let bend = dy * 0.24 + (far * far * far) * (dy > 0 ? 0.16 : -0.12)
                        let shineX = dx + 0.32, shineY = dy + 0.42
                        let shine = drop.r > 3 ? max(0, 1 - (shineX * shineX + shineY * shineY) / 0.035) : 0
                        shades[at] = shades[at].mixed(with: shades[at].lit(bend + 0.03 + shine * 0.65), edge)
                    } else if dy > 0 && far < 1.3 && drop.r > 2.5 {
                        shades[at] = shades[at].lit(-(1.3 - far) * 0.35)                    // its shadow
                    }
                }
            }
        }
        for y in 0..<height { for x in 0..<width { out.set(x, y, shades[y * width + x]) } }
        return out
    }

    /// A deep blue night with a pale band across it.
    private static func stars(_ width: Int, _ height: Int) -> Surface.Pixels {
        var out = Surface.Pixels(width: width, height: height)
        var chance = Chance(seed: 1977)
        let clouds = Field(side: 256, step: 64, &chance), wisps = Field(side: 256, step: 16, &chance), fine = Field(side: 256, step: 4, &chance)
        var shades = Array(repeating: Shade(0), count: width * height)
        for y in 0..<height {
            for x in 0..<width {
                let across = Double(x) / Double(width), down = Double(y) / Double(height)
                let u = x * 256 / max(width, 1) % 256, v = y * 512 / max(height, 1) % 256
                let smoke = clouds.at(u, v) * 0.6 + wisps.at(u, v) * 0.3 + fine.at(u, v) * 0.1
                let away = abs(down - 0.75 + across * 0.55) + smoke * 0.10
                let band = max(0, 1 - away * 3.2)
                let ground = Shade(0x070b1c).mixed(with: Shade(0x1b2450), down * 0.8)
                shades[y * width + x] = ground.mixed(with: Shade(0x8a6fb0), band * band * 0.75).mixed(with: Shade(0xf0c9b0), pow(band, 5) * 0.35)
                    .lit((chance.next() - 0.5) * 0.012)
            }
        }
        let unit = Double(width) / 390, count = Int(Double(width * height) / (unit * unit * 420))
        for _ in 0..<count {
            let x0 = chance.next() * Double(width), y0 = chance.next() * Double(height), bright = pow(chance.next(), 5)
            let r = (0.45 + bright * 1.5) * unit, reach = Int(r * 3 + 2), power = 0.35 + bright * 0.65
            for y in max(Int(y0) - reach, 0)..<max(min(Int(y0) + reach + 1, height), 0) {
                for x in max(Int(x0) - reach, 0)..<max(min(Int(x0) + reach + 1, width), 0) {
                    let dx = Double(x) + 0.5 - x0, dy = Double(y) + 0.5 - y0
                    let light = power * exp(-(dx * dx + dy * dy) / (r * r))
                    shades[y * width + x] = shades[y * width + x].mixed(with: Shade(0xfdf8ff), min(light, 1))
                }
            }
        }
        for y in 0..<height { for x in 0..<width { out.set(x, y, shades[y * width + x]) } }
        return out
    }
}

// MARK: - What they are made of

/// A color as three numbers from 0 to 1.
private struct Shade {
    var red: Double, green: Double, blue: Double

    init(_ hex: UInt32) {
        red = Double(hex >> 16 & 0xff) / 255
        green = Double(hex >> 8 & 0xff) / 255
        blue = Double(hex & 0xff) / 255
    }

    /// Lighter (up to 1) or darker (down to -1).
    func lit(_ by: Double) -> Shade {
        var out = self
        out.red += by; out.green += by; out.blue += by
        return out
    }

    func mixed(with other: Shade, _ part: Double) -> Shade {
        let part = min(max(part, 0), 1)
        var out = self
        out.red += (other.red - red) * part
        out.green += (other.green - green) * part
        out.blue += (other.blue - blue) * part
        return out
    }

    static func byte(_ value: Double) -> UInt8 { UInt8(min(max(value, 0), 1) * 255 + 0.5) }
}

/// The same numbers every time, so that a material always looks the same.
private struct Chance {
    private var state: UInt64
    init(seed: UInt64) { state = seed }

    /// From 0 up to 1.
    mutating func next() -> Double {
        state &+= 0x9e37_79b9_7f4a_7c15
        var z = state
        z = (z ^ (z >> 30)) &* 0xbf58_476d_1ce4_e5b9
        z = (z ^ (z >> 27)) &* 0x94d0_49bb_1331_11eb
        return Double((z ^ (z >> 31)) >> 11) / 9_007_199_254_740_992
    }

    mutating func whole(_ limit: Int) -> Int { Int(next() * Double(limit)) }
}

/// Soft hills and valleys from -1 to 1 on a square that goes on without a seam.
private struct Field {
    private let side: Int
    private let values: [Double]

    init(side: Int, step: Int, _ chance: inout Chance) {
        self.side = side
        let points = side / step
        let grid = (0..<points * points).map { _ in chance.next() * 2 - 1 }
        var values = Array(repeating: 0.0, count: side * side)
        for y in 0..<side {
            let y0 = y / step, y1 = (y0 + 1) % points, ty = Self.soft(Double(y % step) / Double(step))
            for x in 0..<side {
                let x0 = x / step, x1 = (x0 + 1) % points, tx = Self.soft(Double(x % step) / Double(step))
                let top = grid[y0 * points + x0] + (grid[y0 * points + x1] - grid[y0 * points + x0]) * tx
                let bottom = grid[y1 * points + x0] + (grid[y1 * points + x1] - grid[y1 * points + x0]) * tx
                values[y * side + x] = top + (bottom - top) * ty
            }
        }
        self.values = values
    }

    func sample(_ x: Double, _ y: Double) -> Double {
        let i = Int(x) % side, j = Int(y) % side
        let next = (i + 1) % side, below = (j + 1) % side
        let u = x - floor(x), v = y - floor(y)
        let a = at(i, j) * (1 - u) + at(next, j) * u
        let b = at(i, below) * (1 - u) + at(next, below) * u
        return a * (1 - v) + b * v
    }

    static func soft(_ t: Double) -> Double { t * t * (3 - 2 * t) }
    func at(_ x: Int, _ y: Int) -> Double { values[y * side + x] }
}

/// Threads beside each other, each lighter and darker along its way, from -1 to 1. Their ends meet.
private struct Threads {
    private let length: Int
    private let values: [Double]

    init(count: Int, length: Int, step: Int, _ chance: inout Chance) {
        self.length = length
        let points = length / step
        var values: [Double] = []
        values.reserveCapacity(count * length)
        for _ in 0..<count {
            let knots = (0..<points).map { _ in chance.next() * 2 - 1 }
            for at in 0..<length {
                let first = at / step, part = Field.soft(Double(at % step) / Double(step))
                values.append(knots[first] + (knots[(first + 1) % points] - knots[first]) * part)
            }
        }
        self.values = values
    }

    func at(_ thread: Int, _ along: Int) -> Double { values[thread * length + along] }

    /// Between two threads. `wrap` says which ones belong together.
    func between(_ thread: Double, _ along: Int, wrap: Range<Int>) -> Double {
        let first = min(max(Int(thread), wrap.lowerBound), wrap.upperBound - 1), second = min(first + 1, wrap.upperBound - 1)
        let part = thread - Double(first)
        return at(first, along) + (at(second, along) - at(first, along)) * part
    }
}
