import SwiftUI
import PhotosUI
import AVFoundation
import SafariServices
import MessageUI

struct PocketWindow: View {
    let app: DeskApp
    @Environment(DeviceDesk.self) private var desk
    @Environment(\.openURL) private var openURL
    @AppStorage("device.notes") private var notes = ""
    @AppStorage("device.contacts") private var contacts = Data()
    @AppStorage("device.draft") private var draft = ""
    @AppStorage("device.alarm") private var alarm = 0.0
    @AppStorage("device.address") private var address = ""
    @State private var name = ""
    @State private var digits = ""
    @State private var problem = ""
    @State private var compose = false
    @State private var showWeb = false
    @State private var selectMusic = false
    @State private var alarmDate = Date.now.addingTimeInterval(300)
    @State private var keyboard = true
    @State private var city = ""
    @State private var forecast = ""
    @State private var weatherBusy = false
    private var era: DeviceEra { desk.era }
    private var people: [PocketContact] { (try? JSONDecoder().decode([PocketContact].self, from: contacts)) ?? [] }

    var body: some View {
        VStack(spacing: 0) {
            DeskTitle(app: app)
            ScrollView {
                VStack(spacing: 14) {
                    panel
                    if !problem.isEmpty {
                        Label(problem, systemImage: "exclamationmark.triangle.fill").font(.callout)
                            .padding().background(.red.opacity(0.17), in: RoundedRectangle(cornerRadius: era.radius))
                    }
                }.padding(14).frame(maxWidth: 580).frame(maxWidth: .infinity)
            }.scrollBounceBehavior(.basedOnSize).scrollDismissesKeyboard(.interactively)
        }
        .font(era.type).buttonStyle(PocketButton(era: era)).modifier(DeviceFields(era: era))
        .tint(era.accent)
        .background { if era.isHolo { Holo.ground.ignoresSafeArea() } else { GroundView() } }
        .environment(\.colorScheme, era.isHolo ? .dark : .light)
    }

    @ViewBuilder private var panel: some View {
        switch app {
        case .phone: dialer
        case .messages: messages
        case .contacts: addressBook
        case .calculator: calculator
        case .calendar: calendar
        case .notes: notepad
        case .clock: clock
        case .browser: browser
        case .camera, .photos: PhotoDesk(camera: app == .camera)
        case .music: music
        case .weather: weather
        case .settings: EmptyView() // Routed to Hydrogen's full Settings tab at launch.
        }
    }

    private var dialer: some View {
        @Bindable var state = desk
        return VStack(spacing: 10) {
            TextField("Phone number", text: $state.phone).keyboardType(.phonePad).font(.title2.monospacedDigit())
            LazyVGrid(columns: Array(repeating: GridItem(.flexible()), count: 3)) {
                ForEach(Array("123456789+0⌫"), id: \.self) { digit in
                    Button(String(digit)) {
                        if digit == "⌫" { if !desk.phone.isEmpty { desk.phone.removeLast() } }
                        else if desk.phone.count < 16 && (digit != "+" || desk.phone.isEmpty) { desk.phone.append(digit) }
                    }.font(.title2)
                }
            }
            Button("Open Phone", systemImage: "phone.fill") {
                guard let url = PocketLink.phone(desk.phone, message: false) else { return }
                openURL(url) { ok in if !ok { problem = "Phone calls are unavailable on this device." } }
            }.disabled(PocketLink.phone(desk.phone, message: false) == nil)
            HStack {
                Button("Contacts") { desk.open(.contacts) }
                Button("Message") { desk.open(.messages) }
            }
            Text("Your device handles calls and asks for confirmation.").font(.footnote)
        }
    }

    private var messages: some View {
        @Bindable var state = desk
        return VStack {
            TextField("To", text: $state.phone).keyboardType(.phonePad)
            TextField("Message draft", text: $draft, axis: .vertical).lineLimit(4...10)
            Button("Review in Messages") {
                guard MFMessageComposeViewController.canSendText() else {
                    problem = "Messaging is unavailable. You can still copy the draft."
                    return
                }
                compose = true
            }.disabled(draft.isEmpty)
            Button("Copy draft") { UIPasteboard.general.string = draft; desk.notify("Draft copied") }.disabled(draft.isEmpty)
            Text("Drafts stay on this device. Review recipients and send in the system composer.").font(.footnote)
        }.sheet(isPresented: $compose) {
            MessageComposer(number: desk.phone, bodyText: draft) { result in
                compose = false
                if result == .sent { draft = ""; desk.notify("Message sent", rings: true) }
                if result == .failed { problem = "Message could not be sent." }
            }
        }
    }

