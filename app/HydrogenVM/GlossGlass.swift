import SwiftUI

/// What lies over a running game: the dark blue glass of that time's messages, with a white edge and a shine over its upper
/// part. There is no blur in it: the game behind it changes all the time, and the chip that blurs it is the one that draws it.
private struct GlassBack: View {
    let radius: CGFloat

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: radius, style: .continuous)
        shape
            .fill(LinearGradient(colors: [Color(red: 0.09, green: 0.15, blue: 0.30, opacity: 0.90), Color(red: 0.04, green: 0.08, blue: 0.19, opacity: 0.90)], startPoint: .top, endPoint: .bottom))
            .overlay {
                GeometryReader { space in
                    // The lower edge of a wide ball of light.
                    Ellipse()
                        .fill(LinearGradient(colors: [.white.opacity(0.34), .white.opacity(0.10)], startPoint: .center, endPoint: .bottom))
                        .frame(width: space.size.width * 1.5, height: min(space.size.height, 68))
                        .position(x: space.size.width / 2, y: 0)
                }
                .clipShape(shape)
            }
            .overlay { shape.strokeBorder(.white.opacity(0.72), lineWidth: 1.5) }
            .shadow(color: .black.opacity(0.55), radius: 7, x: 0, y: 4)
            .accessibilityHidden(true)
    }
}

/// The buttons on that glass, and small ones on cards and lists.
struct GlassButtonStyle: ButtonStyle {
    enum Kind { case plain, main, go, stop, danger, white }
    var kind = Kind.plain
    var height: CGFloat = 32
    var radius: CGFloat = 6
    var isWide = false
    @Environment(\.isEnabled) private var isEnabled

    static func shades(_ kind: Kind) -> [Color] {
        func solid(_ all: [UInt32]) -> [Color] { all.map { Color(uiColor: Gloss.rgb($0)) } }
        return switch kind {
        case .plain: [0.40, 0.24, 0.13, 0.19].map { Color.white.opacity($0) }
        case .main: solid([0x86adf0, 0x3f78e2, 0x2463de, 0x2d6fe8])
        case .go: solid([0x7cc272, 0x35852f, 0x2a7527, 0x2f7d2c])
        case .stop: solid([0xdd9650, 0xb5640e, 0x9f5203, 0xae5e0a])
        case .danger: solid([0xe06a5f, 0xb8342a, 0xa3271e, 0xaf2e24])
        case .white: solid([0xffffff, 0xf1f3f6, 0xdfe3e9, 0xe9ecf1])
        }
    }

    func makeBody(configuration: Configuration) -> some View {
        let shape = RoundedRectangle(cornerRadius: radius, style: .continuous), isDark = kind == .white
        configuration.label
            .font(.old(13, .bold)).foregroundStyle(isDark ? Color(uiColor: Gloss.rgb(0x22272e)) : .white)
            .shadow(color: isDark ? .white.opacity(0.8) : .black.opacity(0.55), radius: 0, x: 0, y: isDark ? 1 : -1)
            .padding(.horizontal, 11).frame(minHeight: height).frame(maxWidth: isWide ? .infinity : nil)
            .background {
                shape.fill(Gloss.shine(Self.shades(kind)))
                    .overlay { shape.fill(.black.opacity(configuration.isPressed ? 0.35 : 0)) }
                    .overlay { shape.strokeBorder(.black.opacity(0.5), lineWidth: 1) }
                    .shadow(color: .white.opacity(0.18), radius: 0, x: 0, y: 1)
            }
            .opacity(isEnabled ? 1 : 0.45)
            .contentShape(.rect)
    }
}

/// A key of the number pad, like those of the old telephone.
struct GlassKeyStyle: ButtonStyle {
    let isNumber: Bool
    let height: CGFloat

