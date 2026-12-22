import SwiftUI
import UIKit

/// The "Gloss" look: iPhone OS 6, toned down. Glossy blue-grey bars, a quiet linen
/// ground, grouped cards and one glossy action color. The gloss stays on bars and
/// buttons; body text is plain system type so long lists stay easy to read.
///
/// Every color has a light and a dark version and follows the phone's appearance
/// (Settings → Display & Brightness): dark mode is slate bars over a charcoal linen with
/// dark cards and light text, so nothing is ever dark-on-dark or light-on-light.
enum Gloss {
    /// A color that resolves for the current appearance.
    static func adaptive(_ light: UIColor, _ dark: UIColor) -> UIColor {
        UIColor { $0.userInterfaceStyle == .dark ? dark : light }
    }
    private static func rgb(_ hex: UInt32) -> UIColor {
        UIColor(red: CGFloat((hex >> 16) & 0xff) / 255, green: CGFloat((hex >> 8) & 0xff) / 255,
                blue: CGFloat(hex & 0xff) / 255, alpha: 1)
    }
    private static func color(_ light: UInt32, _ dark: UInt32) -> Color {
        Color(uiColor: adaptive(rgb(light), rgb(dark)))
    }

    // Bar gradient stops, light and dark.
    static let barLight: [UIColor] = [rgb(0x8fa4bd), rgb(0x6d84a2), rgb(0x637b9a), rgb(0x566f8f)]
    static let barDark: [UIColor] = [rgb(0x46566c), rgb(0x34425a), rgb(0x2c394d), rgb(0x232e3f)]
    static let barEdge = adaptive(rgb(0x3f5574), rgb(0x0f151d))
    static let barMid = adaptive(rgb(0x6d84a2), rgb(0x3f5170))

    static let linen = color(0xe6e8ec, 0x16181c)
    static let card = color(0xffffff, 0x24272d)
    static let cardEdge = color(0xb8bec8, 0x3a3f48)
    static let rowRule = color(0xe1e4e9, 0x33373e)
    static let ink = color(0x2b3138, 0xe9ecf0)
    static let inkSoft = color(0x5f6b7a, 0xa3adba)
    static let sectionInk = color(0x4c5868, 0x9ba6b4)
    static let link = color(0x2f5f9e, 0x80b3f5)
    static let ok = color(0x2f7a3e, 0x5cc26f)
    static let warn = color(0x9a5a00, 0xe5a445)
    static let bad = color(0xb0332b, 0xf26b5f)
    /// The one-pixel emboss under text on the linen: a highlight in light mode, a shadow in dark.
    static let emboss = Color(uiColor: adaptive(.white, UIColor.black.withAlphaComponent(0.6)))
    /// Chevrons and other quiet glyphs.
    static let chevron = color(0x999999, 0x6c727b)

    /// Bars and the tab bar, through UIKit appearance so native navigation keeps working
    /// (back swipe, large-title collapse, accessibility sizes).
    @MainActor static func installAppearance() {
        let bar = UINavigationBarAppearance()
        bar.configureWithOpaqueBackground()
        bar.backgroundImage = adaptiveImage(light: verticalGradient(barLight, stops: [0, 0.5, 0.5, 1]),
                                            dark: verticalGradient(barDark, stops: [0, 0.5, 0.5, 1]))
        bar.shadowColor = barEdge
        let titleShadow = NSShadow()
        titleShadow.shadowColor = UIColor.black.withAlphaComponent(0.4)
        titleShadow.shadowOffset = CGSize(width: 0, height: -1)
        bar.titleTextAttributes = [.foregroundColor: UIColor.white, .shadow: titleShadow,
                                   .font: UIFont.systemFont(ofSize: 18, weight: .bold)]
        bar.largeTitleTextAttributes = [.foregroundColor: UIColor.white, .shadow: titleShadow]
        let item = UIBarButtonItemAppearance()
        item.normal.titleTextAttributes = [.foregroundColor: UIColor.white, .shadow: titleShadow]
        bar.buttonAppearance = item
        bar.backButtonAppearance = item
        UINavigationBar.appearance().standardAppearance = bar
        UINavigationBar.appearance().scrollEdgeAppearance = bar
        UINavigationBar.appearance().compactAppearance = bar
        UINavigationBar.appearance().tintColor = .white

        let tab = UITabBarAppearance()
        tab.configureWithOpaqueBackground()
        tab.backgroundImage = verticalGradient([UIColor(white: 0.235, alpha: 1), UIColor(white: 0.122, alpha: 1)], stops: [0, 1])
        tab.shadowColor = UIColor(white: 0.07, alpha: 1)
        let selected = UIColor(red: 0.612, green: 0.769, blue: 1.0, alpha: 1)              // #9cc4ff
        let normal = UIColor(white: 0.72, alpha: 1)
        for layout in [tab.stackedLayoutAppearance, tab.inlineLayoutAppearance, tab.compactInlineLayoutAppearance] {
            layout.selected.iconColor = selected
            layout.selected.titleTextAttributes = [.foregroundColor: UIColor.white]
            layout.normal.iconColor = normal
            layout.normal.titleTextAttributes = [.foregroundColor: normal]
        }
        UITabBar.appearance().standardAppearance = tab
        UITabBar.appearance().scrollEdgeAppearance = tab

        UISegmentedControl.appearance().selectedSegmentTintColor = barMid
        UISegmentedControl.appearance().setTitleTextAttributes([.foregroundColor: UIColor.white], for: .selected)
    }

