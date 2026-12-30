import Photos
import SwiftUI

/// Photo mode: the game waits, and its picture becomes a photo. A look, a part of it, a white border with a few words on
/// it; then to Photos, or to a friend. The choices are in PhotoFrame.swift.
struct PhotoPage: View {
    let app: InstalledApp
    /// The game as it drew itself.
    let game: Still
    let close: () -> Void
    @State private var look: PictureLook
    /// With a look on it, as large as the display shows it.
    @State private var picture: Still?
    @State private var work = PhotoWork()
    @State private var frame = PhotoFrame(CGSize(width: 1, height: 1))
    @State private var paper = PhotoPaper.none
    @State private var words: String
    @State private var draft = ""
    @State private var isWriting = false
    @State private var dragged: PhotoFrame?
    @State private var pinched: CGFloat?
    @State private var isPacking = false
    @State private var sent: OutgoingFile?
    @State private var guides = false
    @State private var controlsHidden = false
    @State private var problem: String?

    init(app: InstalledApp, game: Still, close: @escaping () -> Void) {
        self.app = app
        self.game = game
        self.close = close
        _look = State(initialValue: PlaySettings.choice(app.info.bundleIdentifier).look)
        _words = State(initialValue: app.title)
    }

    var body: some View {
        GeometryReader { page in
            let isWide = page.size.width > page.size.height
            let parts = isWide ? AnyLayout(HStackLayout(spacing: 0)) : AnyLayout(VStackLayout(spacing: 0))
            VStack(spacing: 0) {
                if !controlsHidden { bar }
                parts {
                    preview.frame(maxWidth: .infinity, maxHeight: .infinity)
                    if !controlsHidden {
                        ScrollView { choices.padding(16) }
                            .scrollBounceBehavior(.basedOnSize)
                            .frame(maxWidth: isWide ? min(360, page.size.width * 0.45) : .infinity, maxHeight: isWide ? .infinity : 300)
                            .nightGround()
                    }
                }
            }
        }
        .overlay(alignment: .topTrailing) {
            if controlsHidden {
                Button("Show controls") { controlsHidden = false }
                    .padding(8).background(.black.opacity(0.6), in: Capsule()).padding()
            }
        }
        .background(Color.black.ignoresSafeArea())
        .foregroundStyle(.white)
        .task(id: look) { await draw() }
        .onChange(of: What(look: look, frame: frame, paper: paper, words: words)) { work.changed() }
        .alert("Write on it", isPresented: $isWriting) {
            TextField("A few words", text: $draft)
            Button("OK") { words = draft }
            Button("Cancel", role: .cancel) {}
        }
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(problem ?? "") }
        .shareSheet($sent)
        .accessibilityAddTraits(.isModal)
    }

    private struct What: Equatable { let look: PictureLook, frame: PhotoFrame, paper: PhotoPaper, words: String }
    private var isReady: Bool { work.isReady(for: look.rawValue) }

    // MARK: Parts

    private var bar: some View {
        GlassBar(title: "Photo mode") {
            Button("Back to the game", systemImage: "xmark", action: close).labelStyle(.iconOnly).barButton()
                .accessibilityIdentifier("photo-close")
        } trailing: {
            Button("Share", systemImage: "square.and.arrow.up") { Task { await share() } }.labelStyle(.iconOnly).barButton()
                .disabled(!isReady || isPacking)
                .accessibilityIdentifier("photo-share")
            Button { Task { await save() } } label: {
                switch work.saving {
                case .no: Text("Save")
                case .going: ProgressView().controlSize(.small)
                case .done: Label("Saved", systemImage: "checkmark")
                }
            }
            .barButton(.done)
            .disabled(!isReady || work.saving != .no)
            .accessibilityIdentifier("photo-save")
        }
    }

    private var preview: some View {
        GeometryReader { space in
            if let cut {
                let whole = paper.layout(CGSize(width: cut.width, height: cut.height)).paper
                let width = min(space.size.width, space.size.height * whole.width / whole.height)
                PhotoPrint(picture: cut, paper: paper, words: words, icon: icon, width: width)
                    .overlay {
                        if guides {
                            Canvas { context, size in
                                var path = Path()
                                for i in 1...2 {
                                    let x = size.width * CGFloat(i) / 3
                                    let y = size.height * CGFloat(i) / 3
                                    path.move(to: CGPoint(x: x, y: 0))
                                    path.addLine(to: CGPoint(x: x, y: size.height))
                                    path.move(to: CGPoint(x: 0, y: y))
                                    path.addLine(to: CGPoint(x: size.width, y: y))
                                }
                                context.stroke(path, with: .color(.white.opacity(0.75)), lineWidth: 1)
                            }.allowsHitTesting(false)
                        }
                    }
                    .contentShape(.rect)
                    .gesture(DragGesture(minimumDistance: 3)
                        .onChanged { drag in
                            let start = dragged ?? frame
                            dragged = start
                            frame.drag(from: start, by: drag.translation, shown: width * CGFloat(cut.width) / whole.width)
                        }
                        .onEnded { _ in dragged = nil })
                    .simultaneousGesture(MagnifyGesture()
                        .onChanged { pinch in
                            let start = pinched ?? frame.zoom
                            pinched = start
                            frame.zoom(to: start * pinch.magnification)
                        }
                        .onEnded { _ in pinched = nil })
                    .onTapGesture(count: 2) { frame.zoom(to: frame.isZoomed ? 1 : 2) }
                    .position(x: space.size.width / 2, y: space.size.height / 2)
                    .accessibilityElement(children: .ignore)
                    .accessibilityLabel("Your photo")
                    .accessibilityValue("\(cut.width) by \(cut.height) pixels")
                    .accessibilityIdentifier("photo-preview")
            } else {
                ProgressView().tint(.white).frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .padding(16)
        .clipped()
    }

    private var choices: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                Toggle("Composition grid", isOn: $guides)
                Button("Hide controls") { controlsHidden = true }.glassChip(isOn: false)
            }
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    ForEach(PictureLook.allCases.filter { !$0.helpsToSee || $0 == look }) { one in
                        Button(one.title) { look = one }
                            .glassChip(isOn: one == look)
                            .accessibilityAddTraits(one == look ? .isSelected : [])
                            .accessibilityIdentifier("photo-look-\(one.rawValue.isEmpty ? "none" : one.rawValue)")
                    }
                }
            }
            Picker("Shape", selection: $frame.shape) { ForEach(PhotoShape.allCases) { Text($0.title).tag($0) } }
                .pickerStyle(.segmented)
                .accessibilityIdentifier("photo-shape")
            Picker("Paper", selection: $paper) { ForEach(PhotoPaper.allCases) { Text($0.title).tag($0) } }
                .pickerStyle(.segmented)
                .accessibilityIdentifier("photo-paper")
            HStack(spacing: 10) {
                Image(systemName: "minus.magnifyingglass").accessibilityHidden(true)
                Slider(value: Binding { frame.zoom } set: { frame.zoom(to: $0) }, in: 1...PhotoFrame.closest) { Text("How near") }
                    .accessibilityIdentifier("photo-zoom")
                Image(systemName: "plus.magnifyingglass").accessibilityHidden(true)
            }
            if paper != .none {
                Button { draft = words; isWriting = true } label: {
                    Label(words.isEmpty ? "Write on it…" : words, systemImage: "pencil").lineLimit(1).frame(maxWidth: .infinity, alignment: .leading)
                }
                .glassButton(height: 40)
                .accessibilityLabel("Write on it")
                .accessibilityValue(words)
                .accessibilityIdentifier("photo-words")
            }
            Text("Pinch and drag the picture to choose a part of it.").font(.old(14)).foregroundStyle(.white.opacity(0.6))
        }
    }

    // MARK: Work

    private var icon: UIImage? { app.info.iconPath.flatMap { AppIcon.cached($0) ?? AppIcon.load($0) } }

    private var cut: CGImage? {
        guard let image = picture?.image, frame.size == CGSize(width: image.width, height: image.height) else { return nil }
        return image.cropping(to: frame.rect)
    }

    private func draw() async {
        let game = game, look = look.rawValue, sharp = PlaySettings.choice(app.info.bundleIdentifier).sharp2D
        let display = Int(min(UIScreen.main.nativeBounds.width, UIScreen.main.nativeBounds.height))
        let made = await Task.detached(priority: .userInitiated) {
            HVMEngine.finishedPicture(game.image, look: look, sharp: sharp, forDisplay: display).map(Still.init)
        }.value ?? game
        guard !Task.isCancelled else { return }
        let size = CGSize(width: made.image.width, height: made.image.height)
        if frame.size != size {
            let shape = frame.shape
            frame = PhotoFrame(size)
            frame.shape = shape
        }
        picture = made
        work.drawn = look
    }

    /// The photo as a file. Small ones are printed larger, as other apps would blur them.
    private func file() async throws -> OutgoingFile {
        guard let cut else { throw CocoaError(.fileNoSuchFile) }
        let whole = paper.layout(CGSize(width: cut.width, height: cut.height)).paper, long = max(whole.width, whole.height)
        let print = PhotoPrint(picture: cut, paper: paper, words: words, icon: icon, width: (whole.width * min(max(long, 1600), 4096) / long).rounded())
        let printer = ImageRenderer(content: print)
        printer.scale = 1
        printer.isOpaque = true
        guard let photo = printer.cgImage.map(Still.init) else { throw CocoaError(.fileWriteUnknown) }
        let name = BackupCopies.fileName(words.isEmpty ? app.title : words)
        return try await Task.detached(priority: .userInitiated) {
            guard let png = UIImage(cgImage: photo.image).pngData() else { throw CocoaError(.fileWriteUnknown) }
            return try OutgoingFile(png, named: name + ".png")
        }.value
    }

    private func save() async {
        let this = work.save()
        do {
            let file = try await file()
            defer { withExtendedLifetime(file) {} }   // Photos reads it until then
            try await PhotosApp.add(file.url, as: .photo)
            work.ended(this, well: true)
        } catch {
            problem = error.localizedDescription
            work.ended(this, well: false)
        }
    }

    private func share() async {
        guard !isPacking else { return }
        isPacking = true
        defer { isPacking = false }
        do { sent = try await file() } catch { problem = error.localizedDescription }
    }
}

