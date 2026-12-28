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
    nonisolated private static let photoFile = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appending(path: "HydrogenVM/Wallpaper.jpg")
    /// Enough for the largest iPhone.
    nonisolated private static let longest = 2800

    private var pictures: [String: UIImage] = [:]

    func picture(_ name: String) -> UIImage? { pictures[name] }

    /// Rain and the night sky are drawn once in the background, which takes a moment on an old iPhone.
    func load(_ name: String) async {
        guard pictures[name] == nil else { return }
        let made: UIImage? = await Task.detached(priority: .userInitiated) {
            if name == Self.photo { return UIImage(contentsOfFile: Self.photoFile.path(percentEncoded: false))?.preparingForDisplay() }
            guard let wallpaper = Wallpaper(rawValue: name), wallpaper.surface == nil else { return nil }
            return SurfaceImage.picture(wallpaper.picture(width: 780, height: 1688), scale: 2)
        }.value
        if let made { pictures[name] = made }
    }

    /// Keeps a copy, no larger than a screen, without the place and the camera that a photo names.
    func use(_ photo: Data) async -> Bool {
        let isKept = await Task.detached(priority: .userInitiated) { () -> Bool in
            let options = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true,
                           kCGImageSourceThumbnailMaxPixelSize: Self.longest] as [CFString: Any] as CFDictionary
            guard let source = CGImageSourceCreateWithData(photo as CFData, nil), let small = CGImageSourceCreateThumbnailAtIndex(source, 0, options),
                  let jpeg = UIImage(cgImage: small).jpegData(compressionQuality: 0.9) else { return false }
            do {
                try FileManager.default.createDirectory(at: Self.photoFile.deletingLastPathComponent(), withIntermediateDirectories: true)
                try jpeg.write(to: Self.photoFile, options: .atomic)
                return true
            } catch { return false }
        }.value
        if isKept { pictures[Self.photo] = nil; await load(Self.photo) }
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
                } else if name != WallpaperStore.photo, let surface = (Wallpaper(rawValue: name) ?? .linen).surface {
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
    @AppStorage(Wallpaper.key) private var name = Wallpaper.ocean.rawValue
    @State private var picked: PhotosPickerItem?
    @State private var isBusy = false
    @State private var hasFailed = false
    private var store: WallpaperStore { .shared }

    static func title(_ name: String) -> String { name == WallpaperStore.photo ? "Your photo" : (Wallpaper(rawValue: name) ?? .linen).title }

    var body: some View {
        ScrollView {
            LazyVGrid(columns: [GridItem(.adaptive(minimum: 96), spacing: 14)], spacing: 18) {
                ForEach(Wallpaper.allCases) { one in choice(one.rawValue) }
                if store.picture(WallpaperStore.photo) != nil { choice(WallpaperStore.photo) }
            }
            .padding(.horizontal, 18).padding(.top, 20)
            let words = isBusy ? "One moment…" : "Choose a photo"   // the picker's label is made off the main thread
            PhotosPicker(selection: $picked, matching: .images) { Label(words, systemImage: "photo") }
            .buttonStyle(GlossButtonStyle(kind: .blue)).disabled(isBusy)
            .padding(.horizontal, 16).padding(.top, 24)
            .accessibilityIdentifier("wallpaper-choose")
            GlossFootnote("The app draws these wallpapers itself. A photo of yours is copied into the app, and it stays on this iPhone.").padding(.bottom, 24)
        }
        .background { GroundView() }
        .navigationTitle("Wallpaper")
        .navigationBarTitleDisplayMode(.inline)
        .task { await store.load(WallpaperStore.photo) }
        .onChange(of: picked) { _, item in
            guard let item else { return }
            Task {
                isBusy = true
                let data = try? await item.loadTransferable(type: Data.self)
                if let data, await store.use(data) { name = WallpaperStore.photo } else { hasFailed = true }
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
                WallpaperView(name: one)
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
                Text(Self.title(one)).font(.old(14, .bold)).foregroundStyle(Gloss.groundInk)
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
