import ImageIO
import PhotosUI
import SwiftUI
import UniformTypeIdentifiers

/// What lies behind the games: one of the app's own (Surfaces.swift), or a photo of the player's.
@MainActor
@Observable
final class WallpaperStore {
    static let shared = WallpaperStore()
    /// The setting's value for the player's own photo.
    nonisolated static let photo = "photo"
    nonisolated static let holoPhoto = "holo-photo"
    nonisolated static func isPhoto(_ name: String) -> Bool { name == photo || name == holoPhoto }
    nonisolated static func file(_ name: String) -> URL {
        name == holoPhoto ? photoFile.deletingLastPathComponent().appending(path: "HoloWallpaper.jpg") : photoFile
    }
    nonisolated private static let photoFile = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appending(path: "HydrogenVM/Wallpaper.jpg")
    /// Enough for the largest iPhone.
    nonisolated private static let longest = 2800

    /// Android 4's own wallpapers (AndroidArt), its first one first.
    nonisolated static let holo = ["chroma", "architecture", "bubblegum", "canyon", "escape", "fidelity", "flora", "kepler", "leaf", "noir", "outofthebox"].map { "holo-wall-" + $0 }
    nonisolated static let holoFirst = "holo-wall-chroma"

    private var pictures: [String: UIImage] = [:]

    func picture(_ name: String) -> UIImage? { pictures[name] }

    /// Rain and the night sky are drawn once in the background, which takes a moment on an old iPhone.
    func load(_ name: String) async {
        guard pictures[name] == nil else { return }
        let made: UIImage? = await Task.detached(priority: .userInitiated) {
            if Self.isPhoto(name) { return UIImage(contentsOfFile: Self.file(name).path(percentEncoded: false))?.preparingForDisplay() }
            if Self.holo.contains(name) { return Bundle.main.url(forResource: name, withExtension: "jpg").flatMap { UIImage(contentsOfFile: $0.path(percentEncoded: false)) }?.preparingForDisplay() }
            guard let wallpaper = Wallpaper(rawValue: name), wallpaper.surface == nil else { return nil }
            return SurfaceImage.picture(wallpaper.picture(width: 780, height: 1688), scale: 2)
        }.value
        if let made { pictures[name] = made }
    }

    /// Keeps a copy, no larger than a screen, without the place and the camera that a photo names.
    func use(_ photo: Data, holo: Bool = false) async -> Bool {
        let name = holo ? Self.holoPhoto : Self.photo
        let target = Self.file(name)
        let isKept = await Task.detached(priority: .userInitiated) { () -> Bool in
            let options = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true,
                           kCGImageSourceThumbnailMaxPixelSize: Self.longest] as [CFString: Any] as CFDictionary
            guard let source = CGImageSourceCreateWithData(photo as CFData, nil), let small = CGImageSourceCreateThumbnailAtIndex(source, 0, options),
                  let jpeg = UIImage(cgImage: small).jpegData(compressionQuality: 0.9) else { return false }
            do {
                try FileManager.default.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
                try jpeg.write(to: target, options: .atomic)
                return true
            } catch { return false }
        }.value
        if isKept { pictures[name] = nil; await load(name) }
        return isKept
    }
}

/// One wallpaper, as large as its place.
struct WallpaperView: View {
    let name: String
    private var store: WallpaperStore { .shared }

    var body: some View {
        // The picture takes the size of the screen, and not the screen that of the picture.
        Color(red: 0.16, green: 0.18, blue: 0.22)
            .overlay {
                if let picture = store.picture(name) {
                    Image(uiImage: picture).resizable().scaledToFill()
                } else if !WallpaperStore.isPhoto(name), !WallpaperStore.holo.contains(name), let surface = (Wallpaper(rawValue: name) ?? .linen).surface {
                    Image(uiImage: SurfaceImage.tile(surface)).resizable(resizingMode: .tile)
                }
            }
            .clipped()
            .accessibilityHidden(true)
            .task(id: name) { await store.load(name) }
    }
}

