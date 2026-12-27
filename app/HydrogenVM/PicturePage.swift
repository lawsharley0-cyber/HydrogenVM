import CoreImage
import ImageIO
import PhotosUI
import SwiftUI
import UniformTypeIdentifiers
import Vision

/// One picture of the museum: look at it, share it, or put a photo or a drawing in its place.
struct PicturePage: View {
    let exhibit: Exhibit
    let model: MuseumModel
    @Environment(\.dismiss) private var dismiss
    @State private var now: Still?
    /// Whether its file can be written again. nil: not known yet.
    @State private var canChange: Bool?
    @State private var picked: PhotosPickerItem?
    @State private var photo: Photo?
    @State private var trial: Still?
    @State private var cutsOut = true
    @State private var fills = false
    @State private var isBusy = false
    @State private var problem: String?

    /// What the player picked, whole and cut out.
    private struct Photo: Equatable { let whole: Still; let cut: Still? }
    private struct Wanted: Equatable { let photo: Photo?; let cutsOut, fills: Bool; let version: Int }
    private var chosen: Still? { photo.map { cutsOut ? $0.cut ?? $0.whole : $0.whole } }

    var body: some View {
        NavigationStack {
            List {
                GlossSection { BigPicture(still: photo == nil ? now : trial) }
                    .listRowInsets(EdgeInsets()).listRowBackground(Color.clear)
                if let photo { choices(photo) } else { actions; about }
            }
            .glossList()
            .navigationTitle(exhibit.title)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { buttons }
            .overlay { if isBusy { ProgressView().controlSize(.large).padding(24).background(.regularMaterial, in: .rect(cornerRadius: 16)) } }
            .disabled(isBusy)
        }
        .interactiveDismissDisabled(isBusy)
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(problem ?? "") }
        .task(id: Wanted(photo: photo, cutsOut: cutsOut, fills: fills, version: model.version)) { await draw() }
        .task { canChange = exhibit.canChange ? await model.pictures.canChange(model.original(exhibit), exhibit.places.first { !$0.isFixed } ?? exhibit.best) : false }
        .onChange(of: picked) { _, item in if let item { Task { await open(item) } } }
    }

    @ToolbarContentBuilder private var buttons: some ToolbarContent {
        ToolbarItem(placement: .cancellationAction) {
            Button(photo == nil ? "Done" : "Cancel") { if photo == nil { dismiss() } else { photo = nil; picked = nil } }.barButton()
        }
        if photo != nil {
            ToolbarItem(placement: .confirmationAction) {
                Button("Use it") { Task { await use() } }.barButton(.done).disabled(trial == nil).accessibilityIdentifier("picture-use")
            }
        }
    }

    // MARK: Sections

    private var actions: some View {
        GlossSection {
            if canChange != false {
                PhotosPicker(selection: $picked, matching: .images) { Label("Put in a photo or drawing…", systemImage: "photo.badge.plus") }
                    .accessibilityIdentifier("picture-choose")
            }
            if model.isMine(exhibit) {
                Button("Back to the game's own", systemImage: "arrow.uturn.backward") { Task { await undo() } }
                    .accessibilityIdentifier("picture-undo")
            }
            if let now {
                ShareLink(item: SharedPicture(name: exhibit.title, still: now), preview: SharePreview(exhibit.title, image: Image(decorative: now.image, scale: 1))) {
                    Label("Share this picture", systemImage: "square.and.arrow.up")
                }
            }
        } footer: {
            if canChange == false {
                Text("This picture is packed in a way that can't be written again, so it can only be looked at.")
            } else if model.isMine(exhibit) {
                Text("You see yours the next time the game starts.")
            }
        }
        .listRowBackground(Gloss.card)
    }

    private func choices(_ photo: Photo) -> some View {
        GlossSection {
            if photo.cut != nil {
                Toggle("Cut it out of the background", isOn: $cutsOut).accessibilityIdentifier("picture-cut")
            }
            Picker("Size", selection: $fills) {
                Text("All of it").tag(false)
                Text("Fill the space").tag(true)
            }
            .accessibilityIdentifier("picture-size")
        } footer: {
            Text((photo.cut == nil ? "Nothing in it stands out clearly enough to be cut out. " : "")
                 + "The game draws your picture just as large as its own, so it takes on that shape.")
        }
        .listRowBackground(Gloss.card)
    }

    private var about: some View {
        GlossSection("About") {
            if let width = exhibit.width ?? now?.image.width, let height = exhibit.height ?? now?.image.height {
                LabeledContent("Size", value: "\(width) × \(height) pixels")
            }
            LabeledContent(exhibit.best.part != nil ? "Inside the file" : exhibit.kind == .figure ? "On the sheet" : "File", value: (exhibit.best.path as NSString).lastPathComponent)
            if exhibit.places.count > 1 {
                LabeledContent("In the game", value: "\(exhibit.places.count) times").accessibilityHint("Once for each screen size or language. All are changed together.")
            }
        }
        .listRowBackground(Gloss.card)
    }

    // MARK: Work

    private func draw() async {
        let file = model.file(exhibit)
        if let chosen {
            let new = await model.pictures.trial(chosen, on: file, exhibit.best, fill: fills)
            if !Task.isCancelled { trial = new }
        } else {
            let new = await model.pictures.picture(file, exhibit.best, longest: 1024)
            if !Task.isCancelled { now = new; trial = nil }
        }
    }

    private func open(_ item: PhotosPickerItem) async {
        isBusy = true
        defer { isBusy = false }
        guard let data = try? await item.loadTransferable(type: Data.self) else { problem = "This photo can't be loaded."; picked = nil; return }
        let new = await Task.detached(priority: .userInitiated) { () -> Photo? in
            guard let whole = PhotoCutter.read(data) else { return nil }
            return Photo(whole: whole, cut: PhotoCutter.cutOut(whole))
        }.value
        guard let new else { problem = "This photo can't be read."; picked = nil; return }
        // A photo takes the place of a background as a whole; a figure is one thing without a background.
        cutsOut = exhibit.kind == .figure
        fills = exhibit.kind == .picture
        photo = new
    }

    private func use() async {
        guard let chosen else { return }
        isBusy = true
        defer { isBusy = false }
        if let failure = await model.put(chosen, on: exhibit, fill: fills) { problem = failure; return }
        photo = nil
        picked = nil
    }

    private func undo() async {
        isBusy = true
        defer { isBusy = false }
        problem = await model.undo(exhibit)
    }
}

