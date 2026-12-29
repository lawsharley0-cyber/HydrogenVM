import CryptoKit
import PhotosUI
import ImageIO
import SwiftUI

/// "Catch pictures", between its page and the engine (runtime/gl/PictureCatcher.hpp): every picture that the game handed to the
/// graphics chip, also from a packed game that the museum can't open. What the player puts in stays, for the next start too.
@MainActor @Observable
final class PictureHunter {
    struct Caught: Identifiable, Equatable, Sendable {
        let id: String
        let width: Int, height: Int
        let onScreen: Bool
        var swapped: Bool
        let small: Still?
    }
    private(set) var pictures: [Caught] = []
    private(set) var isLooking = false
    private(set) var isBusy = false
    /// 0...1 while all are mixed.
    private(set) var progress: Double?
    var problem: String?
    private(set) var keptMessage: String?
    var inMuseum: Bool { session == nil }
    private var gallery: URL { folder.appendingPathComponent("museum", isDirectory: true) }
    private func kept(_ id: String) -> URL { gallery.appendingPathComponent(id + ".png") }

    /// Save only on request. A texture may be large, so avoid keeping its pixels in memory.
    func keepInMuseum() async {
        guard !isBusy, session != nil else { return }
        isBusy = true
        defer { isBusy = false }
        let fm = FileManager.default
        do { try fm.createDirectory(at: gallery, withIntermediateDirectories: true) }
        catch { problem = error.localizedDescription; return }
        let previous = (try? fm.contentsOfDirectory(at: gallery, includingPropertiesForKeys: [.fileSizeKey])) ?? []
        var space = (128 << 20) - previous.reduce(0) { $0 + ((try? $1.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0) }
        var count = previous.count, added = 0
        stops = false
        progress = 0
        for (i, one) in pictures.enumerated() {
            if stops || Task.isCancelled || count >= 512 { break }
            progress = Double(i + 1) / Double(pictures.count)
            guard !isThere(kept(one.id)), one.width > 0, one.height > 0,
                  one.width <= 8192, one.height <= 8192, one.width * one.height <= 16_777_216 else { continue }
            let original = own(one.id), existed = isThere(original)
            guard await save(one.id) else { continue }
            defer { if !existed && !one.swapped { try? fm.removeItem(at: original) } }
            guard let size = try? original.resourceValues(forKeys: [.fileSizeKey]).fileSize, size <= space else { continue }
            do {
                try fm.copyItem(at: original, to: kept(one.id))
                space -= size
                added += 1
                count += 1
            } catch { problem = error.localizedDescription; break }
        }
        progress = nil
        keptMessage = "Added \(added) pictures. \(count) kept in the museum (up to 512 or 128 MB per game)."
    }

    func loadGallery() async {
        isLooking = true
        defer { isLooking = false }
        let gallery = gallery, folder = folder
        pictures = await Task.detached(priority: .userInitiated) {
            let files = (try? FileManager.default.contentsOfDirectory(at: gallery, includingPropertiesForKeys: nil)) ?? []
            return files.sorted { $0.lastPathComponent < $1.lastPathComponent }.prefix(512).compactMap { file -> Caught? in
                guard file.pathExtension == "png", let original = CGImageSourceCreateWithURL(file as CFURL, nil),
                      let info = CGImageSourceCopyPropertiesAtIndex(original, 0, nil) as? [CFString: Any],
                      let width = info[kCGImagePropertyPixelWidth] as? Int, let height = info[kCGImagePropertyPixelHeight] as? Int else { return nil }
                let override = folder.appendingPathComponent(file.lastPathComponent)
                let replacement = FileManager.default.fileExists(atPath: override.path) ? CGImageSourceCreateWithURL(override as CFURL, nil) : nil
                let options = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceThumbnailMaxPixelSize: 144] as [CFString: Any]
                let small = CGImageSourceCreateThumbnailAtIndex(replacement ?? original, 0, options as CFDictionary)
                return Caught(id: file.deletingPathExtension().lastPathComponent, width: width, height: height, onScreen: false,
                              swapped: replacement != nil, small: small.map { Still(image: $0) })
            }
        }.value
    }

