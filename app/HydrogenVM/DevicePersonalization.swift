import AVFoundation
import ImageIO
import PhotosUI
import SwiftUI
import UniformTypeIdentifiers

enum ThemePart: Identifiable, Hashable, Sendable {
    case icon(DeskApp), effect(DeviceCue)
    var id: String {
        switch self {
        case .icon(let app): "icon-" + app.id
        case .effect(let cue): "audio-" + cue.id
        }
    }
    var audio: Bool { if case .effect = self { true } else { false } }
    var limit: Int { audio ? 2 << 20 : 24 << 20 }
    var duration: Double {
        switch self {
        case .effect(.typing), .effect(.button): 1
        case .effect(.ringtone): 15
        default: 5
        }
    }
    var hint: String {
        audio ? "Choose a playable clip up to \(Int(duration)) s and 2 MB." :
            "Choose an image up to 24 MB. Transparent PNGs keep their shape."
    }

    // Only write files after decoding. A failed replacement keeps the previous choice.
    func prepare(_ raw: Data) throws -> Data {
        guard !raw.isEmpty, raw.count <= limit else { throw CocoaError(.fileReadCorruptFile) }
        if audio {
            let player = try AVAudioPlayer(data: raw)
            guard player.duration > 0, player.duration <= duration, player.prepareToPlay() else {
                throw CocoaError(.fileReadCorruptFile)
            }
            return raw
        }
        let options = [kCGImageSourceCreateThumbnailFromImageAlways: true,
                       kCGImageSourceCreateThumbnailWithTransform: true,
                       kCGImageSourceThumbnailMaxPixelSize: 256] as [CFString: Any] as CFDictionary
        guard let source = CGImageSourceCreateWithData(raw as CFData, nil),
              let image = CGImageSourceCreateThumbnailAtIndex(source, 0, options),
              let data = UIImage(cgImage: image).pngData() else { throw CocoaError(.fileReadCorruptFile) }
        return data
    }
}

extension DeviceEra {
    var files: ThemeFiles {
        ThemeFiles(root: URL.applicationSupportDirectory.appending(path: "HydrogenVM/Appearance"), era: self)
    }
}

/// Loaded once on theme change. Desk icons and all their duplicates share one image.
@MainActor @Observable
final class ThemeChoices {
    private(set) var icons: [DeskApp: UIImage] = [:]
    private(set) var custom: Set<ThemePart> = []
    private var loaded: DeviceEra?

    func load(_ era: DeviceEra) {
        guard loaded != era else { return }
        loaded = era
        icons.removeAll()
        custom.removeAll()
        for app in DeskApp.allCases {
            let part = ThemePart.icon(app)
            if let image = UIImage(contentsOfFile: era.files.location(for: part.id).path) {
                icons[app] = image
                custom.insert(part)
            }
        }
        for cue in DeviceCue.allCases {
            let part = ThemePart.effect(cue)
            if FileManager.default.fileExists(atPath: era.files.location(for: part.id).path) { custom.insert(part) }
        }
    }

    func update(_ part: ThemePart, data: Data?, era: DeviceEra) throws {
        if let data { try era.files.put(data, for: part.id) }
        else { try era.files.reset(part.id) }
        guard loaded == era else { return }
        if data != nil { custom.insert(part) } else { custom.remove(part) }
        if case .icon(let app) = part { icons[app] = data.flatMap { UIImage(data: $0) } }
    }
}

struct BuiltInIcons: View {
    @Environment(DeviceDesk.self) private var desk
    var body: some View {
        List {
            GlossSection {
                ForEach(DeskApp.allCases) { app in
                    HStack {
                        DeskIcon(app: app).frame(width: 92).padding(.vertical, 6)
                            .background(.black.opacity(0.55), in: RoundedRectangle(cornerRadius: desk.era.radius))
                        Spacer()
                        ThemePicker(part: .icon(app), title: app.title(desk.era))
                    }
                }
            } header: { Text("Application icons") } footer: {
                Text("Choose images you own or can reuse. Changes apply only inside Hydrogen and only to this theme. Use transparent PNGs for freeform icons.")
            }
        }.glossList().navigationTitle("App icons").navigationBarTitleDisplayMode(.inline)
    }
}

struct ThemePicker: View {
    let part: ThemePart
    let title: String
    @Environment(DeviceDesk.self) private var desk
    @State private var files = false
    @State private var photos = false
    @State private var picked: PhotosPickerItem?
    @State private var busy = false
    @State private var failed = false

    var body: some View {
        let custom = desk.choices.custom.contains(part)
        Menu {
            if !part.audio { Button("Photos") { photos = true } }
            Button("Choose from Files") { files = true }
            if custom {
                Button("Restore default", role: .destructive) {
                    do { try desk.replace(part, with: nil, for: desk.era) }
                    catch { failed = true }
                }
            }
        } label: {
            if busy { ProgressView() }
            else if part.audio {
                Image(systemName: custom ? "waveform.circle.fill" : "folder").frame(width: 44, height: 44)
            } else {
                Text(custom ? "Change" : "Choose").frame(minHeight: 44)
            }
        }
        .buttonStyle(.borderless).disabled(busy)
        .accessibilityLabel("Customize " + title)
        .accessibilityValue(custom ? "Custom" : "Default")
        .fileImporter(isPresented: $files, allowedContentTypes: part.audio ? [.audio] : [.image]) { result in
            guard let url = try? result.get() else { failed = true; return }
            let limit = part.limit
            install {
                try await Task.detached {
                    let scoped = url.startAccessingSecurityScopedResource()
                    defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                    return try ThemeFiles.read(url, limit: limit)
                }.value
            }
        }
        .photosPicker(isPresented: $photos, selection: $picked, matching: .images)
        .onChange(of: picked) { _, item in
            guard let item else { return }
            picked = nil
            install { try await item.loadTransferable(type: Data.self) ?? Data() }
        }
        .alert("Couldn’t update " + title, isPresented: $failed) {
            Button("OK", role: .cancel) {}
        } message: { Text(part.hint) }
    }

    private func install(_ read: @escaping @MainActor () async throws -> Data) {
        let era = desk.era
        let target = part
        busy = true
        Task { @MainActor in
            defer { busy = false }
            do {
                let input = try await read()
                let data = try await Task.detached { try target.prepare(input) }.value
                try desk.replace(target, with: data, for: era)
            } catch { failed = true }
        }
    }
}
