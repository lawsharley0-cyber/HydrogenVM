import Foundation

/// Local geometry only. Material paths, scripts and external resources are ignored.
struct MuseumMesh: Sendable {
    struct Face: Sendable { let a, b, c: Int }
    let vertices: [SIMD3<Double>]
    let faces: [Face]
    static let byteLimit = 8 << 20

    init?(_ data: Data) {
        guard data.count <= Self.byteLimit, let text = String(data: data, encoding: .utf8) else { return nil }
        var points: [SIMD3<Double>] = [], triangles: [Face] = []
        var low = SIMD3<Double>(repeating: .infinity), high = SIMD3<Double>(repeating: -.infinity)
        for line in text.split(whereSeparator: \.isNewline) {
            let fields = line.prefix(while: { $0 != "#" }).split(maxSplits: 65, whereSeparator: \.isWhitespace)
            guard let type = fields.first else { continue }
            if type == "v" {
                guard points.count < 50000, fields.count >= 4, let x = Double(fields[1]),
                      let y = Double(fields[2]), let z = Double(fields[3]), abs(x) < 1e12, abs(y) < 1e12, abs(z) < 1e12 else { return nil }
                let p = SIMD3(x, y, z)
                for k in 0..<3 { low[k] = min(low[k], p[k]); high[k] = max(high[k], p[k]) }
                points.append(p)
            } else if type == "f" {
                guard (4...65).contains(fields.count) else { return nil }
                var face: [Int] = []
                for part in fields.dropFirst() {
                    guard let n = Int(part.prefix(while: { $0 != "/" })), n != 0 else { return nil }
                    let index = n > 0 ? n - 1 : points.count + n
                    guard points.indices.contains(index) else { return nil }
                    face.append(index)
                }
                for j in 2..<face.count {
                    guard triangles.count < 30000 else { return nil }
                    triangles.append(Face(a: face[0], b: face[j - 1], c: face[j]))
                }
            }
        }
        let extent = (high - low).max()
        guard !triangles.isEmpty, extent > 0, extent.isFinite else { return nil }
        let center = (high + low) * 0.5
        vertices = points.map { ($0 - center) / extent }
        faces = triangles
    }
}
