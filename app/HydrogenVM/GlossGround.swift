import SwiftUI

/// What a page lies on. Lists and cards are the same everywhere; the ground says which room it is.
enum Ground {
    /// Every ordinary page: the old pinstripes, dark ones in dark mode.
    case stripes
    /// The trophy room, the museum and the play diary.
    case felt, wood, leather

    /// Words that stand on it are light.
    var isDark: Bool { self != .stripes }
}

extension EnvironmentValues {
    @Entry var androidAppearance = false
    @Entry var ground = Ground.stripes
}

/// The ground itself, over the whole screen.
struct GroundView: View {
    let ground: Ground
    @Environment(\.colorScheme) private var scheme

    init(_ ground: Ground = .stripes) { self.ground = ground }

    private var surface: Surface {
        switch ground {
        case .stripes: scheme == .dark ? .nightStripes : .stripes
        case .felt: .felt
        case .wood: .wood
        case .leather: .leather
        }
    }

    var body: some View {
        Image(uiImage: SurfaceImage.tile(surface)).resizable(resizingMode: .tile)
            .ignoresSafeArea()
            .accessibilityHidden(true)
    }
}

/// Turns the numbers of Surfaces.swift into pictures, each of them once.
enum SurfaceImage {
    @MainActor private static var tiles: [Surface: UIImage] = [:]

    @MainActor static func tile(_ surface: Surface) -> UIImage {
        if let tile = tiles[surface] { return tile }
        let tile = picture(surface.tile(scale: 3), scale: surface.isFine ? 3 : 2)
        tiles[surface] = tile
        return tile
    }

    nonisolated static func picture(_ pixels: Surface.Pixels, scale: CGFloat) -> UIImage {
        guard let data = CGDataProvider(data: Data(pixels.bytes) as CFData), let space = CGColorSpace(name: CGColorSpace.sRGB),
              let image = CGImage(width: pixels.width, height: pixels.height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: pixels.width * 4,
                                  space: space, bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                                  provider: data, decode: nil, shouldInterpolate: true, intent: .defaultIntent) else { return UIImage() }
        return UIImage(cgImage: image, scale: scale, orientation: .up)
    }
}

// MARK: - Lists

/// Words that stand on the ground itself take the colours for it: light ones on felt, wood, leather and wallpapers.
private struct OnGround: ViewModifier {
    @Environment(\.ground) private var ground
    @Environment(\.colorScheme) private var scheme
    func body(content: Content) -> some View { content.environment(\.colorScheme, ground.isDark ? .dark : scheme) }
}

extension View {
    func onGround() -> some View { modifier(OnGround()) }

    /// Lists and forms on a ground, with the old switches, bold rows and blue values.
    func glossList(_ ground: Ground = .stripes) -> some View {
        modifier(LibraryListAppearance(ground: ground))
    }

    /// Only the ground, for the editors' lists: they are tables with type of their own.
    func glossGround() -> some View { scrollContentBackground(.hidden).background { GroundView() }.backName() }

    /// The old search bar over a page.
    func glossSearch(_ text: Binding<String>, _ prompt: String) -> some View {
        safeAreaInset(edge: .top, spacing: 0) { GlossSearchBar(text: text, prompt: prompt) }
    }
}

private struct LibraryListAppearance: ViewModifier {
    let ground: Ground
    @Environment(\.androidAppearance) private var android
    func body(content: Content) -> some View {
        if android {
            content
                .font(Holo.body)
                .textFieldStyle(HoloInput())
                .listStyle(.plain)
                .toggleStyle(HoloSwitch())
                .tint(Holo.blue)
                .scrollContentBackground(.hidden)
                .background(Holo.ground.ignoresSafeArea())
                .toolbar(.hidden, for: .tabBar)   // Back and Home are at the bottom of the screen
                .environment(\.colorScheme, .dark)
                .backName()
        } else {
            content.toggleStyle(GlossSwitchStyle())
                .labeledContentStyle(GlossValueStyle())
                .font(.old(17, .bold))
                .tint(Gloss.value)
                .scrollContentBackground(.hidden)
                .background { GroundView(ground) }
                .environment(\.ground, ground)
                .backName()
        }
    }
}

