import SwiftUI
import UIKit

/// The look of iPhone OS 6, drawn anew: glossy bars (GlossBars.swift), pinstripes, linen, felt, wood and leather
/// (GlossGround.swift), white cards with bold names, and one glossy colour for what to do next.
///
/// Every color has a light and a dark version and follows the phone's appearance
/// (Settings → Display & Brightness): dark mode is slate bars over charcoal pinstripes with
/// dark cards and light text, so nothing is ever dark-on-dark or light-on-light.
enum Gloss {
    /// A color that resolves for the current appearance.
    static func adaptive(_ light: UIColor, _ dark: UIColor) -> UIColor {
        UIColor { $0.userInterfaceStyle == .dark ? dark : light }
    }
    static func rgb(_ hex: UInt32) -> UIColor {
        UIColor(red: CGFloat((hex >> 16) & 0xff) / 255, green: CGFloat((hex >> 8) & 0xff) / 255,
                blue: CGFloat(hex & 0xff) / 255, alpha: 1)
    }
    private static func color(_ light: UInt32, _ dark: UInt32) -> Color {
        Color(uiColor: adaptive(rgb(light), rgb(dark)))
    }

    static let card = color(0xffffff, 0x262a31)
    static let cardEdge = color(0xa6abb3, 0x05070a)
    static let rowRule = color(0xd6d9de, 0x363b44)
    static let ink = color(0x22272e, 0xe9ecf0)
    static let inkSoft = color(0x5f6b7a, 0xa3adba)
    /// Words on the ground itself, outside of a card.
    static let groundInk = color(Surface.Ink.day, Surface.Ink.night)
    static let groundWarn = color(Surface.Ink.dayWarning, Surface.Ink.nightWarning)
    static let link = color(0x2f5f9e, 0x80b3f5)
    /// What a row is set to.
    static let value = color(0x385487, 0x8fb4ee)
    static let ok = color(0x2f7a3e, 0x5cc26f)
    static let warn = color(0x9a5a00, 0xe5a445)
    static let bad = color(0xb0332b, 0xf26b5f)
    /// The one-pixel edge under words on the ground: a highlight in light mode, a shadow in dark.
    static let emboss = Color(uiColor: adaptive(UIColor.white.withAlphaComponent(0.85), UIColor.black.withAlphaComponent(0.65)))
    /// Chevrons and other quiet glyphs.
    static let chevron = color(0x858b94, 0x6c727b)
}

/// The type of that time. It is on every iPhone.
extension UIFont {
    static func old(_ size: CGFloat, bold: Bool = false) -> UIFont {
        UIFont(name: bold ? "HelveticaNeue-Bold" : "HelveticaNeue", size: size) ?? .systemFont(ofSize: size, weight: bold ? .bold : .regular)
    }
}
extension Font {
    private static func face(_ weight: Weight) -> String {
        switch weight {
        case .semibold, .bold, .heavy, .black: "HelveticaNeue-Bold"
        case .medium: "HelveticaNeue-Medium"
        default: "HelveticaNeue"
        }
    }
    /// It grows with the text size that the player has chosen for the phone.
    static func old(_ size: CGFloat, _ weight: Weight = .regular) -> Font { custom(face(weight), size: size, relativeTo: size < 15 ? .footnote : .body) }
    /// It doesn't: for places with no room for more.
    static func old(fixed size: CGFloat, _ weight: Weight = .regular) -> Font { custom(face(weight), fixedSize: size) }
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
            .font(.old(kind == .green ? 19 : 15, .bold))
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

/// A section label over a card, pressed into the ground.
struct GlossSectionLabel: View {
    let text: String
    init(_ text: String) { self.text = text }
    var body: some View {
        Text(text)
            .font(.old(17, .bold))
            .foregroundStyle(Gloss.groundInk)
            .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 20)
            .padding(.top, 18)
            .padding(.bottom, 7)
            .accessibilityAddTraits(.isHeader)
    }
}