    private var addressBook: some View {
        VStack(spacing: 12) {
            TextField("Name", text: $name)
            TextField("Number", text: $digits).keyboardType(.phonePad)
            Button("Save in Hydrogen") {
                save(people + [PocketContact(name: name, digits: digits)])
                desk.notify("Contact saved")
                name = ""; digits = ""
            }.disabled(name.trimmingCharacters(in: .whitespaces).isEmpty || PocketLink.phone(digits, message: false) == nil)
            ForEach(people) { person in
                HStack {
                    Button(person.name + " · " + person.digits) { desk.phone = person.digits; desk.open(.phone) }
                    Menu {
                        Button("Message") { desk.phone = person.digits; desk.open(.messages) }
                        Button("Delete", role: .destructive) { save(people.filter { $0.id != person.id }) }
                    } label: { Image(systemName: "ellipsis.circle").frame(width: 44,height: 44) }.buttonStyle(.plain)
                    .accessibilityLabel("Actions for " + person.name)
                }
            }
        }.onAppear { digits = desk.phone }
    }
    private func save(_ list: [PocketContact]) {
        if let data = try? JSONEncoder().encode(list) { contacts = data }
    }
    private var calculator: some View {
        VStack(spacing: 12) {
            Text(desk.math.display).font(.system(size: 46, design: .monospaced)).minimumScaleFactor(0.42).lineLimit(1)
                .padding().frame(maxWidth: .infinity, alignment: .trailing)
                .foregroundStyle(era.isHolo ? Color.white : .black)
                .background(era.isHolo ? Color(white: 0.2) : Color(red: 0.79, green: 0.83, blue: 0.68), in: RoundedRectangle(cornerRadius: era.radius))
                .accessibilityIdentifier("calculation")
            LazyVGrid(columns: Array(repeating: GridItem(.flexible()), count: 4)) {
                ForEach(["C","±","%","÷","7","8","9","×","4","5","6","−","1","2","3","+","0",".","="], id: \.self) { key in
                    Button(key) { desk.math.press(key); desk.tick() }.font(.title2)
                        .buttonStyle(PocketButton(era: era, accent: "÷×−+=".contains(key)))
                }
            }
        }
    }

    private var notepad: some View {
        VStack {
            TextEditor(text: $notes).scrollContentBackground(.hidden).font(.body)
                .padding(10).frame(height: 210)
                .background(era.isHolo ? Color(white: 0.16) : Color(red: 1, green: 0.95, blue: 0.68))
                .allowsHitTesting(!keyboard).accessibilityLabel("Note")
            Button(keyboard ? "Use system keyboard" : "Use retro keyboard") { keyboard.toggle() }
            if keyboard { PocketKeys(text: $notes) }
            Text("Saved automatically on this device").font(.footnote)
        }
    }

    private var calendar: some View {
        @Bindable var state = desk
        return VStack {
            Text(desk.day, format: .dateTime.weekday(.wide).day().month(.wide).year()).font(.headline)
            DatePicker("Date", selection: $state.day, displayedComponents: .date).datePickerStyle(.graphical)
            DayMemo(date: desk.day).id(Calendar.current.startOfDay(for: desk.day))
            Button("Today") { desk.day = Date() }
        }
    }

    private var clock: some View {
        VStack(spacing: 18) {
            TimelineView(.periodic(from: .now, by: 1)) { time in
                Text(time.date, format: .dateTime.hour().minute().second()).font(.largeTitle.monospacedDigit())
            }
            DatePicker("Alarm", selection: $alarmDate, in: Date.now...)
            Button("Set alarm") { alarm = alarmDate.timeIntervalSince1970; desk.notify("Clock alarm set") }
                .disabled(alarmDate <= Date.now)
            if alarm > 0 {
                Text(Date(timeIntervalSince1970: alarm), style: .relative)
                Button("Cancel alarm") { alarm = 0 }
            }
            Text("Leave Hydrogen open and active for the alarm. If suspended, it will alert when you return.").font(.footnote)
        }
    }

    private var browser: some View {
        VStack {
            TextField("Website address", text: $address).textInputAutocapitalization(.never).autocorrectionDisabled().keyboardType(.URL)
            Button("Open website") { showWeb = true }.disabled(PocketLink.web(address) == nil)
            Text("Uses the system browser inside Hydrogen. Game internet permissions stay unchanged.").font(.footnote)
        }.sheet(isPresented: $showWeb) {
            if let url = PocketLink.web(address) { WebPage(url: url) }
        }
    }

