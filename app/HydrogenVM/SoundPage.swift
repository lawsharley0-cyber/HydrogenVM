import AVFoundation
import SwiftUI
import UniformTypeIdentifiers

/// One sound or song of the museum: listen, and put in a recording, a file, or another sound of the same game.
struct SoundPage: View {
    let exhibit: Exhibit
    let model: MuseumModel
    @Environment(\.dismiss) private var dismiss
    @State private var player = SoundPlayer()
    @State private var recorder = SoundRecorder()
    /// What the player made or chose, until it is used.
    @State private var made: Made?
    @State private var choosing = false
    @State private var swapping = false
    @State private var isBusy = false
    @State private var problem: String?

    private struct Made {
        let title: String
        let data: Data
        /// Another sound of the same game, and not the player's own.
        var isGames = false
    }
    private var kind: String { exhibit.best.fileKind }
    private var takesAny: Bool { exhibit.best.takesAnySound }

    var body: some View {
        NavigationStack {
            List {
                listen
                if recorder.isRecording { recording } else if let made { offer(made) } else { sources }
            }
            .glossList()
            .navigationTitle(exhibit.title)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Done") { dismiss() }.barButton() }
            }
            .overlay { if isBusy { ProgressView().controlSize(.large).padding(24).background(.regularMaterial, in: .rect(cornerRadius: 16)) } }
            .disabled(isBusy)
        }
        .interactiveDismissDisabled(isBusy || recorder.isRecording)
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(problem ?? "") }
        .fileImporter(isPresented: $choosing, allowedContentTypes: [.audio]) { result in
            if case .success(let url) = result { open(url) }
        }
        .sheet(isPresented: $swapping) { OtherSounds(exhibit: exhibit, model: model) { other in swap(other) } }
        .onChange(of: recorder.isRecording) { _, isOn in if !isOn { takeRecording() } }
        .onDisappear { player.stop(); recorder.cancel() }
    }

    // MARK: Sections

    private var listen: some View {
        GlossSection {
            listenRow(model.isMine(exhibit) ? "Yours, in the game now" : "In the game now", "now") { player.play("now", model.sound(exhibit)) }
            if model.isMine(exhibit) {
                listenRow("The game's own", "own") { player.play("own", model.originalSound(exhibit)) }
                Button("Back to the game's own", systemImage: "arrow.uturn.backward") { work { await model.undo(exhibit) } }
                    .accessibilityIdentifier("sound-undo")
            }
        } footer: {
            if model.isMine(exhibit) { Text("You hear yours the next time the game starts.") }
        }
        .disabled(recorder.isRecording)
        .listRowBackground(Gloss.card)
    }

    private func listenRow(_ title: String, _ id: String, play: @escaping () -> Void) -> some View {
        Button { player.playing == id ? player.stop() : play() } label: {
            Label(title, systemImage: player.playing == id ? "stop.circle.fill" : "play.circle.fill")
        }
        .accessibilityIdentifier("sound-listen-\(id)")
    }

    @ViewBuilder private var sources: some View {
        if exhibit.canChange { choices } else {
            GlossSection { Text("This one is packed in a way that can't be written again, so it can only be listened to.").font(.old(15)).foregroundStyle(Gloss.inkSoft) }.listRowBackground(Gloss.card)
        }
    }
    private var choices: some View {
        GlossSection {
            if takesAny {
                Button("Record your own", systemImage: "mic.fill") { player.stop(); Task { await recorder.start() } }
                    .accessibilityIdentifier("sound-record")
            }
            Button(takesAny ? "Choose a sound file…" : "Choose an .\(kind) file…", systemImage: "folder") { player.stop(); choosing = true }
                .accessibilityIdentifier("sound-choose")
            Button("Another sound from this game…", systemImage: "shuffle") { player.stop(); swapping = true }
                .accessibilityIdentifier("sound-swap")
        } header: {
            Text("Put in its place")
        } footer: {
            if recorder.isDenied {
                Text("HydrogenVM may not use the microphone. You can allow it in the Settings app, under Privacy & Security, then Microphone.")
            } else if recorder.hasFailed {
                Text("The microphone can't be used right now. Another app may have it.")
            } else if !takesAny {
                Text("The game's own sound is an .\(kind) file, and it may read it with code of its own. So only another .\(kind) file can take its place, and a recording can't yet." + (exhibit.best.part == nil ? "" : " It lies inside a larger file, so it can't be a longer one."))
            } else if exhibit.best.part != nil {
                Text("It lies inside a larger file. Yours is cut off softly where the game's own ends.")
            }
        }
        .listRowBackground(Gloss.card)
    }

    private var recording: some View {
        GlossSection {
            HStack(spacing: 14) {
                Image(systemName: "waveform").foregroundStyle(Gloss.bad).symbolEffect(.variableColor.iterative)
                ProgressView(value: recorder.level).tint(Gloss.bad).accessibilityHidden(true)
                Text(Duration.seconds(recorder.seconds).formatted(.time(pattern: .minuteSecond))).font(.old(17).monospacedDigit()).foregroundStyle(Gloss.ink)
            }
            Button("Stop", systemImage: "stop.fill") { recorder.stop() }.accessibilityIdentifier("sound-stop")
        } header: {
            Text("Recording")
        } footer: {
            Text("Up to \(Int(SoundRecorder.longest)) seconds. The quiet before and after is taken off.")
        }
        .listRowBackground(Gloss.card)
    }

    private func offer(_ made: Made) -> some View {
        GlossSection(made.title) {
            Button { player.playing == "made" ? player.stop() : player.play(made.data, as: "made") } label: {
                Label("Listen to it", systemImage: player.playing == "made" ? "stop.circle.fill" : "play.circle.fill")
            }
            .accessibilityIdentifier("sound-listen-made")
            Button("Use it", systemImage: "checkmark") { work { await model.put(made.data, on: exhibit, isGames: made.isGames) } }
                .fontWeight(.semibold)
                .accessibilityIdentifier("sound-use")
            Button("Try something else", systemImage: "arrow.counterclockwise") { player.stop(); self.made = nil }
        }
        .listRowBackground(Gloss.card)
    }

    // MARK: Work

    private func work(_ change: @escaping () async -> String?) {
        player.stop()
        isBusy = true
        Task {
            problem = await change()
            isBusy = false
            if problem == nil { made = nil }
        }
    }

    private func open(_ url: URL) {
        isBusy = true
        Task {
            let data = await Task.detached(priority: .userInitiated) { () -> Data? in
                let allowed = url.startAccessingSecurityScopedResource()
                defer { if allowed { url.stopAccessingSecurityScopedResource() } }
                return try? Data(contentsOf: url)
            }.value
            isBusy = false
            if let data { made = Made(title: url.lastPathComponent, data: data) } else { problem = "This file can't be opened." }
        }
    }

    private func swap(_ other: Exhibit) {
        let source = model.originalSound(other)
        isBusy = true
        Task {
            let data = await Task.detached(priority: .userInitiated) { source.data() }.value
            isBusy = false
            if let data { made = Made(title: other.title, data: data, isGames: true) } else { problem = "This sound can't be opened." }
        }
    }

    private func takeRecording() {
        guard let file = recorder.finished else { return }
        isBusy = true
        Task {
            let sound = await Task.detached(priority: .userInitiated) { (try? Data(contentsOf: file)).flatMap(Recording.tidied) }.value
            isBusy = false
            if let sound { made = Made(title: "Your recording", data: sound) } else { problem = "Nothing was heard. Hold the phone a little closer and try again." }
        }
    }
}