    /// The linen weave as a 3x3-point tile: the ground color, a light hairline along the top and
    /// a dark one down the left, drawn in that order (the vertical line on top).
    @MainActor static func linenTile(dark: Bool) -> UIImage {
        if let tile = linenTiles[dark] { return tile }
        let size = CGSize(width: 3, height: 3)
        let tile = UIGraphicsImageRenderer(size: size).image { ctx in
            (dark ? rgb(0x16181c) : rgb(0xe6e8ec)).setFill()
            ctx.fill(CGRect(origin: .zero, size: size))
            UIColor.white.withAlphaComponent(dark ? 0.025 : 0.35).setFill()
            ctx.cgContext.fill(CGRect(x: 0, y: 0, width: 3, height: 1))
            UIColor.black.withAlphaComponent(dark ? 0.18 : 0.025).setFill()
            ctx.cgContext.fill(CGRect(x: 0, y: 0, width: 1, height: 3))
        }
        linenTiles[dark] = tile
        return tile
    }
    @MainActor private static var linenTiles: [Bool: UIImage] = [:]

    /// One image with a light and a dark version; UIKit picks the one for the current appearance
    /// and switches when it changes.
    static func adaptiveImage(light: UIImage, dark: UIImage) -> UIImage {
        let asset = UIImageAsset()
        asset.register(light, with: UITraitCollection(userInterfaceStyle: .light))
        asset.register(dark, with: UITraitCollection(userInterfaceStyle: .dark))
        return asset.image(with: UITraitCollection(userInterfaceStyle: .light))
    }

    /// A 1-pt-wide gradient strip; UIKit stretches it across the bar.
    static func verticalGradient(_ colors: [UIColor], stops: [CGFloat]) -> UIImage {
        let size = CGSize(width: 1, height: 64)
        return UIGraphicsImageRenderer(size: size).image { ctx in
            let cg = colors.map(\.cgColor) as CFArray
            guard let g = CGGradient(colorsSpace: CGColorSpaceCreateDeviceRGB(), colors: cg, locations: stops) else { return }
            ctx.cgContext.drawLinearGradient(g, start: .zero, end: CGPoint(x: 0, y: size.height), options: [])
        }.resizableImage(withCapInsets: .zero, resizingMode: .stretch)
    }
}

/// The quiet linen ground: two faint hairline weaves over a light grey.
struct LinenBackground: View {
    @Environment(\.colorScheme) private var scheme
    var body: some View {
        // One 3-point tile, repeated: the same weave as drawing every hairline, without
        // hundreds of fills on each redraw.
        Rectangle()
            .fill(ImagePaint(image: Image(uiImage: Gloss.linenTile(dark: scheme == .dark)), scale: 1))
            .ignoresSafeArea()
            .accessibilityHidden(true)
    }
}

