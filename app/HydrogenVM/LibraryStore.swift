import BackgroundTasks
import SwiftUI
import UIKit
import UniformTypeIdentifiers

extension HVMAppInfo: @unchecked Sendable {}

/// Tracks one active archive import (`.ipa`, `.apk`, or `.obb`) for the library progress banner.
struct ImportProgressItem: Identifiable, Equatable, Sendable {
    let id: String
    let fileName: String
    let totalBytes: Int64
    var completedBytes: Int64
    var phase: String
    var backgroundContinued: Bool

    var fractionCompleted: Double {
        guard totalBytes > 0 else { return 0 }
        return min(max(Double(completedBytes) / Double(totalBytes), 0), 1)
    }
}

/// Coordinates iOS 26 `BGContinuedProcessingTask` registration and execution for large imports (> ~200 MB),
/// falling back cleanly to `UIApplication.beginBackgroundTask` when unavailable or on older iOS.
@MainActor
final class BackgroundImportCoordinator {
    static let shared = BackgroundImportCoordinator()
    static let largeImportThresholdBytes: Int64 = 200 * 1024 * 1024
    static let taskIdentifierPrefix = "com.lfull.HydrogenVM.import."

    private var pendingHandlers: [String: @Sendable (Progress) async -> Bool] = [:]

    /// Starts a background-protected import. For archives >= ~200 MB on iOS 26+, requests a
    /// `BGContinuedProcessingTaskRequest` so iOS shows system background progress and keeps running
    /// across app switches; falls back to `beginBackgroundTask` if submission fails or for smaller files.
    func runImport(
        id: String,
        title: String,
        subtitle: String,
        totalBytes: Int64,
        onProgress: @escaping @MainActor (Int64, String, Bool) -> Void,
        work: @escaping @Sendable (@escaping @Sendable (Int64, String) -> Void) async -> Bool
    ) {
        let wantsContinued = totalBytes >= Self.largeImportThresholdBytes
        if wantsContinued, #available(iOS 26.0, *) {
            let identifier = "\(Self.taskIdentifierPrefix)\(id)"
            let registered = BGTaskScheduler.shared.register(forTaskWithIdentifier: identifier, using: nil) { [weak self] task in
                guard let continued = task as? BGContinuedProcessingTask else {
                    task.setTaskCompleted(success: false)
                    return
                }
                Task { @MainActor [weak self] in
                    guard let self, let handler = self.pendingHandlers.removeValue(forKey: identifier) else {
                        continued.setTaskCompleted(success: false)
                        return
                    }
                    continued.progress.totalUnitCount = max(1, totalBytes)
                    var cancelled = false
                    continued.expirationHandler = {
                        cancelled = true
                    }
                    let ok = await handler(continued.progress)
                    continued.setTaskCompleted(success: ok && !cancelled)
                }
            }

            if registered {
                pendingHandlers[identifier] = { sysProgress in
                    await work { bytes, phase in
                        sysProgress.completedUnitCount = min(sysProgress.totalUnitCount, max(0, bytes))
                        Task { @MainActor in
                            onProgress(bytes, phase, true)
                        }
                    }
                }
                let request = BGContinuedProcessingTaskRequest(
                    identifier: identifier,
                    title: title,
                    subtitle: subtitle
                )
                request.strategy = .queue
                do {
                    try BGTaskScheduler.shared.submit(request)
                    onProgress(0, "Continuing in background…", true)
                    return
                } catch {
                    pendingHandlers.removeValue(forKey: identifier)
                }
            }
        }

        // Fallback path: standard foreground/background-task continuation.
        var bgTask: UIBackgroundTaskIdentifier = .invalid
        bgTask = UIApplication.shared.beginBackgroundTask(withName: "Import \(title)") {
            if bgTask != .invalid {
                UIApplication.shared.endBackgroundTask(bgTask)
                bgTask = .invalid
            }
        }
        Task.detached {
            _ = await work { bytes, phase in
                Task { @MainActor in
                    onProgress(bytes, phase, false)
                }
            }
            await MainActor.run {
                if bgTask != .invalid {
                    UIApplication.shared.endBackgroundTask(bgTask)
                    bgTask = .invalid
                }
            }
        }
    }
}