/// Settings, Wallpaper: each of them as a small phone.
struct WallpaperPage: View {
    @AppStorage private var name: String
    private let holo: Bool
    private var photoName: String { holo ? WallpaperStore.holoPhoto : WallpaperStore.photo }
    init(holo: Bool = false) {
        self.holo = holo
        _name = AppStorage(wrappedValue: holo ? WallpaperStore.holoFirst : Wallpaper.ocean.rawValue, holo ? "device.wallpaper.holo" : Wallpaper.key)
    }
    @State private var picked: PhotosPickerItem?
    @State private var isBusy = false
    @State private var hasFailed = false
    private var store: WallpaperStore { .shared }

    static func title(_ name: String) -> String {
        if WallpaperStore.holo.contains(name) { return name.hasSuffix("outofthebox") ? "Out of the box" : String(name.dropFirst("holo-wall-".count)).capitalized }
        return WallpaperStore.isPhoto(name) ? "Your photo" : name == "sky" ? "Blue lights" : (Wallpaper(rawValue: name) ?? .linen).title
    }

    var body: some View {
        ScrollView {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 96), spacing: 14)], spacing: 18) {
                if holo { ForEach(WallpaperStore.holo, id: \.self) { one in choice(one) }; choice("sky") }
                ForEach(Wallpaper.allCases) { one in choice(one.rawValue) }
                if store.picture(photoName) != nil { choice(photoName) }
            }
            .padding(.horizontal, 18).padding(.top, 20)
            let words = isBusy ? "One moment…" : "Choose a photo"   // the picker's label is made off the main thread
            Group {
                let picker = PhotosPicker(selection: $picked, matching: .images) { Label(words, systemImage: "photo") }
                if holo { picker.buttonStyle(HoloPress()).foregroundStyle(.white).background(Holo.bar) }
                else { picker.buttonStyle(GlossButtonStyle(kind: .blue)) }
            }.disabled(isBusy)
            .padding(.horizontal, 16).padding(.top, 24)
            .accessibilityIdentifier("wallpaper-choose")
            GlossFootnote((holo ? "The first eleven are Android 4's own; the app draws the others itself. " : "The app draws these wallpapers itself. ") + "A photo of yours is copied into the app, and it stays on this iPhone.").padding(.bottom, 24)
        }
        .background { if holo { Holo.ground.ignoresSafeArea() } else { GroundView() } }
        .toolbar(holo ? .hidden : .automatic, for: .tabBar)
        .navigationTitle("Wallpaper")
        .navigationBarTitleDisplayMode(.inline)
        .task { await store.load(photoName) }
        .onChange(of: picked) { _, item in
            guard let item else { return }
            Task {
                isBusy = true
                let data = try? await item.loadTransferable(type: Data.self)
                if let data, await store.use(data, holo: holo) { name = photoName } else { hasFailed = true }
                (isBusy, picked) = (false, nil)
            }
        }
        .alert("That photo can't be used", isPresented: $hasFailed) {
            Button("OK", role: .cancel) {}
        } message: { Text("Try another one. A photo that is only in iCloud needs the internet.") }
    }

    private func choice(_ one: String) -> some View {
        let isChosen = one == name
        return Button { name = one } label: {
            VStack(spacing: 8) {
                Group { if one == "sky" { HoloSky() } else { WallpaperView(name: one) } }
                    .frame(height: 150)
                    .clipShape(.rect(cornerRadius: 8, style: .continuous))
                    .overlay {
                        RoundedRectangle(cornerRadius: 8, style: .continuous)
                            .strokeBorder(isChosen ? Gloss.link : Gloss.cardEdge, lineWidth: isChosen ? 4 : 1)
                    }
                    .overlay(alignment: .bottomTrailing) {
                        if isChosen {
                            Image(systemName: "checkmark.circle.fill").font(.system(size: 22, weight: .bold))
                                .foregroundStyle(.white, Gloss.link).padding(8)
                        }
                    }
                    .shadow(color: .black.opacity(0.3), radius: 2, y: 1)
                Text(Self.title(one)).font(holo ? Holo.detail : .old(14, .bold)).foregroundStyle(holo ? Color.white : Gloss.groundInk)
                    .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
            }
            .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .accessibilityLabel(Self.title(one))
        .accessibilityAddTraits(isChosen ? .isSelected : [])
        .accessibilityIdentifier("wallpaper-\(one)")
    }
}