/// Glossy pill buttons: a light top half over a darker bottom half, an inner highlight and
/// an embossed label. `.green` is the one "go" action on a screen (Play).
struct GlossButtonStyle: ButtonStyle {
    enum Kind { case green, blue, plain }
    @Environment(\.colorScheme) private var scheme
    var kind: Kind = .blue
    var height: CGFloat = 50

    private var colors: (top: Color, mid1: Color, mid2: Color, bottom: Color, edge: Color, text: Color) {
        switch kind {
        case .green:
            return (Color(red: 0.471, green: 0.776, blue: 0.427), Color(red: 0.247, green: 0.604, blue: 0.227),
                    Color(red: 0.204, green: 0.545, blue: 0.188), Color(red: 0.184, green: 0.498, blue: 0.173),
                    Color(red: 0.173, green: 0.420, blue: 0.184), .white)
        case .blue:
            return (Color(red: 0.498, green: 0.588, blue: 0.702), Color(red: 0.420, green: 0.518, blue: 0.643),
                    Color(red: 0.373, green: 0.471, blue: 0.600), Color(red: 0.353, green: 0.451, blue: 0.576),
                    Color(red: 0.235, green: 0.318, blue: 0.439), .white)
        case .plain where scheme == .dark:
            return (Color(white: 0.33), Color(white: 0.27), Color(white: 0.23), Color(white: 0.20),
                    Color(white: 0.12), Gloss.ink)
        case .plain:
            return (Color(white: 0.99), Color(white: 0.95), Color(white: 0.91), Color(white: 0.87),
                    Gloss.cardEdge, Gloss.ink)
        }
    }

    func makeBody(configuration: Configuration) -> some View {
        let c = colors
        return configuration.label
            .font(.system(size: kind == .green ? 18 : 15, weight: .bold))
            .foregroundStyle(c.text)
            .shadow(color: kind == .plain ? Gloss.emboss : .black.opacity(0.35), radius: 0, x: 0, y: kind == .plain ? 1 : -1)
            .frame(maxWidth: .infinity, minHeight: height)
            .background {
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(LinearGradient(stops: [.init(color: c.top, location: 0), .init(color: c.mid1, location: 0.5),
                                                 .init(color: c.mid2, location: 0.5), .init(color: c.bottom, location: 1)],
                                         startPoint: .top, endPoint: .bottom))
                    .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(c.edge, lineWidth: 1))
                    .overlay(alignment: .top) {
                        RoundedRectangle(cornerRadius: 10, style: .continuous)
                            .strokeBorder(Color.white.opacity(0.45), lineWidth: 1)
                            .mask(LinearGradient(colors: [.white, .clear], startPoint: .top, endPoint: .center))
                    }
                    .shadow(color: .black.opacity(0.25), radius: 1, x: 0, y: 1)
            }
            .opacity(configuration.isPressed ? 0.82 : 1)
            .contentShape(.rect)
    }
}

/// A section label over a card, embossed against the linen.
struct GlossSectionLabel: View {
    let text: String
    init(_ text: String) { self.text = text }
    var body: some View {
        Text(text)
            .font(.system(size: 13, weight: .semibold))
            .foregroundStyle(Gloss.sectionInk)
            .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 20)
            .padding(.top, 14)
            .padding(.bottom, 6)
            .accessibilityAddTraits(.isHeader)
    }
}

/// A white grouped card: rounded, hairline border, rows separated by thin rules.
struct GlossCard<Content: View>: View {
    @ViewBuilder var content: Content
    var body: some View {
        VStack(spacing: 0) { content }
            .background(Gloss.card, in: .rect(cornerRadius: 10, style: .continuous))
            .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Gloss.cardEdge, lineWidth: 1))
            .padding(.horizontal, 12)
    }
}

/// A rule between card rows.
struct GlossRule: View {
    var body: some View { Rectangle().fill(Gloss.rowRule).frame(height: 1) }
}

/// An app icon with the rounded-tile frame; a glossy initials tile when the game has none.
struct GlossIcon: View {
    let path: String?
    let title: String
    var size: CGFloat = 48
    /// The icon once decoded off the main thread; until then the initials tile shows.
    @State private var loaded: UIImage?