/// The game's other sounds of the same kind.
private struct OtherSounds: View {
    let exhibit: Exhibit
    let model: MuseumModel
    let choose: (Exhibit) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var player = SoundPlayer()
    @State private var query = ""

    private var others: [Exhibit] {
        let place = exhibit.best
        return [Exhibit.Kind.sound, .song].flatMap { model.museum?.all($0) ?? [] }.filter { one in
            one.id != exhibit.id && (place.takesAnySound || one.best.fileKind == place.fileKind) && place.hasRoom(for: one.best)
                && (query.isEmpty || one.title.localizedCaseInsensitiveContains(query))
        }
    }

    var body: some View {
        NavigationStack {
            List(others) { one in
                HStack(spacing: 12) {
                    Button { player.playing == one.id ? player.stop() : player.play(one.id, model.originalSound(one)) } label: {
                        Image(systemName: player.playing == one.id ? "stop.circle.fill" : "play.circle.fill").font(.title2).foregroundStyle(Gloss.link)
                            .frame(width: 40, height: 40).contentShape(.rect)
                    }
                    .buttonStyle(.borderless)
                    .accessibilityLabel("Play \(one.title)")
                    Button { choose(one); dismiss() } label: {
                        Text(one.title).foregroundStyle(Gloss.ink).frame(maxWidth: .infinity, alignment: .leading).contentShape(.rect)
                    }
                    .buttonStyle(.borderless)
                    .accessibilityIdentifier("sound-other-\(one.title)")
                }
                .listRowBackground(Gloss.card)
            }
            .glossList()
            .glossSearch($query, "Find by name")
            .overlay { if others.isEmpty { ContentUnavailableView("No other sounds", systemImage: "speaker.slash") } }
            .navigationTitle("Another sound")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Cancel") { dismiss() }.barButton() } }
        }
        .onDisappear { player.stop() }
    }
}