/// Installed apps live in Documents/Apps/<bundle id>/<Name>.app, with the
/// app's sandbox (Documents/, Library/, tmp/) beside the bundle. Any .ipa
/// dropped into Documents through Files or Finder is imported on refresh.
struct InstalledApp: Identifiable, Hashable, Sendable {
    let info: HVMAppInfo
    var id: String { info.bundlePath }
    /// Directory that contains the `.app` plus the guest sandbox (`Documents/`, `Library/`, `tmp/`).
    var homeURL: URL { URL(filePath: info.bundlePath).deletingLastPathComponent() }
    /// Guest sandbox root. Same directory as `homeURL`.
    var dataDir: URL { homeURL }
    /// It runs as on an iPad, whose screen has another shape.
    var playsAsTablet: Bool { info.onlyTablet || (info.hasTabletVersion && PlaySettings.choice(info.bundleIdentifier).tabletVersion) }
    /// The installed `.app` bundle.
    var bundleDir: URL { URL(filePath: info.bundlePath) }
    /// What the app keeps about this game outside the game's own folder: its mods and the automatic backups.
    var keptDir: URL { Self.keptDir(homeURL.lastPathComponent) }
    static func keptDir(_ home: String) -> URL {
        URL.applicationSupportDirectory.appending(path: "HydrogenVM/Games", directoryHint: .isDirectory)
            .appending(path: home, directoryHint: .isDirectory)
    }
    /// Everyone's saves of this game. The one it has with mods is not among them: that is `modStore.moddedSave`.
    var saves: PlayerSaves { Self.saves(home: homeURL) }
    static func saves(home: URL) -> PlayerSaves {
        let kept = keptDir(home.lastPathComponent)
        return PlayerSaves(first: GameSave(home: home, backups: home.appending(path: "SaveBackups", directoryHint: .isDirectory),
                                           automatic: kept.appending(path: "AutomaticBackups", directoryHint: .isDirectory)),
                           folder: kept.appending(path: "Saves", directoryHint: .isDirectory))
    }
    /// The save of whoever plays now: what the game starts with, unless mods are on.
    var save: GameSave { saves.current.save }
    /// Every save but the first. Data that an Android game downloaded or came with goes to all of them.
    static func otherSaves(home: URL, mods: ModStore) -> [SaveSnapshotStore.OtherSave] {
        saves(home: home).all.dropFirst().map { .init(home: $0.save.home, player: $0.name) }
            + (mods.moddedSave.map { [.init(home: $0.home, player: nil)] } ?? [])
    }
    /// Name shown in the library: the display name, or the bundle name when that is empty.
    var title: String { info.displayName.isEmpty ? info.name : info.displayName }
}

@Observable
@MainActor
final class LibraryStore {
    /// The one library, shared by the Library and Settings tabs.
    static let shared = LibraryStore()

    /// Android packages imported through the .apk path (plain or split archives).
    nonisolated static let androidPackageExtensions: Set<String> = ["apk", "xapk", "apks", "apkm"]
    /// Every file kind the library imports.
    nonisolated static let importExtensions: Set<String> = androidPackageExtensions.union(["ipa", "obb"])
    /// The file picker's types, built once (a long literal of `UTType(...) ?? .zip` here was too slow
    /// for the Swift type checker).
    nonisolated static let importContentTypes: [UTType] = {
        var types: [UTType] = []
        for ext in ["ipa", "apk", "xapk", "apks", "apkm"] { types.append(UTType(filenameExtension: ext) ?? .zip) }
        types.append(UTType(filenameExtension: "obb") ?? .data)
        types.append(.zip)
        types.append(.data)
        return types
    }()
    private(set) var apps: [InstalledApp] = []
    private(set) var importing: [String] = []
    private(set) var importItems: [ImportProgressItem] = []
    var lastError: String?
    /// How often a save changed, or a game got another one: with mods, by starting over, after a game, or because someone
    /// else plays. A page that shows a save looks again when it does.
    var savesChanged = 0

    static var appsDir: URL { URL.documentsDirectory.appending(path: "Apps", directoryHint: .isDirectory) }

    private init() { refresh() }