/// A white grouped card: rounded, hairline border, rows separated by thin rules.
struct GlossCard<Content: View>: View {
    @ViewBuilder var content: Content
    var body: some View {
        VStack(spacing: 0) { content }
            .background {
                RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Gloss.card)
                    .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
            }
            .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Gloss.cardEdge, lineWidth: 1))
            .padding(.horizontal, 10)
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
                        .font(.old(fixed: size * 0.36, .bold))
                        .foregroundStyle(.white)
                        .shadow(color: .black.opacity(0.3), radius: 0, x: 0, y: -1)
                }
            }
        }
        .frame(width: size, height: size)
        .clipShape(.rect(cornerRadius: radius, style: .continuous))
        .overlay {
            // The old shine: the edge of a large ball of light that lies over the upper half.
            Ellipse()
                .fill(LinearGradient(colors: [.white.opacity(0.62), .white.opacity(0.10)], startPoint: .center, endPoint: .bottom))
                .frame(width: size * 1.8, height: size * 1.5)
                .offset(y: -size * 0.78)
                .allowsHitTesting(false)
        }
        .overlay {
            RoundedRectangle(cornerRadius: radius, style: .continuous)
                .strokeBorder(LinearGradient(colors: [.white.opacity(0.55), .clear], startPoint: .top, endPoint: .center), lineWidth: 1)
        }
        .clipShape(.rect(cornerRadius: radius, style: .continuous))
        .shadow(color: .black.opacity(0.5), radius: size * 0.035, x: 0, y: size * 0.03)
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
                Text(title).font(.old(16, .bold)).foregroundStyle(Gloss.ink)
                Text(hint).font(.old(13)).foregroundStyle(Gloss.inkSoft).fixedSize(horizontal: false, vertical: true)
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
                Text(title).font(.old(16, .bold)).foregroundStyle(tint == Gloss.link ? Gloss.ink : tint)
                if let detail {
                    Text(detail).font(.old(13)).foregroundStyle(Gloss.inkSoft).multilineTextAlignment(.leading)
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

/// A row with one choice out of several. iOS measures the words of its own such rows with other type, and cuts some of them
/// in the middle though there is room.
struct GlossChoiceRow<Choice: Hashable, Choices: View>: View {
    let title: String
    let shown: String
    var symbol: String? = nil
    @Binding var choice: Choice
    @ViewBuilder let choices: Choices
    var body: some View {
        Menu {
            Picker(title, selection: $choice) { choices }
        } label: {
            HStack(spacing: 4) {
                Text(title).foregroundStyle(Gloss.ink)
                Spacer(minLength: 12)
                Group {
                    if let symbol { Image(systemName: symbol) }
                    Text(shown).multilineTextAlignment(.trailing)
                    Image(systemName: "chevron.up.chevron.down").font(.caption)
                }
                .font(.old(17)).foregroundStyle(Gloss.link)
            }
            .contentShape(.rect)
        }
        .accessibilityLabel(title).accessibilityValue(shown)
    }
}

/// A line of explanation under a card or a button.
struct GlossFootnote: View {
    let text: String
    init(_ text: String) { self.text = text }
    var body: some View {
        Text(text)
            .font(.old(14)).foregroundStyle(Gloss.groundInk)
            .shadow(color: Gloss.emboss, radius: 0, x: 0, y: 1)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 22).padding(.top, 7)
    }
}

/// The iPhone OS 6 switch: a capsule that reads ON (blue) or OFF (grey), with a round knob.
struct GlossSwitchStyle: ToggleStyle {
    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 12) {
            configuration.label
            Spacer(minLength: 8)
            GlossSwitch(isOn: configuration.isOn) { configuration.isOn.toggle() }.accessibilityHidden(true)   // the row says it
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
                            .font(.old(fixed: 15, .bold))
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
            Text(text).font(.old(fixed: 11, .bold)).foregroundStyle(color)
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 3)
        .background(Gloss.card, in: .capsule)
        .overlay(Capsule().strokeBorder(color.opacity(0.4), lineWidth: 1))
    }
}