    func makeBody(configuration: Configuration) -> some View {
        let shape = RoundedRectangle(cornerRadius: 7, style: .continuous)
        let colors: [UInt32] = configuration.isPressed ? [0x86adf0, 0x3f78e2, 0x2463de, 0x2d6fe8] : isNumber ? [0x66758e, 0x47566f, 0x3b4962, 0x34415a] : [0x434a57, 0x2d333d, 0x252a33, 0x20242c]
        configuration.label
            .font(.old(21, .bold)).foregroundStyle(.white)
            .shadow(color: .black.opacity(0.6), radius: 0, x: 0, y: -1)
            .frame(maxWidth: .infinity).frame(height: height)
            .background {
                shape.fill(Gloss.shine(colors.map { Color(uiColor: Gloss.rgb($0)) }))
                    .overlay { shape.strokeBorder(.black.opacity(0.6), lineWidth: 1) }
                    .shadow(color: .white.opacity(0.16), radius: 0, x: 0, y: 1)
            }
            .contentShape(.rect)
    }
}

/// The bar of a page that lies over the game: its name in the middle, buttons at the ends.
struct GlassBar<Leading: View, Trailing: View>: View {
    let title: String
    @ViewBuilder let leading: Leading
    @ViewBuilder let trailing: Trailing

    var body: some View {
        BarLayout {
            HStack(spacing: 8) { leading }
            Text(title).font(.old(20, .bold)).lineLimit(1).minimumScaleFactor(0.7).foregroundStyle(.white)
                .shadow(color: .black.opacity(0.6), radius: 0, x: 0, y: -1)
                .accessibilityAddTraits(.isHeader)
            HStack(spacing: 8) { trailing }
        }
        .padding(.horizontal, 8).frame(height: 44)
        .background { Gloss.shine(GlossBars.nightShades) }
        .overlay(alignment: .bottom) { Rectangle().fill(.black.opacity(0.75)).frame(height: 1) }
        .background(GlossBars.nightShades[0], ignoresSafeAreaEdges: .top)
    }
}

/// The name of a page is in the middle where it fits there, and else as near to it as the buttons let it be.
private struct BarLayout: Layout {
    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize { CGSize(width: proposal.width ?? 320, height: 44) }
    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        guard subviews.count == 3 else { return }
        let start = subviews[0].sizeThatFits(.unspecified).width, end = subviews[2].sizeThatFits(.unspecified).width
        let from = bounds.minX + (start > 0 ? start + 8 : 0), to = bounds.maxX - (end > 0 ? end + 8 : 0), room = ProposedViewSize(width: max(to - from, 0), height: 44)
        let width = min(subviews[1].sizeThatFits(room).width, max(to - from, 0))
        subviews[0].place(at: CGPoint(x: bounds.minX, y: bounds.midY), anchor: .leading, proposal: .unspecified)
        subviews[1].place(at: CGPoint(x: max(min(bounds.midX - width / 2, to - width), from), y: bounds.midY), anchor: .leading, proposal: room)
        subviews[2].place(at: CGPoint(x: bounds.maxX, y: bounds.midY), anchor: .trailing, proposal: .unspecified)
    }
}

extension Gloss {
    /// Four shades, from the top to the middle and, with a step between them, on to the bottom.
    static func shine(_ shades: [Color]) -> LinearGradient {
        LinearGradient(stops: zip(shades, [0, 0.5, 0.5, 1] as [CGFloat]).map { Gradient.Stop(color: $0, location: $1) }, startPoint: .top, endPoint: .bottom)
    }
}

extension View {
    /// Puts it on the glass.
    func glass(radius: CGFloat = 16) -> some View { background { GlassBack(radius: radius) } }

    /// A button on the glass. `.white`: on a card.
    func glassButton(_ kind: GlassButtonStyle.Kind = .plain, height: CGFloat = 32, isWide: Bool = false) -> some View {
        buttonStyle(GlassButtonStyle(kind: kind, height: height, isWide: isWide))
    }

    /// One of several to choose from.
    func glassChip(isOn: Bool) -> some View { buttonStyle(GlassButtonStyle(kind: isOn ? .white : .plain, height: 32, radius: 16)) }

    /// The dark pinstripes under a page's controls.
    func nightGround() -> some View { background { GroundView().environment(\.colorScheme, .dark) } }
}
