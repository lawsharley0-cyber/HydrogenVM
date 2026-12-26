import Foundation

// Only on Linux. iOS and macOS have two names for the folders that an app writes in, /var/… and /private/var/…, and a list
// of what is in one gives the other name. Code that compares folders by their paths then works here and fails on an iPhone.
// So here it is the same: run.sh makes a temporary folder that is a link, and this gives the name it leads to.
extension FileManager {
    func contentsOfDirectory(at url: URL, includingPropertiesForKeys keys: [URLResourceKey]?, options: DirectoryEnumerationOptions = []) throws -> [URL] {
        let link = temporaryDirectory.path, path = url.path, real = path.hasPrefix(link + "/") ? temporaryDirectory.resolvingSymlinksInPath().path + path.dropFirst(link.count) : path
        return try contentsOfDirectory(atPath: path).filter { !options.contains(.skipsHiddenFiles) || !$0.hasPrefix(".") }
            .map { URL(fileURLWithPath: real, isDirectory: true).appendingPathComponent($0) }
    }
}