/// The words over a section of a list.
struct GroundHeader<Words: View>: View {
    let words: Words
    @Environment(\.androidAppearance) private var android
    var body: some View {
        if android {
            words.font(Holo.section).textCase(.uppercase).foregroundStyle(Holo.blue)
                .frame(maxWidth: .infinity, alignment: .leading).padding(.top, 14).padding(.bottom, 5)
                .overlay(alignment: .bottom) { Rectangle().fill(Color(white: 0.28)).frame(height: 1) }
                .listRowInsets(EdgeInsets(top: 0, leading: 16, bottom: 0, trailing: 16)).listRowSeparator(.hidden)
        } else {
            words.font(.old(17, .bold)).textCase(nil).foregroundStyle(Gloss.groundInk)
                .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
                .onGround()
        }
    }
}

/// The words under a section of a list.
struct GroundFooter<Words: View>: View {
    let words: Words
    @Environment(\.androidAppearance) private var android
    var body: some View {
        if android {
            words.font(Holo.detail).foregroundStyle(.secondary).padding(.bottom, 8)
        } else {
            words.font(.old(14)).foregroundStyle(Gloss.groundInk)
                .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
                .onGround()
        }
    }
}

/// `Section` with the old header and footer.
struct GlossSection<Header: View, Content: View, Footer: View>: View {
    private let header: Header, content: Content, footer: Footer

    var body: some View {
        Section { content } header: { header } footer: { footer }
    }
}

extension GlossSection {
    init<Over: View, Under: View>(@ViewBuilder content: () -> Content, @ViewBuilder header: () -> Over, @ViewBuilder footer: () -> Under)
    where Header == GroundHeader<Over>, Footer == GroundFooter<Under> {
        self.header = GroundHeader(words: header())
        self.content = content()
        self.footer = GroundFooter(words: footer())
    }
}
extension GlossSection where Footer == EmptyView {
    init<Over: View>(@ViewBuilder content: () -> Content, @ViewBuilder header: () -> Over) where Header == GroundHeader<Over> {
        self.header = GroundHeader(words: header())
        self.content = content()
        footer = EmptyView()
    }
    init(_ title: String, @ViewBuilder content: () -> Content) where Header == GroundHeader<Text> {
        header = GroundHeader(words: Text(title))
        self.content = content()
        footer = EmptyView()
    }
}
extension GlossSection where Header == EmptyView {
    init<Under: View>(@ViewBuilder content: () -> Content, @ViewBuilder footer: () -> Under) where Footer == GroundFooter<Under> {
        header = EmptyView()
        self.content = content()
        self.footer = GroundFooter(words: footer())
    }
}
extension GlossSection where Header == EmptyView, Footer == EmptyView {
    init(@ViewBuilder content: () -> Content) {
        header = EmptyView()
        self.content = content()
        footer = EmptyView()
    }
}

/// "Version   1.0": the name in black, what it is in blue.
private struct GlossValueStyle: LabeledContentStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 12) {
            configuration.label.foregroundStyle(Gloss.ink)
            Spacer(minLength: 0)
            configuration.content.font(.old(17)).foregroundStyle(Gloss.value).multilineTextAlignment(.trailing)
        }
        .accessibilityElement(children: .combine)
    }
}

// MARK: - Searching

/// A white pill on a pale bar, with "Cancel" beside it while it is in use.
struct GlossSearchBar: View {
    @Binding var text: String
    let prompt: String
    @FocusState private var isActive: Bool
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        HStack(spacing: 8) {
            HStack(spacing: 6) {
                Image(systemName: "magnifyingglass").font(.system(size: 13, weight: .bold)).foregroundStyle(Color(white: 0.45)).accessibilityHidden(true)
                TextField(prompt, text: $text, prompt: Text(prompt).foregroundStyle(Color(white: 0.45)))
                    .font(.old(15)).foregroundStyle(.black).tint(Color(red: 0.2, green: 0.4, blue: 0.9))
                    .textInputAutocapitalization(.never).autocorrectionDisabled().submitLabel(.search)
                    .focused($isActive)
                    .accessibilityAddTraits(.isSearchField)
                if !text.isEmpty {
                    Button("Clear text", systemImage: "xmark.circle.fill") { text = "" }
                        .labelStyle(.iconOnly).buttonStyle(.plain).font(.system(size: 15)).foregroundStyle(Color(white: 0.55))
                }
            }
            .padding(.horizontal, 10).frame(height: 31)
            .background {
                Capsule().fill(.white.shadow(.inner(color: .black.opacity(0.35), radius: 1.5, y: 1.5)))
                    .overlay { Capsule().strokeBorder(Color(red: 0.32, green: 0.39, blue: 0.50), lineWidth: 1) }
            }
            .contentShape(.capsule)
            .onTapGesture { isActive = true }
            if isActive {
                Button("Cancel") { text = ""; isActive = false }.barButton().transition(.move(edge: .trailing).combined(with: .opacity))
            }
        }
        .padding(.horizontal, 8).frame(height: 44)
        .background { LinearGradient(colors: GlossBars.searchBar(dark: scheme == .dark), startPoint: .top, endPoint: .bottom).ignoresSafeArea(edges: .horizontal) }
        .overlay(alignment: .bottom) { Rectangle().fill(.black.opacity(0.35)).frame(height: 1) }
        .animation(.easeOut(duration: 0.2), value: isActive)
    }
}