    func clearGallery() {
        guard !isBusy else { return }
        do { try FileManager.default.removeItem(at: gallery); pictures = [] }
        catch { problem = error.localizedDescription }
    }
    @ObservationIgnored weak var session: HVMSession?
    @ObservationIgnored private let folder: URL
    @ObservationIgnored private var stops = false

    init(game: String) { folder = PlayRuleStore().pictures(game) }

    private func mine(_ key: String) -> URL { folder.appending(path: key + ".png") }
    private func own(_ key: String) -> URL { folder.appending(path: key + "-was.png") }
    /// Beside a picture that "Mix them all up" put in. Without it, what is in the place is the player's own choice.
    private func mix(_ key: String) -> URL { folder.appending(path: key + ".mixed") }
    private func isThere(_ file: URL) -> Bool { FileManager.default.fileExists(atPath: file.path(percentEncoded: false)) }
    var hasSwaps: Bool { pictures.contains(where: \.swapped) }

    func look() async {
        guard let session, !isLooking else { return }
        isLooking = true
        pictures = await withCheckedContinuation { (go: CheckedContinuation<[Caught], Never>) in
            session.lookAtPictures { all in
                go.resume(returning: all.map { Caught(id: $0.key, width: $0.width, height: $0.height, onScreen: $0.onScreen, swapped: $0.swapped, small: $0.small.map { Still(image: $0) }) })
            }
        }
        isLooking = false
    }
    private func save(_ key: String) async -> Bool {
        if isThere(own(key)) { return true }
        guard let session else {
            // Reloading a live game needs the original even after the gallery is cleared.
            do { try FileManager.default.copyItem(at: kept(key), to: own(key)); return true }
            catch { return false }
        }
        return await withCheckedContinuation { go in session.savePicture(key) { go.resume(returning: $0) } }
    }
    private func reload() async {
        guard let session else { await loadGallery(); return }
        _ = await withCheckedContinuation { (go: CheckedContinuation<Int, Never>) in session.reloadPictures { go.resume(returning: $0) } }
        await look()
    }

    /// `data`: a PNG.
    func swap(_ one: Caught, with data: Data) async {
        guard !isBusy else { return }
        isBusy = true
        defer { isBusy = false }
        guard await save(one.id) else { problem = "The game doesn\u{2019}t have this picture any more."; return }
        try? FileManager.default.removeItem(at: mix(one.id))
        do { try data.write(to: mine(one.id), options: .atomic) } catch { problem = error.localizedDescription; return }
        await reload()
    }
    func swap(_ one: Caught, with other: Caught) async {
        guard !isBusy else { return }
        isBusy = true
        let isSaved = inMuseum ? isThere(kept(other.id)) : await save(other.id)
        isBusy = false
        guard isSaved, let data = try? Data(contentsOf: inMuseum ? kept(other.id) : own(other.id)) else { problem = "The game doesn\u{2019}t have this picture any more."; return }
        await swap(one, with: data)
    }
    func putBack(_ some: [Caught]) async {
        guard !isBusy else { return }
        isBusy = true
        defer { isBusy = false }
        for one in some { for file in [mine(one.id), mix(one.id)] { try? FileManager.default.removeItem(at: file) } }
        await reload()
    }
    /// All pictures of about the same shape and size change places. Not the smallest: many of those are lights and letters. And
    /// not those that the player chose one for: that photo is kept nowhere else.
    func mixAll() async {
        guard !isBusy else { return }
        isBusy = true
        stops = false
        progress = 0
        let pairs = Self.mixed(pictures.filter { !isThere(mine($0.id)) || isThere(mix($0.id)) }.map { ($0.id, $0.width, $0.height) })
        for (index, pair) in pairs.enumerated() where !stops {
            if await save(pair.0), (inMuseum ? isThere(kept(pair.1)) : await save(pair.1)), let data = try? Data(contentsOf: inMuseum ? kept(pair.1) : own(pair.1)), (try? Data().write(to: mix(pair.0))) != nil {
                try? data.write(to: mine(pair.0), options: .atomic)
            }
            progress = Double(index + 1) / Double(max(pairs.count, 1))
        }
        progress = nil
        isBusy = false
        if pairs.isEmpty { problem = "No two of these pictures are alike enough to change places." }
        await reload()
    }
    func stop() { stops = true }