    func refresh() {
        AppIcon.clearCache()
        let fm = FileManager.default
        try? fm.createDirectory(at: Self.appsDir, withIntermediateDirectories: true)
        // Pick up .ipa, .apk, and .obb files dropped into Documents (or the old Documents/Library).
        let dropped = [URL.documentsDirectory, URL.documentsDirectory.appending(path: "Library")]
            .flatMap { (try? fm.contentsOfDirectory(at: $0, includingPropertiesForKeys: nil)) ?? [] }
            .filter { Self.importExtensions.contains($0.pathExtension.lowercased()) }
        for archive in dropped { importIPA(at: archive, removeAfter: true) }
        reloadList()
    }

    private func reloadList() {
        let fm = FileManager.default
        var found: [InstalledApp] = []
        for dir in (try? fm.contentsOfDirectory(at: Self.appsDir, includingPropertiesForKeys: nil)) ?? [] {
            for item in (try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil)) ?? []
            where item.pathExtension == "app" {
                if let info = HVMEngine.appInfo(atPath: item.path(percentEncoded: false)) { found.append(InstalledApp(info: info)) }
            }
        }
        apps = found.sorted { $0.title.localizedCaseInsensitiveCompare($1.title) == .orderedAscending }
        // Shortcuts, Spotlight and Siri list one "Play <game>" per installed game.
        HydrogenShortcuts.updateAppShortcutParameters()
    }

    private func beginProgress(id: String, name: String, totalBytes: Int64) {
        importing.append(name)
        importItems.append(ImportProgressItem(
            id: id,
            fileName: name,
            totalBytes: max(1, totalBytes),
            completedBytes: 0,
            phase: "Staging \(name)…",
            backgroundContinued: totalBytes >= BackgroundImportCoordinator.largeImportThresholdBytes
        ))
    }

    private func updateProgress(id: String, completedBytes: Int64, phase: String, backgroundContinued: Bool) {
        guard let idx = importItems.firstIndex(where: { $0.id == id }) else { return }
        importItems[idx].completedBytes = min(importItems[idx].totalBytes, max(0, completedBytes))
        importItems[idx].phase = phase
        importItems[idx].backgroundContinued = backgroundContinued || importItems[idx].backgroundContinued
    }

    private func endProgress(id: String, name: String, failure: String?) {
        importing.removeAll { $0 == name }
        importItems.removeAll { $0.id == id }
        if let failure { lastError = "\(name): \(failure)" }
        reloadList()
    }

    /// Copies a file in 4 MB chunks while reporting byte progress.
    nonisolated private static func copyWithProgress(
        from source: URL,
        to destination: URL,
        baseBytes: Int64 = 0,
        phase: String,
        report: @Sendable (Int64, String) -> Void
    ) throws -> Int64 {
        let fm = FileManager.default
        if fm.fileExists(atPath: destination.path(percentEncoded: false)) {
            try fm.removeItem(at: destination)
        }
        let input = try FileHandle(forReadingFrom: source)
        defer { try? input.close() }
        fm.createFile(atPath: destination.path(percentEncoded: false), contents: nil)
        let output = try FileHandle(forWritingTo: destination)
        defer { try? output.close() }

        let chunkSize = 4 * 1024 * 1024
        var copied: Int64 = 0
        while true {
            let chunk = try input.read(upToCount: chunkSize) ?? Data()
            if chunk.isEmpty { break }
            try output.write(contentsOf: chunk)
            copied += Int64(chunk.count)
            report(baseBytes + copied, phase)
        }
        return copied
    }

    /// Copies (if needed) and extracts an .ipa, Android .apk, or Android .obb expansion file off the main thread.
    /// Archives over ~200 MB use `BGContinuedProcessingTask` on iOS 26+.
    func importIPA(at url: URL, removeAfter: Bool = false) {
        let ext = url.pathExtension.lowercased()
        // Split archives (.xapk/.apks/.apkm) hold a base .apk plus splits; the loader tells them
        // apart from a plain .apk by their contents, so they take the same path.
        if Self.androidPackageExtensions.contains(ext) { importAPK(at: url, removeAfter: removeAfter); return }
        if ext == "obb" { importOBB(at: url, removeAfter: removeAfter); return }

        let name = url.lastPathComponent
        let jobID = UUID().uuidString.lowercased()
        let scoped = url.startAccessingSecurityScopedResource()
        let fileSize = Int64((try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0)
        // Security-scoped URLs only live while we hold access, so stage a copy first.
        let staged = URL.temporaryDirectory.appending(path: jobID + ".ipa")
        beginProgress(id: jobID, name: name, totalBytes: max(1, fileSize * 2))
        do {
            try FileManager.default.copyItem(at: url, to: staged)
        } catch {
            if scoped { url.stopAccessingSecurityScopedResource() }
            endProgress(id: jobID, name: name, failure: error.localizedDescription)
            return
        }
        if scoped { url.stopAccessingSecurityScopedResource() }
        if removeAfter { try? FileManager.default.removeItem(at: url) }

        let root = Self.appsDir.path(percentEncoded: false)
        let stagedSize = max(1, fileSize)
        BackgroundImportCoordinator.shared.runImport(
            id: jobID,
            title: "Importing \(name)",
            subtitle: "Extracting iOS app archive",
            totalBytes: stagedSize,
            onProgress: { [weak self] bytes, phase, bg in
                self?.updateProgress(id: jobID, completedBytes: bytes, phase: phase, backgroundContinued: bg)
            }
        ) { report in
            var message: String?
            do {
                report(stagedSize / 3, "Extracting \(name)…")
                let info = try HVMEngine.importIPA(staged.path(percentEncoded: false), intoDirectory: root)
                report((stagedSize * 2) / 3, "Archiving \(info.displayName.isEmpty ? name : info.displayName)…")
                // @AppStorage defaults to on but writes nothing until toggled, so absent means on.
                let keepIpa = UserDefaults.standard.object(forKey: LibrarySettings.keepOriginalsKey) as? Bool ?? true
                if keepIpa {
                    let bundleId = info.bundleIdentifier
                    if let sha256 = staged.sha256 {
                        let appSupport = try FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true)
                        let ipaDir = appSupport.appendingPathComponent("HydrogenVM/IPAs/\(bundleId)", isDirectory: true)
                        try FileManager.default.createDirectory(at: ipaDir, withIntermediateDirectories: true)
                        let targetIPA = ipaDir.appendingPathComponent("\(sha256).ipa")
                        _ = try Self.copyWithProgress(from: staged, to: targetIPA, baseBytes: (stagedSize * 2) / 3, phase: "Saving reinstall copy…", report: report)
                    }
                }
                report(stagedSize, "Finished \(name)")
            } catch {
                message = (error as NSError).localizedDescription
            }
            try? FileManager.default.removeItem(at: staged)
            let failure = message
            await MainActor.run {
                self.endProgress(id: jobID, name: name, failure: failure)
            }
            return failure == nil
        }
    }

    /// Copies and extracts an Android .apk off the main thread.
    func importAPK(at url: URL, removeAfter: Bool = false) {
        let name = url.lastPathComponent
        let jobID = UUID().uuidString.lowercased()
        let scoped = url.startAccessingSecurityScopedResource()
        let fileSize = Int64((try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0)
        let staged = URL.temporaryDirectory.appending(path: jobID + ".apk")
        beginProgress(id: jobID, name: name, totalBytes: max(1, fileSize))
        do {
            try FileManager.default.copyItem(at: url, to: staged)
        } catch {
            if scoped { url.stopAccessingSecurityScopedResource() }
            endProgress(id: jobID, name: name, failure: error.localizedDescription)
            return
        }
        if scoped { url.stopAccessingSecurityScopedResource() }
        if removeAfter { try? FileManager.default.removeItem(at: url) }

        let root = Self.appsDir.path(percentEncoded: false)
        let stagedSize = max(1, fileSize)
        BackgroundImportCoordinator.shared.runImport(
            id: jobID,
            title: "Importing \(name)",
            subtitle: "Extracting Android package",
            totalBytes: stagedSize,
            onProgress: { [weak self] bytes, phase, bg in
                self?.updateProgress(id: jobID, completedBytes: bytes, phase: phase, backgroundContinued: bg)
            }
        ) { report in
            var message: String?
            do {
                report(stagedSize / 3, "Extracting \(name)…")
                let info = try HVMEngine.importAPK(staged.path(percentEncoded: false), intoDirectory: root)
                // Data that came with the game also goes to the game with mods, like an .obb on its own. If that or the copy
                // for a reinstall fails, the other is still done. What the player is told first is what the game misses.
                let app = InstalledApp(info: info), mods = app.modStore
                let shared = Result {
                    try SaveSnapshotStore.shareGameData(info.expansionFiles.map { "\(info.bundleIdentifier)/\($0)" }, of: app.homeURL) { InstalledApp.otherSaves(home: app.homeURL, mods: mods) }
                }
                // Kept like an .ipa, so Reinstall and Verify work for Android games too.
                let keep = UserDefaults.standard.object(forKey: LibrarySettings.keepOriginalsKey) as? Bool ?? true
                let original = Result {
                    guard keep, let sha256 = staged.sha256 else { return }
                    let appSupport = try FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true)
                    let dir = appSupport.appendingPathComponent("HydrogenVM/IPAs/\(info.bundleIdentifier)", isDirectory: true)
                    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
                    for old in (try? FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil)) ?? [] {
                        try? FileManager.default.removeItem(at: old)
                    }
                    _ = try Self.copyWithProgress(
                        from: staged,
                        to: dir.appendingPathComponent("\(sha256).apk"),
                        baseBytes: (stagedSize * 2) / 3,
                        phase: "Saving reinstall copy…",
                        report: report
                    )
                }
                try shared.get()
                try original.get()
                report(stagedSize, "Finished \(name)")
            } catch {
                message = (error as NSError).localizedDescription
            }
            try? FileManager.default.removeItem(at: staged)
            let failure = message
            await MainActor.run {
                self.endProgress(id: jobID, name: name, failure: failure)
            }
            return failure == nil
        }
    }

    /// Imports an Android `.obb` expansion file (`main.<ver>.<pkg>.obb` or `patch.<ver>.<pkg>.obb`)
    /// into the matching game's `Library/Caches/sdcard/Android/obb/<pkg>/` directory.
    func importOBB(at url: URL, removeAfter: Bool = false) {
        let name = url.lastPathComponent
        let jobID = UUID().uuidString.lowercased()
        let scoped = url.startAccessingSecurityScopedResource()
        let fileSize = Int64((try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0)
        let staged = URL.temporaryDirectory.appending(path: jobID + "-" + name)
        beginProgress(id: jobID, name: name, totalBytes: max(1, fileSize))
        do {
            try FileManager.default.copyItem(at: url, to: staged)
        } catch {
            if scoped { url.stopAccessingSecurityScopedResource() }
            endProgress(id: jobID, name: name, failure: error.localizedDescription)
            return
        }
        if scoped { url.stopAccessingSecurityScopedResource() }
        if removeAfter { try? FileManager.default.removeItem(at: url) }

        let packageID = Self.parseOBBPackageIdentifier(from: name)
            ?? apps.first(where: \.info.isAndroid)?.info.bundleIdentifier
        guard let packageID else {
            try? FileManager.default.removeItem(at: staged)
            endProgress(id: jobID, name: name, failure: "Install the Android game (.apk) first or name the file main.<version>.<package>.obb.")
            return
        }

        let home = Self.appsDir.appending(path: packageID, directoryHint: .isDirectory)
        // Not from `apps`: files that were put in the app's folder are imported before that list is there.
        let mods = InstalledApp.modStore(home: home, bundle: home, gameID: packageID)
        let stagedSize = max(1, fileSize)

        BackgroundImportCoordinator.shared.runImport(
            id: jobID,
            title: "Importing \(name)",
            subtitle: "Copying OBB expansion data for \(packageID)",
            totalBytes: stagedSize,
            onProgress: { [weak self] bytes, phase, bg in
                self?.updateProgress(id: jobID, completedBytes: bytes, phase: phase, backgroundContinued: bg)
            }
        ) { report in
            var message: String?
            do {
                // Moved there whole, also for the game with mods: one that starts meanwhile never sees half of it.
                try SaveSnapshotStore.importGameData(staged, to: "\(packageID)/\(name)", home: home) { InstalledApp.otherSaves(home: home, mods: mods) }
                report(stagedSize, "Copying \(name)…")
            } catch {
                message = (error as NSError).localizedDescription
            }
            try? FileManager.default.removeItem(at: staged)
            let failure = message
            await MainActor.run {
                self.endProgress(id: jobID, name: name, failure: failure)
            }
            return failure == nil
        }
    }

    /// Extracts `<package>` from standard OBB filenames (`main.123.com.example.game.obb` or `patch.123.com.example.game.obb`).
    nonisolated static func parseOBBPackageIdentifier(from fileName: String) -> String? {
        let lower = fileName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard lower.lowercased().hasSuffix(".obb") else { return nil }
        let stem = String(lower.dropLast(4))
        let parts = stem.split(separator: ".")
        if parts.count >= 4,
           ["main", "patch"].contains(parts[0].lowercased()),
           parts[1].allSatisfy(\.isNumber) {
            return parts.dropFirst(2).joined(separator: ".")
        }
        return nil
    }

    func delete(_ app: InstalledApp) {
        for folder in [app.homeURL, app.keptDir] { try? FileManager.default.removeItem(at: folder) }
        PlaySettings.forget(app.info.bundleIdentifier)
        PlayerTools.forget(app.info.bundleIdentifier)
        PlayRuleStore().forget(app.info.bundleIdentifier)
        if let appSupport = try? FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: false) {
            let ipaDir = appSupport.appendingPathComponent("HydrogenVM/IPAs/\(app.info.bundleIdentifier)", isDirectory: true)
            try? FileManager.default.removeItem(at: ipaDir)
        }
        reloadList()
    }

    /// The .ipa or .apk a game was imported from, if it was kept (LibrarySettings.keepOriginalsKey).
    static func keptOriginal(of app: InstalledApp) -> URL? {
        guard let support = try? FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: false) else { return nil }
        let folder = support.appendingPathComponent("HydrogenVM/IPAs/\(app.info.bundleIdentifier)", isDirectory: true)
        let files = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? []
        return files.first { $0.pathExtension.lowercased() == (app.info.isAndroid ? "apk" : "ipa") }
    }
}