/// The photo as it is printed, on the screen and in the file.
private struct PhotoPrint: View {
    let picture: CGImage
    let paper: PhotoPaper
    let words: String
    let icon: UIImage?
    /// Of all of it.
    let width: CGFloat

    private static let ink = Color(red: 0.16, green: 0.18, blue: 0.24)
    private static let sheet = Color(red: 0.985, green: 0.975, blue: 0.95)
    /// Eight on each of the stamp's four edges.
    private static func tooth(_ n: Int, _ side: CGFloat) -> CGPoint {
        let at = (CGFloat(n % 8) + 0.5) * side / 8
        switch n / 8 {
        case 0: return CGPoint(x: 0, y: at)
        case 1: return CGPoint(x: side, y: at)
        case 2: return CGPoint(x: at, y: 0)
        default: return CGPoint(x: at, y: side)
        }
    }

    var body: some View {
        let plan = paper.layout(CGSize(width: picture.width, height: picture.height)), k = width / plan.paper.width
        let part = CGRect(x: plan.picture.minX * k, y: plan.picture.minY * k, width: plan.picture.width * k, height: plan.picture.height * k)
        let height = plan.paper.height * k, below = height - part.maxY
        ZStack(alignment: .topLeading) {
            if paper != .none { Self.sheet }
            Image(decorative: picture, scale: 1).resizable().interpolation(.high)
                .frame(width: part.width, height: part.height)
                .offset(x: part.minX, y: part.minY)
            Group {
                switch paper {
                case .none: EmptyView()
                case .instant: instant(below)
                case .postcard: postcard(below)
                }
            }
            .foregroundStyle(Self.ink)
            .frame(width: part.width, height: below)
            .offset(x: part.minX, y: part.maxY)
        }
        .frame(width: width, height: height)
    }