/// On squares, so that one sees where it is clear.
private struct BigPicture: View {
    let still: Still?

    var body: some View {
        ZStack {
            Canvas { space, size in
                let side = 12.0
                space.fill(Path(CGRect(origin: .zero, size: size)), with: .color(Color(white: 0.62)))
                for row in 0...Int(size.height / side) {
                    for column in 0...Int(size.width / side) where (row + column).isMultiple(of: 2) {
                        space.fill(Path(CGRect(x: Double(column) * side, y: Double(row) * side, width: side, height: side)), with: .color(Color(white: 0.55)))
                    }
                }
            }
            if let still {
                // Its pixels stay square when a small one is shown large.
                Image(decorative: still.image, scale: 1).resizable()
                    .interpolation(max(still.image.width, still.image.height) < 200 ? .none : .high)
                    .scaledToFit()
                    .frame(maxWidth: CGFloat(still.image.width) * 5, maxHeight: CGFloat(still.image.height) * 5)
                    .padding(16)
            } else {
                ProgressView()
            }
        }
        .frame(height: 280)
        .clipShape(.rect(cornerRadius: 12, style: .continuous))
        .accessibilityElement()
        .accessibilityLabel("The picture")
        .accessibilityIdentifier("picture-now")
    }
}

/// A picture of the museum as a .png file.
struct SharedPicture: Transferable {
    let name: String
    let still: Still

    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(exportedContentType: .png) { (picture: SharedPicture) in
            guard let png = UIImage(cgImage: picture.still.image).pngData() else { throw CocoaError(.fileWriteUnknown) }
            let file = FileManager.default.temporaryDirectory.appendingPathComponent(BackupCopies.fileName(picture.name) + ".png")
            try png.write(to: file)
            return SentTransferredFile(file)
        }
    }
}

enum PhotoCutter {
    /// The photo, upright and no larger than a game's picture needs it.
    static func read(_ data: Data) -> Still? {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        let how: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true,
                                    kCGImageSourceThumbnailMaxPixelSize: 2048]
        return CGImageSourceCreateThumbnailAtIndex(source, 0, how as CFDictionary).map(Still.init)
    }

    /// The person, pet or thing in it without what is around it, as Photos does it. nil: nothing stands out.
    static func cutOut(_ photo: Still) -> Still? {
        let request = VNGenerateForegroundInstanceMaskRequest()
        let handler = VNImageRequestHandler(cgImage: photo.image)
        guard (try? handler.perform([request])) != nil, let found = request.results?.first, !found.allInstances.isEmpty,
              let buffer = try? found.generateMaskedImage(ofInstances: found.allInstances, from: handler, croppedToInstancesExtent: true) else { return nil }
        let image = CIImage(cvPixelBuffer: buffer)
        return CIContext().createCGImage(image, from: image.extent).map(Still.init)
    }
}
