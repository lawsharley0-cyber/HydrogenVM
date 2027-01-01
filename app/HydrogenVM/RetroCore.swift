import Foundation

enum DeviceEra: String, CaseIterable, Sendable {
    case classic, holo
    var isHolo: Bool { self == .holo }
    var wallpaperKey: String { "device.wallpaper." + rawValue }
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

/// All destinations come from app IDs, never from imported filenames.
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