    private var initials: String {
        let words = title.split(whereSeparator: { !$0.isLetter && !$0.isNumber })
        let letters = words.prefix(2).compactMap(\.first)
        return letters.isEmpty ? "?" : String(letters).uppercased()
    }

    /// A stable tint per title, from a short list of muted hues.
    private var tint: (Color, Color) {
        let hues: [(Color, Color)] = [
            (Color(red: 0.357, green: 0.561, blue: 0.839), Color(red: 0.173, green: 0.369, blue: 0.659)),
            (Color(red: 0.886, green: 0.404, blue: 0.357), Color(red: 0.659, green: 0.208, blue: 0.169)),
            (Color(red: 0.420, green: 0.659, blue: 0.396), Color(red: 0.227, green: 0.443, blue: 0.212)),
            (Color(red: 0.541, green: 0.416, blue: 0.353), Color(red: 0.302, green: 0.204, blue: 0.157)),
            (Color(red: 0.580, green: 0.478, blue: 0.780), Color(red: 0.365, green: 0.275, blue: 0.569)),
        ]
        let sum = title.unicodeScalars.reduce(0) { ($0 &* 31 &+ Int($1.value)) & 0x7fffffff }
        return hues[sum % hues.count]
    }

    var body: some View {
        let radius = size * 0.23
        Group {
            if let image = loaded ?? path.flatMap(AppIcon.cached) {
                Image(uiImage: image).resizable().scaledToFill()
            } else {
                ZStack {
                    LinearGradient(colors: [tint.0, tint.1], startPoint: .top, endPoint: .bottom)
                    Text(initials)
                        .font(.system(size: size * 0.36, weight: .bold))
                        .foregroundStyle(.white)
                        .shadow(color: .black.opacity(0.3), radius: 0, x: 0, y: -1)
                }
            }
        }
        .frame(width: size, height: size)
        .clipShape(.rect(cornerRadius: radius, style: .continuous))
        .overlay(alignment: .top) {
            // The old icon gloss: a soft highlight over the top half.
            RoundedRectangle(cornerRadius: radius, style: .continuous)
                .fill(LinearGradient(colors: [.white.opacity(0.28), .white.opacity(0.04)], startPoint: .top, endPoint: .center))
                .frame(height: size / 2)
                .clipShape(.rect(topLeadingRadius: radius, topTrailingRadius: radius))
                .allowsHitTesting(false)
        }
        .shadow(color: .black.opacity(0.35), radius: 1.5, x: 0, y: 1)
        .accessibilityHidden(true)
        .task(id: path) {
            guard let path, AppIcon.cached(path) == nil else { return }
            loaded = await Task.detached(priority: .userInitiated) { AppIcon.load(path) }.value
        }
    }
}

/// A switch row with a one-line explanation under its title.
struct GlossToggleRow: View {
    let title: String
    let hint: String
    @Binding var isOn: Bool
    var body: some View {
        Toggle(isOn: $isOn) {
            VStack(alignment: .leading, spacing: 2) {
                Text(title).font(.system(size: 15, weight: .semibold)).foregroundStyle(Gloss.ink)
                Text(hint).font(.system(size: 12)).foregroundStyle(Gloss.inkSoft).fixedSize(horizontal: false, vertical: true)
            }
        }
        .toggleStyle(GlossSwitchStyle())
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .frame(minHeight: 60)
    }
}

/// A row with an icon, a title, an optional explanation and a chevron. The label of a button or a
/// navigation link.
struct GlossLinkLabel: View {
    let title: String
    let systemImage: String
    var detail: String? = nil
    var tint: Color = Gloss.link
    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: systemImage).font(.system(size: 16, weight: .semibold)).foregroundStyle(tint).frame(width: 24)
            VStack(alignment: .leading, spacing: 2) {
                Text(title).font(.system(size: 15, weight: .medium)).foregroundStyle(tint == Gloss.link ? Gloss.ink : tint)
                if let detail {
                    Text(detail).font(.system(size: 12)).foregroundStyle(Gloss.inkSoft).multilineTextAlignment(.leading)
                }
            }
            Spacer()
            Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold)).foregroundStyle(Gloss.chevron)
                .accessibilityHidden(true)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 8)
        .frame(minHeight: 48)
        .contentShape(.rect)
    }
}