struct AppIcon: View {
    @Environment(\.androidAppearance) private var holo
    let path: String?
    var size: CGFloat = 52
    var body: some View {
        Group {
            if let path, let image = AppIcon.load(path) {
                Image(uiImage: image).resizable().scaledToFit()
            } else {
                Image(systemName: "app.dashed").resizable().padding(10).foregroundStyle(.secondary)
            }
        }
        .frame(width: size, height: size)
        .clipShape(.rect(cornerRadius: holo ? 0 : 12))
        .shadow(color: .black.opacity(holo ? 0.45 : 0), radius: 2, y: 2)
    }

    /// Decoded icons by file path. Reading and decoding an icon on every redraw made the
    /// library stutter while scrolling; each icon is now decoded once.
    nonisolated(unsafe) private static let cache = NSCache<NSString, UIImage>()

    /// The icon if it is already decoded; never touches the disk (safe in a view's body).
    nonisolated static func cached(_ path: String) -> UIImage? { cache.object(forKey: path as NSString) }

    /// Old app icons are often Xcode-crushed (CgBI) PNGs that UIImage can't read;
    /// the engine's decoder handles both, via the bridge. Decoded once, ready to draw.
    nonisolated static func load(_ path: String) -> UIImage? {
        if let hit = cached(path) { return hit }
        guard let image = decode(path) else { return nil }
        let ready = image.preparingForDisplay() ?? image
        cache.setObject(ready, forKey: path as NSString)
        return ready
    }

    /// Any picture a game can hold, not cached (the Files screens show hundreds of them).
    nonisolated static func decode(_ path: String) -> UIImage? {
        // An Xcode-crushed PNG goes straight to the engine's decoder: UIImage would only fail on
        // it and log "Error -17102 decompressing image" for each icon in the library.
        var image: UIImage?
        if !isCrushedPNG(path) { image = UIImage(contentsOfFile: path) }
        if image == nil, let cg = HVMEngine.decodeImage(atPath: path) { image = UIImage(cgImage: cg) }
        return image
    }

    /// True for an iPhone-optimised ("CgBI") PNG: its first chunk, at byte 12, is CgBI.
    nonisolated static func isCrushedPNG(_ path: String) -> Bool {
        guard let handle = FileHandle(forReadingAtPath: path) else { return false }
        defer { try? handle.close() }
        guard let head = try? handle.read(upToCount: 16), head.count == 16 else { return false }
        return head.subdata(in: 12..<16) == Data("CgBI".utf8)
    }

    /// Forget decoded icons (after an import or reinstall replaced one).
    nonisolated static func clearCache() { cache.removeAllObjects() }
}