/// Records with the phone's microphone, into a plain .wav.
@MainActor
@Observable
final class SoundRecorder {
    static let longest = 30.0
    private(set) var isRecording = false
    private(set) var isDenied = false
    /// iOS didn't let it begin, for example during a call.
    private(set) var hasFailed = false
    private(set) var seconds = 0.0
    /// 0...1
    private(set) var level = 0.0
    /// The file, once the player has stopped.
    private(set) var finished: URL?
    @ObservationIgnored private var recorder: AVAudioRecorder?
    @ObservationIgnored private var watch: Task<Void, Never>?
    /// Goes up with every start and cancel: iOS may ask the player first, and by then the page can be gone.
    @ObservationIgnored private var asked = 0

    func start() async {
        guard !isRecording else { return }
        asked += 1
        let mine = asked, isAllowed = await AVAudioApplication.requestRecordPermission()
        isDenied = !isAllowed
        hasFailed = false
        guard isAllowed, mine == asked, !isRecording else { return }
        finished = nil
        let file = FileManager.default.temporaryDirectory.appendingPathComponent("Workshop recording.wav")
        let session = AVAudioSession.sharedInstance()
        do {
            try session.setCategory(.playAndRecord, options: [.defaultToSpeaker, .allowBluetoothA2DP])
            try session.setActive(true)
            let recorder = try AVAudioRecorder(url: file, settings: [AVFormatIDKey: kAudioFormatLinearPCM, AVSampleRateKey: 44_100.0, AVNumberOfChannelsKey: 1,
                                                                     AVLinearPCMBitDepthKey: 16, AVLinearPCMIsFloatKey: false, AVLinearPCMIsBigEndianKey: false])
            recorder.isMeteringEnabled = true
            guard recorder.record(forDuration: Self.longest) else { failed(); return }
            self.recorder = recorder
        } catch { failed(); return }
        seconds = 0
        isRecording = true
        watch = Task {
            // It stops by itself at the longest, or when a call comes in.
            while let recorder, recorder.isRecording, !Task.isCancelled {
                recorder.updateMeters()
                seconds = recorder.currentTime
                level = min(max(1 + Double(recorder.averagePower(forChannel: 0)) / 50, 0), 1)
                try? await Task.sleep(for: .milliseconds(60))
            }
            if !Task.isCancelled { end(keep: true) }
        }
    }

    func stop() { end(keep: true) }
    func cancel() { asked += 1; end(keep: false) }