    private var music: some View {
        VStack(spacing: 14) {
            Image(systemName: "music.note.list").font(.system(size: 76)).padding(30).background(Color(white: 0.2)).foregroundStyle(.white)
            Text(desk.track.isEmpty ? "Choose a local audio file" : desk.track).lineLimit(2)
            Button("Choose audio") { selectMusic = true }
            if let player = desk.player {
                TimelineView(.periodic(from: .now, by: 0.5)) { _ in
                    VStack {
                        Slider(value: Binding(get: { player.currentTime }, set: { player.currentTime = $0 }), in: 0...max(1,player.duration)) { Text("Position") }
                        HStack {
                            Button(player.isPlaying ? "Pause" : "Play") { if player.isPlaying { player.pause() } else { player.play() } }
                            Button("Stop") { player.stop(); player.currentTime = 0 }
                        }
                        Slider(value: Binding(get: { player.volume }, set: { player.volume = $0 })) { Text("Playback volume") }
                    }
                }
            }
        }.fileImporter(isPresented: $selectMusic, allowedContentTypes: [.audio]) { result in
            Task { @MainActor in
                do {
                    let url = try result.get()
                    let scoped = url.startAccessingSecurityScopedResource()
                    defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                    guard let size = try url.resourceValues(forKeys: [.fileSizeKey]).fileSize, size <= 96 << 20 else {
                        problem = "Choose a track under 96 MB."
                        return
                    }
                    let data = try await Task.detached { try Data(contentsOf: url, options: .mappedIfSafe) }.value
                    let player = try AVAudioPlayer(data: data)
                    guard player.prepareToPlay() else { throw CocoaError(.fileReadCorruptFile) }
                    desk.player?.stop()
                    desk.player = player
                    desk.track = url.lastPathComponent
                    problem = ""
                    player.play()
                } catch { problem = error.localizedDescription }
            }
        }
    }

    private var weather: some View {
        VStack(spacing: 16) {
            Image(systemName: "cloud.sun.fill").symbolRenderingMode(.multicolor).font(.system(size: 72))
            TextField("City", text: $city)
            Button("Check weather") {
                let query = city
                weatherBusy = true; problem = ""; forecast = ""
                Task {
                    defer { weatherBusy = false }
                    do { forecast = try await Conditions.fetch(query) }
                    catch { problem = "Couldn’t find weather for this city. Check the spelling and your connection." }
                }
            }.disabled(city.isEmpty || weatherBusy)
            if weatherBusy { ProgressView() }
            Text(forecast).font(.title2)
            Link("Weather by Open-Meteo", destination: URL(string: "https://open-meteo.com/")!)
            Text("Checking sends the city name and matching coordinates to Open-Meteo. No device location is requested.").font(.footnote)
        }
    }
}

/// The bar of one of them: a button back to Home on iOS, and the app's own icon with an arrow on Android.
private struct DeskTitle: View {
    let app: DeskApp
    @Environment(DeviceDesk.self) private var desk

    var body: some View {
        let title = app.title(desk.era)
        if desk.era.isHolo {
            HStack(spacing: 8) {
                Button { desk.back(inSettings: false) } label: {
                    HStack(spacing: 2) {
                        Image(systemName: "chevron.left").font(.system(size: 13, weight: .bold)).foregroundStyle(Color(white: 0.7))
                        DeskArt(app: app, size: 32)
                    }.frame(height: 48).padding(.leading, 6).contentShape(.rect)
                }.accessibilityLabel("Back").accessibilityIdentifier("desk-back")
                Text(title).font(.custom("Roboto-Regular", size: 18, relativeTo: .headline)).lineLimit(1)
                Spacer()
            }
            .buttonStyle(.plain).foregroundStyle(.white).background(Holo.panel)
            .overlay(alignment: .bottom) { Rectangle().fill(Holo.blue).frame(height: 2) }
        } else {
            ZStack {
                Text(title).font(.old(20, .bold)).shadow(color: .black.opacity(0.5), radius: 0, y: -1).lineLimit(1)
                HStack {
                    Button("Home") { desk.current = nil }.barButton().accessibilityIdentifier("desk-back")
                    Spacer()
                }.padding(.horizontal, 6)
            }
            .foregroundStyle(.white).frame(height: 44)
            .background { LinearGradient(colors: GlossBars.dayShades, startPoint: .top, endPoint: .bottom).ignoresSafeArea(edges: .horizontal) }
            .overlay(alignment: .bottom) { Rectangle().fill(.black.opacity(0.5)).frame(height: 1) }
        }
    }
}

