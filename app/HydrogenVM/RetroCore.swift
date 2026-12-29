import Foundation

enum DeviceEra: String, CaseIterable, Sendable {
    case classic, holo
    var isHolo: Bool { self == .holo }
    var soundKey: String { "device.audio." + rawValue }
    var wallpaperKey: String { "device.wallpaper." + rawValue }
}

enum DeviceCue: String, CaseIterable, Identifiable, Sendable {
    case lock, unlock, typing, notification, ringtone, message, charging, alert, button, shutter, startup
    var id: String { rawValue }
    var label: String {
        switch self {
        case .typing: "Keyboard clicks"
        case .ringtone: "Ringtone"
        case .shutter: "Camera shutter"
        default: rawValue.capitalized
        }
    }

    // Short original non-musical effects. A damped resonator and a deterministic
    // noise burst model switches, metal clicks and electronic chirps.
    func wave(_ era: DeviceEra) -> Data {
        let spec: (Double, Double, Double, Double, Int) = switch self {
        case .lock: (540, 130, 0.09, 0.48, 2)
        case .unlock: (320, 980, 0.12, 0.24, 2)
        case .typing: (1260, 580, 0.034, 0.47, 1)
        case .notification: (1200, 1700, 0.35, 0.01, 1)
        case .ringtone: (825, 925, 0.25, 0.02, 6)
        case .message: (490, 1370, 0.15, 0.04, 2)
        case .charging: (550, 1520, 0.38, 0.01, 1)
        case .alert: (420, 310, 0.18, 0.07, 2)
        case .button: (860, 340, 0.046, 0.21, 1)
        case .shutter: (330, 110, 0.10, 0.85, 2)
        case .startup: (235, 1320, 0.66, 0.03, 1)
        }
        let (start, end, duration, noise, repeats) = spec
        let rate = 22050, span = Int(duration * Double(rate)), count = span * repeats
        var data = Data("RIFF".utf8)
        func word(_ n: Int, _ length: Int = 4) {
            for i in 0..<length { data.append(UInt8(truncatingIfNeeded: n >> (8*i))) }
        }
        word(36 + count*2)
        data.append(contentsOf: "WAVEfmt ".utf8)
        word(16); word(1,2); word(1,2); word(rate); word(rate*2); word(2,2); word(16,2)
        data.append(contentsOf: "data".utf8); word(count*2)
        var phase = 0.0, seed: UInt32 = 42
        for i in 0..<count {
            let fraction = Double(i % span) / Double(span)
            let frequency = start + (end-start) * fraction
            phase += 2 * Double.pi * frequency * (era.isHolo ? 1.36 : 1) / Double(rate)
            seed = seed &* 1664525 &+ 1013904223
            let hiss = (Double(seed) / Double(UInt32.max) * 2 - 1) * noise
            let tone = sin(phase) + 0.31 * sin(phase * (era.isHolo ? 2.53 : 1.99))
            let env = min(1, fraction * 75) * pow(1-fraction, era.isHolo ? 2 : 3)
            word(Int(17000 * env * (tone * (1-noise) + hiss)), 2)
        }
        return data
    }
}

struct PocketMath {
    var display = "0"
    private var saved: Double?
    private var op = ""
    private var reset = true
    mutating func press(_ key: String) {
        if key == "C" { self = Self(); return }
        if "0123456789.".contains(key) {
            if reset { display = "0"; reset = false }
            guard display.count < 13 else { return }
            if key == "." { if !display.contains(".") { display += "." } }
            else { display = display == "0" ? key : display + key }
            return
        }
        guard let n = Double(display) else { return }
        if key == "±" || key == "%" { show(key == "%" ? n/100 : -n); return }
        if let saved, !reset {
            switch op {
            case "+": show(saved+n)
            case "−": show(saved-n)
            case "×": show(saved*n)
            case "÷": show(saved/n)
            default: break
            }
        }
        saved = key == "=" ? nil : Double(display)
        op = key
        reset = true
    }
    private mutating func show(_ n: Double) {
        display = n.isFinite ? String(format: "%.12g", n) : "Error"
        reset = true
    }
}

struct PocketContact: Identifiable, Codable {
    var id = UUID()
    let name: String
    let digits: String
}

enum PocketLink {
    static func web(_ input: String) -> URL? {
        let text = input.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty, !text.contains(where: \.isWhitespace),
              let url = URL(string: text.contains("://") ? text : "https://" + text),
              ["https", "http"].contains(url.scheme?.lowercased() ?? ""),
              url.user == nil, url.password == nil, let host = url.host, !host.isEmpty else { return nil }
        return url
    }
    static func phone(_ number: String, message: Bool) -> URL? {
        let digits = number.filter { $0.isASCII && $0.isNumber }
        guard !digits.isEmpty, digits.count <= 15 else { return nil }
        return URL(string: (message ? "sms:" : "tel:") + (number.hasPrefix("+") ? "+" : "") + digits)
    }
}

/// All destinations come from app IDs and cue IDs, never from imported filenames.
struct ThemeFiles: Sendable {
    let root: URL
    let era: DeviceEra

    func location(for key: String) -> URL {
        precondition(!key.isEmpty && key.allSatisfy { $0.isLetter || $0.isNumber || $0 == "-" })
        return root.appendingPathComponent(era.rawValue, isDirectory: true).appendingPathComponent(key)
    }

    func put(_ data: Data, for key: String) throws {
        let url = location(for: key)
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url, options: .atomic)
    }

    func reset(_ key: String) throws {
        let url = location(for: key)
        if FileManager.default.fileExists(atPath: url.path) { try FileManager.default.removeItem(at: url) }
    }

    static func read(_ url: URL, limit: Int) throws -> Data {
        let file = try FileHandle(forReadingFrom: url)
        defer { try? file.close() }
        let data = try file.read(upToCount: limit + 1) ?? Data()
        guard !data.isEmpty, data.count <= limit else { throw CocoaError(.fileReadCorruptFile) }
        return data
    }
}
