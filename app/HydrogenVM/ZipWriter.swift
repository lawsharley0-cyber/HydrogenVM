import Foundation
import zlib

/// Writes a .zip that `ZipReader`, the Files app and a computer can open. A file is packed in small pieces, so a large one
/// needs little memory. The same limits as for reading: what is written here can be read again.
final class ZipWriter {
    private let handle: FileHandle
    private var directory = Data()
    private var count = 0
    private var total = 0
    private var position = 0

    /// Starts a new file at `url`, in the place of an older one.
    init(url: URL) throws {
        try Data().write(to: url)
        handle = try FileHandle(forWritingTo: url)
    }

    func add(_ path: String, data: Data, modified: Date = Date()) throws {
        var rest = data[...]
        try add(path, modified: modified) { rest.isEmpty ? nil : { let piece = rest.prefix($0); rest = rest.dropFirst(piece.count); return Data(piece) }(Self.piece) }
    }

    func add(_ path: String, file: URL, modified: Date = Date()) throws {
        let source = try FileHandle(forReadingFrom: file)
        defer { try? source.close() }
        try add(path, modified: modified) { try source.read(upToCount: Self.piece) }
    }

    /// Writes the list of files at the end. Without it the file is no .zip.
    func finish() throws {
        let start = position
        try write(directory)
        var end = Data()
        end.u32(0x0605_4B50); end.u16(0); end.u16(0); end.u16(count); end.u16(count); end.u32(directory.count); end.u32(start); end.u16(0)
        try write(end)
        try handle.close()
    }

    private static let piece = 256 << 10

    private func write(_ data: Data) throws {
        try handle.write(contentsOf: data)
        position += data.count
    }

    private func add(_ path: String, modified: Date, next: () throws -> Data?) throws {
        let name = Data(path.utf8), start = position
        guard count < ZipReader.maxFiles, name.count < 0xFFFF else { throw ModError.tooLarge }
        let day = Calendar(identifier: .gregorian).dateComponents([.year, .month, .day, .hour, .minute, .second], from: modified)
        let year = min(max((day.year ?? 1980) - 1980, 0), 127)
        let date = year << 9 | (day.month ?? 1) << 5 | (day.day ?? 1), time = (day.hour ?? 0) << 11 | (day.minute ?? 0) << 5 | (day.second ?? 0) / 2
        // Unpacked by version 2.0, names in UTF-8, deflated. The sizes and the checksum follow once they are known.
        func facts(_ sum: UInt32, _ packed: Int, _ size: Int) -> Data {
            var facts = Data()
            facts.u16(20); facts.u16(1 << 11); facts.u16(8); facts.u16(time); facts.u16(date)
            facts.u32(Int(sum)); facts.u32(packed); facts.u32(size); facts.u16(name.count); facts.u16(0)
            return facts
        }
        func header(_ sum: UInt32, _ packed: Int, _ size: Int) -> Data {
            var header = Data()
            header.u32(0x0403_4B50); header.append(facts(sum, packed, size)); header.append(name)
            return header
        }
        try write(header(0, 0, 0))

        var stream = z_stream()
        guard deflateInit2_(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY, ZLIB_VERSION, Int32(MemoryLayout<z_stream>.size)) == Z_OK
        else { throw CocoaError(.fileWriteUnknown) }
        defer { deflateEnd(&stream) }
        var sum = UInt32(0), size = 0, packed = 0, out = [UInt8](repeating: 0, count: Self.piece)
        var ended = false
        while !ended {
            let piece = try next() ?? Data()
            ended = piece.isEmpty
            size += piece.count
            guard size <= ZipReader.maxFileBytes, total + size <= ZipReader.maxBytes else { throw ModError.tooLarge }
            try piece.withUnsafeBytes { source in
                let bytes = source.bindMemory(to: Bytef.self).baseAddress
                sum = UInt32(truncatingIfNeeded: crc32(uLong(sum), bytes, uInt(piece.count)))
                stream.next_in = UnsafeMutablePointer(mutating: bytes)
                stream.avail_in = uInt(piece.count)
                var full = true
                while full {
                    let room = out.count
                    let left = out.withUnsafeMutableBufferPointer { target -> Int in
                        stream.next_out = target.baseAddress
                        stream.avail_out = uInt(room)
                        _ = deflate(&stream, ended ? Z_FINISH : Z_NO_FLUSH)
                        return Int(stream.avail_out)
                    }
                    try write(Data(out[0..<room - left]))
                    packed += room - left
                    full = left == 0
                }
            }
        }
        total += size
        try handle.seek(toOffset: UInt64(start))
        try handle.write(contentsOf: header(sum, packed, size))
        try handle.seekToEnd()

        directory.u32(0x0201_4B50); directory.u16(3 << 8 | 20)   // made on Unix
        directory.append(facts(sum, packed, size))
        directory.u16(0); directory.u16(0); directory.u16(0)
        directory.u32(0o100644 << 16)                            // an ordinary file
        directory.u32(start)
        directory.append(name)
        count += 1
    }
}

private extension Data {
    mutating func u16(_ value: Int) { append(UInt8(truncatingIfNeeded: value)); append(UInt8(truncatingIfNeeded: value >> 8)) }
    mutating func u32(_ value: Int) { u16(value & 0xFFFF); u16(value >> 16 & 0xFFFF) }
}