private enum Conditions {
    struct Places: Decodable {
        struct Place: Decodable { let name, country: String; let latitude, longitude: Double }
        let results: [Place]
    }
    struct Report: Decodable {
        struct Current: Decodable { let temperature_2m, wind_speed_10m: Double }
        let current: Current
    }
    static func fetch(_ city: String) async throws -> String {
        var search = URLComponents(string: "https://geocoding-api.open-meteo.com/v1/search")!
        search.queryItems = [URLQueryItem(name: "name", value: city), URLQueryItem(name: "count", value: "1")]
        guard let url = search.url else { throw URLError(.badURL) }
        let (data, _) = try await URLSession.shared.data(from: url)
        guard let place = try JSONDecoder().decode(Places.self, from: data).results.first else { throw URLError(.resourceUnavailable) }
        guard let endpoint = URL(string: "https://api.open-meteo.com/v1/forecast?latitude=\(place.latitude)&longitude=\(place.longitude)&current=temperature_2m,wind_speed_10m") else { throw URLError(.badURL) }
        let (bytes, _) = try await URLSession.shared.data(from: endpoint)
        let now = try JSONDecoder().decode(Report.self, from: bytes).current
        return "\(place.name), \(place.country)\n\(now.temperature_2m) °C · Wind \(now.wind_speed_10m) km/h"
    }
}

private struct MessageComposer: UIViewControllerRepresentable {
    let number, bodyText: String
    let done: (MessageComposeResult) -> Void
    func makeCoordinator() -> Coordinator { Coordinator(done) }
    func makeUIViewController(context: Context) -> MFMessageComposeViewController {
        let vc = MFMessageComposeViewController()
        vc.messageComposeDelegate = context.coordinator
        if !number.isEmpty { vc.recipients = [number] }
        vc.body = bodyText
        return vc
    }
    func updateUIViewController(_ vc: MFMessageComposeViewController, context: Context) {}
    final class Coordinator: NSObject, MFMessageComposeViewControllerDelegate {
        let done: (MessageComposeResult) -> Void
        init(_ done: @escaping (MessageComposeResult) -> Void) { self.done = done }
        func messageComposeViewController(_ controller: MFMessageComposeViewController, didFinishWith result: MessageComposeResult) { done(result) }
    }
}

private struct WebPage: UIViewControllerRepresentable {
    let url: URL
    func makeUIViewController(context: Context) -> SFSafariViewController { SFSafariViewController(url: url) }
    func updateUIViewController(_ vc: SFSafariViewController, context: Context) {}
}

private struct DayMemo: View {
    @AppStorage private var memo: String
    init(date: Date) {
        let parts = Calendar(identifier: .gregorian).dateComponents([.year, .month, .day], from: date)
        _memo = AppStorage(wrappedValue: "", "device.day.\(parts.year ?? 0).\(parts.month ?? 0).\(parts.day ?? 0)")
    }
    var body: some View { TextField("Plan for this day", text: $memo, axis: .vertical).lineLimit(2...6) }
}

private struct PocketButton: ButtonStyle {
    let era: DeviceEra
    var accent = false
    @Environment(\.isEnabled) private var enabled
    func makeBody(configuration: Configuration) -> some View {
        let pressed = configuration.isPressed
        let shape = RoundedRectangle(cornerRadius: era.radius)
        configuration.label.padding(.horizontal, 4).frame(maxWidth: .infinity, minHeight: 46)
            .foregroundStyle(.white)
            .background {
                if era.isHolo {
                    shape.fill(accent ? era.accent : Holo.bar)
                        .overlay { shape.fill(Holo.blue.opacity(pressed ? 0.4 : 0)) }
                } else {
                    shape.fill(accent ? Color.orange : era.accent)
                        .overlay { shape.fill(LinearGradient(stops: [.init(color: .white.opacity(0.48), location: 0), .init(color: .white.opacity(0.16), location: 0.49), .init(color: .black.opacity(0.15), location: 0.5), .init(color: .clear, location: 1)], startPoint: .top, endPoint: .bottom)) }
                        .overlay { shape.strokeBorder(.black.opacity(0.42)) }.shadow(radius: 1,y: 1)
                }
            }.brightness(pressed ? -0.15 : 0).opacity(enabled ? 1 : 0.52)
    }
}