/// A dark track with a square thumb that says ON in blue, or OFF.
struct HoloSwitch: ToggleStyle {
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 8) {
            configuration.label
            Spacer(minLength: 6)
            ZStack(alignment: configuration.isOn ? .trailing : .leading) {
                Rectangle().fill(Color(white: 0.14)).frame(width: 92, height: 24)
                Text(configuration.isOn ? "ON" : "OFF")
                    .font(.system(size: 12, weight: .bold))
                    .foregroundStyle(.white)
                    .frame(width: 46, height: 24)
                    .background(configuration.isOn ? Color(red: 0, green: 0.52, blue: 0.74) : Color(white: 0.35))
                    .overlay(alignment: .top) { Rectangle().fill(.white.opacity(0.25)).frame(height: 1) }
            }.animation(reduceMotion ? nil : .easeOut(duration: 0.13), value: configuration.isOn)
            .accessibilityHidden(true)
        }
        .frame(minHeight: 44).contentShape(.rect)
        .onTapGesture { configuration.isOn.toggle() }
        .accessibilityElement(children: .combine)
        .accessibilityAddTraits(.isToggle)
        .accessibilityValue(configuration.isOn ? "On" : "Off")
        .accessibilityAction { configuration.isOn.toggle() }
    }
}

enum Holo {
    static let blue = Color(red: 51/255, green: 181/255, blue: 229/255)
    static let panel = Color(white: 34/255)
    static let bar = Color(white: 40/255)
    static let ground = LinearGradient(colors: [.black, Color(red: 27/255, green: 34/255, blue: 38/255)], startPoint: .top, endPoint: .bottom)
    static let body = Font.custom("Roboto-Regular", size: 16, relativeTo: .body)
    static let title = Font.custom("Roboto-Light", size: 21, relativeTo: .title3)
    static let detail = Font.custom("RobotoCondensed-Regular", size: 14, relativeTo: .footnote)
    static let section = Font.custom("Roboto-Regular", size: 12, relativeTo: .caption).bold()
}

/// Settings and other forms: cards on iOS, and rows from edge to edge on Android.
struct GlossForm<Rows: View>: View {
    @ViewBuilder let rows: Rows
    @Environment(\.androidAppearance) private var android
    var body: some View { if android { List { rows } } else { Form { rows } } }
}

/// What a row of them lies on.
struct GlossRow: View {
    @Environment(\.androidAppearance) private var android
    var body: some View { if android { Color.clear } else { Gloss.card } }
}

struct HoloPress: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label.frame(maxWidth: .infinity, minHeight: 44)
            .contentShape(.rect).background(Holo.blue.opacity(configuration.isPressed ? 0.4 : 0))
    }
}

struct HoloInput: TextFieldStyle {
    func _body(configuration: TextField<Self._Label>) -> some View {
        configuration.textFieldStyle(.plain).padding(.horizontal, 7).frame(minHeight: 44)
            .overlay(alignment: .bottom) {
                HStack(spacing: 0) {
                    Rectangle().frame(width: 1,height: 6)
                    Rectangle().frame(height: 1).offset(y: 2.5)
                    Rectangle().frame(width: 1,height: 6)
                }.foregroundStyle(Holo.blue)
            }
    }
}