    static func mixed(_ all: [(id: String, width: Int, height: Int)]) -> [(String, String)] {
        struct Shape: Hashable { let area: Int, tall: Int }
        let groups = Dictionary(grouping: all.filter { min($0.width, $0.height) >= 24 }) { one in
            Shape(area: Int((log2(Double(one.width * one.height)) / 2).rounded()), tall: Int((log2(Double(one.height) / Double(one.width)) * 1.5).rounded()))
        }
        return groups.values.filter { $0.count > 1 }.flatMap { group in
            let order = group.shuffled()
            return order.indices.map { (order[$0].id, order[($0 + 1) % order.count].id) }
        }
    }
}

struct CatchPage: View {
    let hunter: PictureHunter
    let close: () -> Void
    @State private var chosen: PictureHunter.Caught?
    @State private var asksMix = false
    @State private var asksClear = false

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(alignment: .leading, spacing: 18) {
                    if let progress = hunter.progress {
                        ProgressView(value: progress) { Text("Processing pictures…") }
                        Button("Stop", role: .destructive) { hunter.stop() }
                    } else if hunter.isLooking, hunter.pictures.isEmpty {
                        ProgressView("Looking at what the game draws with\u{2026}").frame(maxWidth: .infinity).padding(40)
                    } else if hunter.pictures.isEmpty {
                        Text(hunter.inMuseum ? "While playing, open Catch pictures and tap Add to museum. Visit different levels to discover more textures." : "Nothing was caught. The game draws in a way that the app can\u{2019}t look at, or hasn\u{2019}t drawn anything yet. Play a little and try again.").padding(.top, 20)
                    } else {
                        Text(hunter.inMuseum ? "Tap a texture to replace it on the next launch." : "Tap a picture to replace it or keep these textures for later.").foregroundStyle(Gloss.groundInk)
                        if hunter.inMuseum {
                            Button("Clear gallery", role: .destructive) { asksClear = true }
                        } else {
                            Button("Add to museum", systemImage: "building.columns") { Task { await hunter.keepInMuseum() } }
                                .accessibilityIdentifier("catch-keep")
                            if let message = hunter.keptMessage { Text(message).font(.footnote) }
                        }
                        HStack {
                            Button("Mix them all up", systemImage: "shuffle") { asksMix = true }.accessibilityIdentifier("catch-mix")
                            if hunter.hasSwaps { Button("Put all back", systemImage: "arrow.uturn.backward") { Task { await hunter.putBack(hunter.pictures) } }.accessibilityIdentifier("catch-back-all") }
                        }
                        .buttonStyle(.bordered)
                        grid("On the screen now", hunter.pictures.filter(\.onScreen))
                        grid(hunter.inMuseum ? "Captured textures" : "Also in the game", hunter.pictures.filter { !$0.onScreen })
                    }
                }
                .padding(16)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .disabled(hunter.isBusy && hunter.progress == nil)
            .background { GroundView() }
            .navigationTitle(hunter.inMuseum ? "Captured textures" : "Catch pictures")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Done", action: close).barButton().disabled(hunter.isBusy).accessibilityIdentifier("catch-close") } }
        }
        .task { if hunter.inMuseum { await hunter.loadGallery() } }
        .confirmationDialog("Remove the saved originals? Active replacements will stay in the game.", isPresented: $asksClear, titleVisibility: .visible) {
            Button("Clear gallery", role: .destructive) { hunter.clearGallery() }
        }
        .sheet(item: $chosen) { one in CaughtPicture(hunter: hunter, one: one) }
        .confirmationDialog("Mix up all pictures?", isPresented: $asksMix, titleVisibility: .visible) {
            Button("Mix them up") { Task { await hunter.mixAll() } }
        } message: { Text("Pictures of about the same shape and size change places. You can put all of them back here.") }
        .alert("That didn't work", isPresented: Binding(get: { hunter.problem != nil && chosen == nil }, set: { if !$0 { hunter.problem = nil } })) { Button("OK", role: .cancel) {} } message: { Text(hunter.problem ?? "") }
    }

    @ViewBuilder private func grid(_ title: String, _ all: [PictureHunter.Caught]) -> some View {
        if !all.isEmpty {
            VStack(alignment: .leading, spacing: 8) {
                Text(title).font(.old(17, .bold)).foregroundStyle(Gloss.groundInk)
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 76), spacing: 10)], spacing: 10) {
                    ForEach(all) { one in
                        Button { chosen = one } label: { CaughtThumb(one: one) }.buttonStyle(.plain)
                            .accessibilityLabel("Picture, \(one.width) by \(one.height)\(one.swapped ? ", yours" : "")")
                            .accessibilityIdentifier("caught")
                    }
                }
            }
        }
    }
}