/// A tappable `GlossLinkLabel`.
struct GlossLinkRow: View {
    let title: String
    let systemImage: String
    var detail: String? = nil
    var tint: Color = Gloss.link
    let action: () -> Void
    var body: some View {
        Button(action: action) { GlossLinkLabel(title: title, systemImage: systemImage, detail: detail, tint: tint) }
            .buttonStyle(.plain)
    }
}

/// A line of explanation under a card or a button.
struct GlossFootnote: View {
    let text: String
    init(_ text: String) { self.text = text }
    var body: some View {
        Text(text)
            .font(.system(size: 12)).foregroundStyle(Gloss.inkSoft)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 24).padding(.top, 6)
    }
}

/// Native grouped lists and forms on the linen ground.
extension View {
    func glossList() -> some View {
        scrollContentBackground(.hidden).background(LinenBackground())
    }
}

/// The iPhone OS 6 switch: a capsule that reads ON (blue) or OFF (grey), with a round knob.
struct GlossSwitchStyle: ToggleStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 12) {
            configuration.label
            Spacer(minLength: 8)
            GlossSwitch(isOn: configuration.isOn) { configuration.isOn.toggle() }
        }
        .contentShape(.rect)
        .accessibilityElement(children: .combine)
        .accessibilityAddTraits(.isToggle)
        .accessibilityValue(configuration.isOn ? "On" : "Off")
        .accessibilityAction { configuration.isOn.toggle() }
    }
}

private struct GlossSwitch: View {
    let isOn: Bool
    let toggle: () -> Void
    @Environment(\.colorScheme) private var scheme
    @Environment(\.isEnabled) private var isEnabled

    private var track: LinearGradient {
        if isOn {
            return LinearGradient(colors: [Color(red: 0.122, green: 0.384, blue: 0.788), Color(red: 0.298, green: 0.545, blue: 0.918)],
                                  startPoint: .top, endPoint: .bottom)
        }
        return scheme == .dark
            ? LinearGradient(colors: [Color(white: 0.22), Color(white: 0.33)], startPoint: .top, endPoint: .bottom)
            : LinearGradient(colors: [Color(white: 0.89), Color(white: 0.98)], startPoint: .top, endPoint: .bottom)
    }

    var body: some View {
        Button {
            withAnimation(.easeOut(duration: 0.15)) { toggle() }
        } label: {
            ZStack(alignment: isOn ? .trailing : .leading) {
                Capsule()
                    .fill(track)
                    .overlay(Capsule().strokeBorder(.black.opacity(0.3), lineWidth: 1))
                    .overlay(alignment: isOn ? .leading : .trailing) {
                        Text(isOn ? "ON" : "OFF")
                            .font(.system(size: 14, weight: .heavy))
                            .foregroundStyle(isOn ? Color.white : (scheme == .dark ? Color(white: 0.75) : Color(white: 0.42)))
                            .shadow(color: isOn ? .black.opacity(0.3) : Gloss.emboss, radius: 0, x: 0, y: isOn ? -1 : 1)
                            .padding(.horizontal, isOn ? 12 : 9)
                    }
                Circle()
                    .fill(LinearGradient(colors: [.white, Color(white: 0.89)], startPoint: .top, endPoint: .bottom))
                    .overlay(Circle().strokeBorder(.black.opacity(0.28), lineWidth: 1))
                    .shadow(color: .black.opacity(0.3), radius: 1, x: 0, y: 1)
                    .frame(width: 29, height: 29)
            }
            .frame(width: 79, height: 29)
            .opacity(isEnabled ? 1 : 0.5)
        }
        .buttonStyle(.plain)
    }
}

/// A short status in a tinted capsule ("Ready", "Encrypted", ...).
struct GlossStatusPill: View {
    let text: String
    let color: Color
    var body: some View {
        HStack(spacing: 5) {
            Circle().fill(color).frame(width: 7, height: 7)
            Text(text).font(.system(size: 11, weight: .bold)).foregroundStyle(color)
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 3)
        .background(color.opacity(0.12), in: .capsule)
        .overlay(Capsule().strokeBorder(color.opacity(0.4), lineWidth: 1))
    }
}