    private var date: String { Date().formatted(date: .long, time: .omitted) }

    private func instant(_ height: CGFloat) -> some View {
        VStack(spacing: 0) {
            Text(words).font(.custom("Noteworthy-Bold", fixedSize: height * 0.36)).lineLimit(1).minimumScaleFactor(0.4)
            Text(date).font(.custom("Noteworthy-Light", fixedSize: height * 0.17)).lineLimit(1).minimumScaleFactor(0.5).opacity(0.7)
        }
    }

    private func postcard(_ height: CGFloat) -> some View {
        HStack(spacing: height * 0.12) {
            VStack(alignment: .leading, spacing: 0) {
                Text(words).font(.custom("SnellRoundhand-Bold", fixedSize: height * 0.36)).lineLimit(1).minimumScaleFactor(0.4)
                Text(date).font(.custom("AmericanTypewriter", fixedSize: height * 0.12)).lineLimit(1).minimumScaleFactor(0.5).opacity(0.7)
            }
            Spacer(minLength: 0)
            stamp(height * 0.66)
        }
    }

    /// The game's icon as a stamp, with a postmark across its edge.
    private func stamp(_ side: CGFloat) -> some View {
        Group {
            if let icon { Image(uiImage: icon).resizable().scaledToFit() } else { Image(systemName: "gamecontroller.fill").resizable().scaledToFit().padding(side * 0.15) }
        }
        .frame(width: side * 0.76, height: side * 0.76)
        .frame(width: side, height: side)
        .background(.white)
        .overlay {
            // The teeth: bites of the paper's color around the edge.
            ForEach(0..<32, id: \.self) { n in
                Circle().fill(Self.sheet).frame(width: side * 0.07, height: side * 0.07).position(Self.tooth(n, side))
            }
        }
        .clipped()
        .shadow(color: .black.opacity(0.18), radius: side * 0.02, y: side * 0.01)
        .overlay(alignment: .leading) {
            ZStack {
                Circle().stroke(lineWidth: side * 0.022)
                Circle().stroke(lineWidth: side * 0.012).padding(side * 0.09)
                Text("HydrogenVM").font(.custom("AmericanTypewriter-Bold", fixedSize: side * 0.085)).lineLimit(1).fixedSize()
            }
            .frame(width: side * 0.74, height: side * 0.74)
            .rotationEffect(.degrees(-14))
            .opacity(0.5)
            .offset(x: -side * 0.46, y: side * 0.12)
        }
        .accessibilityHidden(true)
    }
}