private struct CaughtThumb: View {
    let one: PictureHunter.Caught
    var body: some View {
        ZStack {
            if let small = one.small { Image(decorative: small.image, scale: 1).resizable().interpolation(.none).scaledToFit().padding(5) }
        }
        .frame(maxWidth: .infinity).frame(height: 76)
        .background(Color(white: 0.56), in: .rect(cornerRadius: 8))
        .overlay(alignment: .topTrailing) { if one.swapped { Image(systemName: "checkmark.circle.fill").foregroundStyle(.white, Gloss.link).padding(3) } }
        .contentShape(.rect)
    }
}

/// One of them: what to put in its place.
private struct CaughtPicture: View {
    let hunter: PictureHunter
    let one: PictureHunter.Caught
    @Environment(\.dismiss) private var dismiss
    @State private var picked: PhotosPickerItem?
    @State private var photo: (whole: Still, cut: Still?)?
    @State private var cutsOut = true
    @State private var picksOther = false

    var body: some View {
        NavigationStack {
            List {
                GlossSection {
                    ZStack {
                        if let still = trial ?? one.small { Image(decorative: still.image, scale: 1).resizable().interpolation(.none).scaledToFit().padding(12) }
                    }
                    .frame(maxWidth: .infinity).frame(height: 200)
                    .background(Color(white: 0.56), in: .rect(cornerRadius: 10))
                }
                .listRowInsets(EdgeInsets()).listRowBackground(Color.clear)
                GlossSection {
                    if let photo {
                        if photo.cut != nil { Toggle("Cut it out", isOn: $cutsOut) }
                        Button("Use it", systemImage: "checkmark") { use() }.fontWeight(.semibold).accessibilityIdentifier("caught-use")
                        Button("Another one") { self.photo = nil; picked = nil }
                    } else {
                        PhotosPicker(selection: $picked, matching: .images) { Label("Put in a photo or drawing\u{2026}", systemImage: "photo.badge.plus") }
                        Button("Another picture of this game\u{2026}", systemImage: "square.grid.2x2") { picksOther = true }.accessibilityIdentifier("caught-other")
                        if one.swapped { Button("Back to the game's own", systemImage: "arrow.uturn.backward") { Task { await hunter.putBack([one]); dismiss() } }.accessibilityIdentifier("caught-back") }
                    }
                } footer: { Text("\(one.width) by \(one.height) dots. It gets the size of the game's own.") }
                .listRowBackground(Gloss.card)
                if picksOther {
                    GlossSection("Which one?") {
                        LazyVGrid(columns: [GridItem(.adaptive(minimum: 70), spacing: 8)], spacing: 8) {
                            ForEach(hunter.pictures.filter { $0.id != one.id }) { other in
                                Button { Task { await hunter.swap(one, with: other); leave() } } label: { CaughtThumb(one: other) }.buttonStyle(.plain)
                                    .accessibilityLabel("Picture, \(other.width) by \(other.height)")
                            }
                        }
                    }
                    .listRowBackground(Gloss.card)
                }
            }
            .glossList()
            .navigationTitle("Picture")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() }.barButton() } }
            .disabled(hunter.isBusy)
            .alert("That didn't work", isPresented: Binding(get: { hunter.problem != nil }, set: { if !$0 { hunter.problem = nil } })) { Button("OK", role: .cancel) {} } message: { Text(hunter.problem ?? "") }
        }
        .onChange(of: picked) { _, item in if let item { Task { await open(item) } } }
    }

    private var trial: Still? {
        guard let photo else { return nil }
        return Self.fitted(cutsOut ? photo.cut ?? photo.whole : photo.whole, one, fills: !(cutsOut && photo.cut != nil))
    }
    private func open(_ item: PhotosPickerItem) async {
        guard let data = try? await item.loadTransferable(type: Data.self), let whole = PhotoCutter.read(data) else { hunter.problem = "This picture can\u{2019}t be opened."; return }
        photo = (whole, await Task.detached(priority: .userInitiated) { PhotoCutter.cutOut(whole) }.value)
    }
    private func use() {
        guard let trial, let png = UIImage(cgImage: trial.image).pngData() else { return }
        Task { await hunter.swap(one, with: png); leave() }
    }
    /// Unless there is something to say first.
    private func leave() { if hunter.problem == nil { dismiss() } }
    /// In the shape of the game's own, so that nothing is stretched.
    private static func fitted(_ still: Still, _ one: PictureHunter.Caught, fills: Bool) -> Still? {
        let size = CGSize(width: one.width, height: one.height), own = CGSize(width: still.image.width, height: still.image.height)
        guard own.width > 0, own.height > 0, size.width > 0, size.height > 0 else { return nil }
        let across = size.width / own.width, down = size.height / own.height, scale = fills ? max(across, down) : min(across, down)
        let drawn = CGSize(width: own.width * scale, height: own.height * scale)
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = false
        return UIGraphicsImageRenderer(size: size, format: format).image { _ in
            UIImage(cgImage: still.image).draw(in: CGRect(x: (size.width - drawn.width) / 2, y: (size.height - drawn.height) / 2, width: drawn.width, height: drawn.height))
        }.cgImage.map(Still.init)
    }
}

enum MuseumClips {
    private static let lock = NSLock()
    static func folder(_ game: String) -> URL {
        PlayRuleStore().pictures(game).appendingPathComponent("museum-clips", isDirectory: true)
    }
    static func files(_ game: String) -> [URL] {
        let all = (try? FileManager.default.contentsOfDirectory(at: folder(game), includingPropertiesForKeys: [.fileSizeKey])) ?? []
        return all.filter { $0.pathExtension == "wav" }.sorted { $0.lastPathComponent < $1.lastPathComponent }
    }
    static func keep(_ clips: [Data], game: String) {
        lock.withLock {
            let root = folder(game)
            try? FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
            let previous = files(game)
            var count = previous.count
            var bytes = previous.reduce(0) { $0 + ((try? $1.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0) }
            for clip in clips where clip.count > 44 && count < 256 && clip.count <= (64 << 20) - bytes {
                let key = SHA256.hash(data: clip).map { String(format: "%02x", $0) }.joined()
                let file = root.appendingPathComponent(key + ".wav")
                guard !FileManager.default.fileExists(atPath: file.path) else { continue }
                do { try clip.write(to: file, options: .atomic); bytes += clip.count; count += 1 }
                catch { break }
            }
        }
    }
}