private struct PocketKeys: View {
    @Binding var text: String
    @State private var caps = false
    @State private var digits = false
    @Environment(DeviceDesk.self) private var desk
    var body: some View {
        VStack(spacing: 6) {
            ForEach(digits ? ["1234567890", "!?.,:;+-", "@#$%&()"] : ["qwertyuiop", "asdfghjkl", "zxcvbnm"], id: \.self) { row in
                HStack(spacing: 3) {
                    ForEach(Array(row), id: \.self) { char in
                        let key = caps ? String(char).uppercased() : String(char)
                        keyView(key) { text += key; caps = false }
                    }
                }
            }
            HStack(spacing: 4) {
                keyView(digits ? "ABC" : "123") { digits.toggle() }
                keyView(caps ? "⇧●" : "⇧") { caps.toggle() }
                keyView("Space") { text += " " }.frame(minWidth: 75)
                keyView("↵") { text += "\n" }
                keyView("⌫") { if !text.isEmpty { text.removeLast() } }
            }
        }.padding(5).background(desk.era.isHolo ? Color.black : Color.gray)
    }
    private func keyView(_ key: String, action: @escaping () -> Void) -> some View {
        let sound: AndroidSound = switch key { case "Space": .space; case "↵": .enter; case "⌫": .delete; default: .letter }
        return Button { desk.tick(sound); action() } label: {
            Text(key).lineLimit(1).minimumScaleFactor(0.62).frame(maxWidth: .infinity, minHeight: 44)
                .foregroundStyle(desk.era.isHolo ? .white : .black)
                .background(desk.era.isHolo ? Color(white: 0.21) : .white, in: RoundedRectangle(cornerRadius: desk.era.isHolo ? 1 : 5))
                .shadow(radius: 1,y: 1)
        }.buttonStyle(.plain)
    }
}

private struct PhotoDesk: View {
    let camera: Bool
    @Environment(DeviceDesk.self) private var desk
    @AppStorage(Wallpaper.key) private var paper = Wallpaper.ocean.rawValue
    @AppStorage("device.wallpaper.holo") private var sky = WallpaperStore.holoFirst
    @State private var selection: PhotosPickerItem?
    @State private var capture = false
    @State private var picture: UIImage?
    @State private var status = ""
    var body: some View {
        VStack(spacing: 14) {
            if let picture {
                Image(uiImage: picture).resizable().scaledToFit().frame(maxHeight: 340)
                Button("Set wallpaper") {
                    let holo = desk.era.isHolo
                    Task {
                        guard let data = picture.jpegData(compressionQuality: 0.9), await WallpaperStore.shared.use(data, holo: holo) else { status = "Couldn't save this picture."; return }
                        if holo { sky = WallpaperStore.holoPhoto } else { paper = WallpaperStore.photo }
                        status = "Wallpaper updated"
                        desk.notify(status)
                    }
                }
                ShareLink(item: Image(uiImage: picture), preview: SharePreview("Photo", image: Image(uiImage: picture))) { Text("Save or share") }
                Text("Save or share before leaving to keep this picture.").font(.footnote)
            }
            if camera {
                if UIImagePickerController.isSourceTypeAvailable(.camera) {
                    Button("Take photo") {
                        Task {
                            if await AVCaptureDevice.requestAccess(for: .video) { capture = true }
                            else { status = "Camera access is off. Allow it in your device’s Settings or choose a photo." }
                        }
                    }
                } else { Text("Camera unavailable on this device. Choose a photo instead.") }
            }
            PhotosPicker(selection: $selection, matching: .images) { Text("Choose from Photos") }
            Text(status)
        }
        .task(id: selection) {
            guard let selection else { return }
            guard let data = try? await selection.loadTransferable(type: Data.self), let photo = UIImage(data: data) else {
                status = "Couldn't read this picture."; return
            }
            if !Task.isCancelled { picture = photo; status = "" }
        }
        .fullScreenCover(isPresented: $capture) {
            CameraCapture { image in
                capture = false
                if let image { picture = image; status = "" }
            }.ignoresSafeArea()
        }
    }
}

private struct CameraCapture: UIViewControllerRepresentable {
    let done: (UIImage?) -> Void
    func makeCoordinator() -> Coordinator { Coordinator(done) }
    func makeUIViewController(context: Context) -> UIImagePickerController {
        let picker = UIImagePickerController()
        picker.sourceType = .camera
        picker.delegate = context.coordinator
        return picker
    }
    func updateUIViewController(_ vc: UIImagePickerController, context: Context) {}
    final class Coordinator: NSObject, UINavigationControllerDelegate, UIImagePickerControllerDelegate {
        let done: (UIImage?) -> Void
        init(_ done: @escaping (UIImage?) -> Void) { self.done = done }
        func imagePickerControllerDidCancel(_ picker: UIImagePickerController) { done(nil) }
        func imagePickerController(_ picker: UIImagePickerController, didFinishPickingMediaWithInfo info: [UIImagePickerController.InfoKey: Any]) {
            done(info[.originalImage] as? UIImage)
        }
    }
}