    private func end(keep: Bool) {
        watch?.cancel()
        watch = nil
        guard let recorder else { return }
        recorder.stop()
        self.recorder = nil
        finished = keep ? recorder.url : nil
        isRecording = false
        Self.letGo()
    }

    private func failed() {
        hasFailed = true
        Self.letGo()
    }

    /// Gives the microphone back, and other apps may play on.
    private static func letGo() { try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation) }
}

/// Brings a sound into the kind of file that a game has there.
enum SoundFiles {
    /// Plain sounds are written by the engine, and AAC by iOS. Nothing here writes the others (`Exhibit.Place.takesAnySound`).
    static func make(_ made: Data, for place: Exhibit.Place, in file: URL) throws -> Workshop.Made {
        guard let part = place.part else { return .file(try make(made, like: file)) }
        let path = file.path(percentEncoded: false)
        func put(_ sound: Data?) -> Workshop.Made? { sound.flatMap { HVMFinder.patches(for: $0, of: part, in: path) }.map(Workshop.Made.init) }
        if let made = put(made) { return made }
        guard !place.takesAnySound else {
            // iOS reads more kinds than the engine does.
            guard let made = put(wave(made)) else { throw WorkshopError.noSound }
            return made
        }
        throw SoundHead.kind(made) == place.fileKind ? WorkshopError.tooLong : .needs(kind: place.fileKind)
    }

    private static func make(_ made: Data, like original: URL) throws -> Data {
        let path = original.path(percentEncoded: false), kind = original.pathExtension.lowercased()
        if let file = HVMEngine.sound(likeFileAt: path, from: made) { return file }
        // iOS reads more kinds than the engine does.
        guard let wave = wave(made) else { throw WorkshopError.noSound }
        if let file = HVMEngine.sound(likeFileAt: path, from: wave) { return file }
        if ["m4a", "aac"].contains(kind), let file = aac(wave, kind: kind) { return file }
        throw WorkshopError.needs(kind: kind)
    }

    /// Any sound that iOS reads, as a .wav with 16 bits a sample.
    private static func wave(_ sound: Data) -> Data? {
        inFolder { folder in
            let from = folder.appendingPathComponent("from"), to = folder.appendingPathComponent("to.wav")
            try sound.write(to: from)
            return try copy(from, to: to, [AVFormatIDKey: kAudioFormatLinearPCM, AVLinearPCMBitDepthKey: 16, AVLinearPCMIsFloatKey: false, AVLinearPCMIsBigEndianKey: false])
        }
    }

    private static func aac(_ wave: Data, kind: String) -> Data? {
        inFolder { folder in
            let from = folder.appendingPathComponent("from.wav"), to = folder.appendingPathComponent("to." + kind)
            try wave.write(to: from)
            return try copy(from, to: to, [AVFormatIDKey: kAudioFormatMPEG4AAC, AVEncoderBitRatePerChannelKey: 80_000])
        }
    }

    private static func copy(_ from: URL, to: URL, _ kind: [String: Any]) throws -> Data {
        let source = try AVAudioFile(forReading: from), format = source.processingFormat
        // What most games of that time, and every encoder, can take.
        let channels = min(format.channelCount, 2)
        guard format.channelCount == channels, let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: 65_536) else { throw WorkshopError.noSound }
        let target = try AVAudioFile(forWriting: to, settings: kind.merging([AVSampleRateKey: format.sampleRate, AVNumberOfChannelsKey: Int(channels)]) { $1 })
        while source.framePosition < source.length {
            try source.read(into: buffer)
            guard buffer.frameLength > 0 else { break }
            try target.write(from: buffer)
        }
        target.close()
        return try Data(contentsOf: to)
    }

    private static func inFolder(_ work: (URL) throws -> Data) -> Data? {
        let folder = FileManager.default.temporaryDirectory.appendingPathComponent("Sound-" + UUID().uuidString, isDirectory: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        do {
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            return try work(folder)
        } catch { return nil }
    }
}
