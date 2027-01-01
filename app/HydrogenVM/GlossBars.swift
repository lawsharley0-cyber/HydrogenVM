import SwiftUI
import UIKit

/// The bars at the top and at the bottom, drawn here and handed to UIKit, so that going back with a swipe, the titles and
/// VoiceOver work as they always do. `UIDesignRequiresCompatibility` in Info.plist keeps iOS from laying its glass over them.
@MainActor
enum GlossBars {
    /// A search bar under the title is a shade paler than the bar itself.
    nonisolated static func searchBar(dark: Bool) -> [Color] {
        dark ? [Color(red: 0.24, green: 0.29, blue: 0.37), Color(red: 0.16, green: 0.20, blue: 0.27)]
             : [Color(red: 0.76, green: 0.80, blue: 0.86), Color(red: 0.63, green: 0.69, blue: 0.77)]
    }

    private struct Tone { let top, middle, lower, bottom: UInt32 }
    private static let day = Tone(top: 0xa9b8cc, middle: 0x8398b4, lower: 0x778dab, bottom: 0x5f7898)
    private static let night = Tone(top: 0x4b5a70, middle: 0x36445a, lower: 0x2f3c50, bottom: 0x242f40)
    /// The dark bar's, for the pages over a game (GlossGlass.swift).
    static let nightShades = [night.top, night.middle, night.lower, night.bottom].map { Color(uiColor: Gloss.rgb($0)) }
    static let dayShades = [day.top, day.middle, day.lower, day.bottom].map { Color(uiColor: Gloss.rgb($0)) }

    /// For every bar from now on, and for those that are on the screen.
    static func install(dark: Bool, holo: Bool = false) {
        let top = holo ? actionBar() : topBar(dark ? night : day), bottom = tabBar()
        let bars = UINavigationBar.appearance(), tabs = UITabBar.appearance()
        // The bar is dark, so the clock above it is white.
        bars.barStyle = .black
        bars.tintColor = .white
        bars.standardAppearance = top.standard
        bars.scrollEdgeAppearance = top.standard
        bars.compactAppearance = top.compact
        bars.compactScrollEdgeAppearance = top.compact
        tabs.standardAppearance = bottom
        tabs.scrollEdgeAppearance = bottom
        installSegments()
        // The editors' search fields are iOS's own, and grey on this blue without a ground of their own.
        UITextField.appearance(whenContainedInInstancesOf: [UISearchBar.self]).backgroundColor = UIColor { $0.userInterfaceStyle == .dark ? UIColor(white: 0, alpha: 0.35) : UIColor(white: 1, alpha: 0.85) }
        for case let scene as UIWindowScene in UIApplication.shared.connectedScenes {
            for window in scene.windows { apply(top.standard, top.compact, bottom, in: window) }
        }
    }

    private static func apply(_ standard: UINavigationBarAppearance, _ compact: UINavigationBarAppearance, _ tabs: UITabBarAppearance, in view: UIView) {
        if let bar = view as? UINavigationBar {
            bar.standardAppearance = standard
            bar.scrollEdgeAppearance = standard
            bar.compactAppearance = compact
            bar.compactScrollEdgeAppearance = compact
        } else if let bar = view as? UITabBar {
            bar.standardAppearance = tabs
            bar.scrollEdgeAppearance = tabs
        } else {
            for part in view.subviews { apply(standard, compact, tabs, in: part) }
        }
    }

    // MARK: The parts

    private static func topBar(_ tone: Tone) -> (standard: UINavigationBarAppearance, compact: UINavigationBarAppearance) {
        let shadow = NSShadow()
        shadow.shadowColor = UIColor.black.withAlphaComponent(0.5)
        shadow.shadowOffset = CGSize(width: 0, height: -1)
        let back = UIBarButtonItemAppearance()
        back.configureWithDefault(for: .plain)
        for (state, pressed) in [(back.normal, false), (back.highlighted, true), (back.focused, false), (back.disabled, false)] {
            state.backgroundImage = backButton(pressed: pressed)
            state.titlePositionAdjustment = UIOffset(horizontal: 1, vertical: -1)
            state.titleTextAttributes = [.foregroundColor: UIColor.white, .shadow: shadow, .font: UIFont.old(13, bold: true)]
        }
        let item = UIBarButtonItemAppearance()
        item.normal.titleTextAttributes = [.foregroundColor: UIColor.white, .shadow: shadow, .font: UIFont.old(15, bold: true)]
        func appearance(height: CGFloat) -> UINavigationBarAppearance {
            let bar = UINavigationBarAppearance()
            bar.configureWithOpaqueBackground()
            // The gloss is as tall as the row with the title. What is above it, the clock's place, has the bar's first shade.
            bar.backgroundImage = picture(CGSize(width: 1, height: height + 1), fixed: UIEdgeInsets(top: 0, left: 0, bottom: height, right: 0)) { context, size in
                fill(context, CGRect(x: 0, y: 0, width: 1, height: 1), [(tone.top, 0), (tone.top, 1)])
                fill(context, CGRect(x: 0, y: 1, width: 1, height: size.height - 1), [(tone.top, 0), (tone.middle, 0.5), (tone.lower, 0.5), (tone.bottom, 1)])
            }
            bar.shadowImage = picture(CGSize(width: 1, height: 4), fixed: .zero) { context, _ in
                for (row, dark) in [0.75, 0.28, 0.14, 0.05].enumerated() {
                    context.setFillColor(UIColor.black.withAlphaComponent(dark).cgColor)
                    context.fill(CGRect(x: 0, y: row, width: 1, height: 1))
                }
            }.withRenderingMode(.alwaysOriginal)
            bar.titleTextAttributes = [.foregroundColor: UIColor.white, .shadow: shadow, .font: UIFont.old(20, bold: true)]
            bar.largeTitleTextAttributes = [.foregroundColor: UIColor.white, .shadow: shadow]
            bar.buttonAppearance = item
            bar.backButtonAppearance = back
            // The button itself is the arrow. A picture without a size would bring iOS's own back.
            let nothing = picture(CGSize(width: 1, height: 1), fixed: .zero) { _, _ in }.withRenderingMode(.alwaysOriginal)
            bar.setBackIndicatorImage(nothing, transitionMaskImage: nothing)
            return bar
        }
        return (appearance(height: 44), appearance(height: 32))
    }

    /// Android 4's: flat and dark, with a blue line under it, and a plain arrow to go back.
    private static func actionBar() -> (standard: UINavigationBarAppearance, compact: UINavigationBarAppearance) {
        let bar = UINavigationBarAppearance()
        bar.configureWithOpaqueBackground()
        bar.backgroundColor = Gloss.rgb(0x222222)
        bar.shadowImage = picture(CGSize(width: 1, height: 2), fixed: .zero) { context, size in
            fill(context, CGRect(origin: .zero, size: size), [(0x33b5e5, 0), (0x33b5e5, 1)])
        }.withRenderingMode(.alwaysOriginal)
        let words: [NSAttributedString.Key: Any] = [.foregroundColor: UIColor.white, .font: UIFont(name: "Roboto-Regular", size: 18) ?? .systemFont(ofSize: 18)]
        bar.titleTextAttributes = words
        bar.largeTitleTextAttributes = words
        let item = UIBarButtonItemAppearance(style: .plain)
        item.normal.titleTextAttributes = [.foregroundColor: UIColor.white, .font: UIFont(name: "Roboto-Light", size: 17) ?? .systemFont(ofSize: 17)]
        bar.buttonAppearance = item
        bar.backButtonAppearance = item
        let arrow = UIImage(systemName: "chevron.left", withConfiguration: UIImage.SymbolConfiguration(pointSize: 17, weight: .semibold))
        bar.setBackIndicatorImage(arrow, transitionMaskImage: arrow)
        return (bar, bar)
    }

    private static func tabBar() -> UITabBarAppearance {
        let bar = UITabBarAppearance()
        bar.configureWithOpaqueBackground()
        bar.backgroundImage = picture(CGSize(width: 1, height: 50), fixed: UIEdgeInsets(top: 49, left: 0, bottom: 0, right: 0)) { context, _ in
            fill(context, CGRect(x: 0, y: 0, width: 1, height: 50), [(0x000000, 0), (0x000000, 1)])
            fill(context, CGRect(x: 0, y: 1, width: 1, height: 1), [(0x5a5a5a, 0), (0x5a5a5a, 1)])
            fill(context, CGRect(x: 0, y: 2, width: 1, height: 23), [(0x464646, 0), (0x2a2a2a, 1)])
            fill(context, CGRect(x: 0, y: 25, width: 1, height: 24), [(0x141414, 0), (0x000000, 1)])
        }
        bar.shadowColor = nil
        bar.selectionIndicatorImage = picture(CGSize(width: 12, height: 45), fixed: UIEdgeInsets(top: 5, left: 5, bottom: 5, right: 5)) { context, size in
            context.setFillColor(UIColor.white.withAlphaComponent(0.16).cgColor)
            context.addPath(UIBezierPath(roundedRect: CGRect(origin: .zero, size: size), cornerRadius: 4).cgPath)
            context.fillPath()
        }
        let grey = UIColor(white: 0.62, alpha: 1)
        for layout in [bar.stackedLayoutAppearance, bar.inlineLayoutAppearance, bar.compactInlineLayoutAppearance] {
            layout.normal.iconColor = grey
            layout.normal.titleTextAttributes = [.foregroundColor: grey, .font: UIFont.old(10, bold: true)]
            layout.selected.iconColor = UIColor(red: 0.35, green: 0.68, blue: 0.98, alpha: 1)
            layout.selected.titleTextAttributes = [.foregroundColor: UIColor.white, .font: UIFont.old(10, bold: true)]
        }
        return bar
    }

    /// The icon of a tab: grey, or lit up in blue with the old half-moon shine while it is chosen.
    static func tabIcon(_ symbol: String, isChosen: Bool) -> UIImage {
        let shape = UIImage(systemName: symbol, withConfiguration: UIImage.SymbolConfiguration(pointSize: 22, weight: .bold)) ?? UIImage()
        let area = CGRect(origin: .zero, size: shape.size)
        return UIGraphicsImageRenderer(size: area.size).image { drawing in
            let context = drawing.cgContext
            if isChosen {
                fill(context, area, [(0xd4ecff, 0), (0x7cbcf6, 0.5), (0x2a86e6, 0.5), (0x63b4fb, 1)])
            } else {
                fill(context, area, [(0xb4b4b4, 0), (0x7c7c7c, 1)])
            }
            shape.withTintColor(.black).draw(in: area, blendMode: .destinationIn, alpha: 1)
        }.withRenderingMode(.alwaysOriginal)
    }

    static func installSegments() {
        let control = UISegmentedControl.appearance()
        for (state, isChosen) in [(UIControl.State.normal, false), (.selected, true), (.highlighted, true)] {
            control.setBackgroundImage(segment(isChosen: isChosen), for: state, barMetrics: .default)
            control.setTitleTextAttributes([.foregroundColor: isChosen ? UIColor.white : UIColor(red: 0.27, green: 0.32, blue: 0.40, alpha: 1),
                                            .font: UIFont.old(13, bold: true)], for: state)
        }
        let line = picture(CGSize(width: 1, height: 30), fixed: .zero) { context, size in
            context.setFillColor(UIColor(red: 0.33, green: 0.41, blue: 0.52, alpha: 1).cgColor)
            context.fill(CGRect(origin: .zero, size: size))
        }
        control.setDividerImage(line, forLeftSegmentState: .normal, rightSegmentState: .normal, barMetrics: .default)
    }

    private static func segment(isChosen: Bool) -> UIImage {
        picture(CGSize(width: 14, height: 30), fixed: UIEdgeInsets(top: 0, left: 6, bottom: 0, right: 6)) { context, size in
            let area = CGRect(origin: .zero, size: size)
            context.saveGState()
            context.addPath(UIBezierPath(roundedRect: area, cornerRadius: 5).cgPath)
            context.clip()
            fill(context, area, isChosen ? [(0x56719a, 0), (0x7f99bd, 1)] : [(0xfdfdfd, 0), (0xccd2da, 1)])
            context.restoreGState()
            context.setStrokeColor(UIColor(red: 0.33, green: 0.41, blue: 0.52, alpha: 1).cgColor)
            context.addPath(UIBezierPath(roundedRect: area.insetBy(dx: 0.5, dy: 0.5), cornerRadius: 4.5).cgPath)
            context.strokePath()
        }
    }

    /// An arrow to the left with the last page's name on it.
    private static func backButton(pressed: Bool) -> UIImage {
        picture(CGSize(width: 26, height: 30), fixed: UIEdgeInsets(top: 0, left: 15, bottom: 0, right: 8)) { context, size in
            let shape = UIBezierPath(), right = size.width - 0.5, low = size.height - 0.5, tip = 13.0, round = 4.5
            shape.move(to: CGPoint(x: 0.5, y: size.height / 2))
            shape.addLine(to: CGPoint(x: tip - 2, y: 1.6))
            shape.addQuadCurve(to: CGPoint(x: tip + 1.5, y: 0.5), controlPoint: CGPoint(x: tip - 0.8, y: 0.5))
            shape.addLine(to: CGPoint(x: right - round, y: 0.5))
            shape.addQuadCurve(to: CGPoint(x: right, y: 0.5 + round), controlPoint: CGPoint(x: right, y: 0.5))
            shape.addLine(to: CGPoint(x: right, y: low - round))
            shape.addQuadCurve(to: CGPoint(x: right - round, y: low), controlPoint: CGPoint(x: right, y: low))
            shape.addLine(to: CGPoint(x: tip + 1.5, y: low))
            shape.addQuadCurve(to: CGPoint(x: tip - 2, y: size.height - 1.6), controlPoint: CGPoint(x: tip - 0.8, y: low))
            shape.close()
            // It darkens the bar under it, so it fits a light and a dark one.
            context.saveGState()
            context.addPath(shape.cgPath)
            context.clip()
            let shades = GlossBarButtonStyle.shades(.plain, isPressed: pressed).map(\.cgColor) as CFArray
            if let ramp = CGGradient(colorsSpace: CGColorSpaceCreateDeviceRGB(), colors: shades, locations: [0, 0.5, 0.5, 1]) {
                context.drawLinearGradient(ramp, start: .zero, end: CGPoint(x: 0, y: size.height), options: [])
            }
            context.restoreGState()
            context.setStrokeColor(UIColor.black.withAlphaComponent(0.45).cgColor)
            context.setLineWidth(1)
            context.addPath(shape.cgPath)
            context.strokePath()
        }.withRenderingMode(.alwaysOriginal)
    }

    // MARK: Drawing

    /// `fixed`: the edges that keep their size when the picture is stretched.
    private static func picture(_ size: CGSize, fixed: UIEdgeInsets, _ draw: (CGContext, CGSize) -> Void) -> UIImage {
        UIGraphicsImageRenderer(size: size).image { draw($0.cgContext, size) }.resizableImage(withCapInsets: fixed, resizingMode: .stretch)
    }

    /// From top to bottom.
    private static func fill(_ context: CGContext, _ area: CGRect, _ stops: [(color: UInt32, at: CGFloat)]) {
        guard let ramp = CGGradient(colorsSpace: CGColorSpaceCreateDeviceRGB(), colors: stops.map { Gloss.rgb($0.color).cgColor } as CFArray, locations: stops.map { $0.at }) else { return }
        context.saveGState()
        context.clip(to: area)
        context.drawLinearGradient(ramp, start: CGPoint(x: 0, y: area.minY), end: CGPoint(x: 0, y: area.maxY), options: [])
        context.restoreGState()
    }
}

/// The buttons on a bar: small, a little darker than the bar, with a shine over the upper half. Blue for the one that finishes.
struct GlossBarButtonStyle: ButtonStyle {
    enum Kind { case plain, done }
    var kind = Kind.plain
    @Environment(\.isEnabled) private var isEnabled

    nonisolated static func shades(_ kind: Kind, isPressed: Bool) -> [UIColor] {
        let all: [(UInt32, CGFloat)] = kind == .done ? [(0x86adf0, 1), (0x3f78e2, 1), (0x2463de, 1), (0x2d6fe8, 1)] : [(0x2a4a7c, 0.30), (0x1c3f78, 0.55), (0x0f3270, 0.62), (0x1a4486, 0.55)]
        return all.map { hex, cover -> UIColor in
            let color = Gloss.rgb(hex).withAlphaComponent(cover)
            var red: CGFloat = 0, green: CGFloat = 0, blue: CGFloat = 0, alpha: CGFloat = 0
            guard isPressed, color.getRed(&red, green: &green, blue: &blue, alpha: &alpha) else { return color }
            return UIColor(red: red * 0.6, green: green * 0.6, blue: blue * 0.6, alpha: min(alpha + 0.2, 1))
        }
    }

    func makeBody(configuration: Configuration) -> some View {
        let shape = RoundedRectangle(cornerRadius: 5, style: .continuous)
        let places: [CGFloat] = [0, 0.5, 0.5, 1]
        let stops = zip(Self.shades(kind, isPressed: configuration.isPressed), places).map { Gradient.Stop(color: Color(uiColor: $0), location: $1) }
        configuration.label
            .font(.old(13, .bold)).foregroundStyle(.white).lineLimit(1)
            .shadow(color: .black.opacity(0.5), radius: 0, x: 0, y: -1)
            .padding(.horizontal, 10).frame(minWidth: 34, minHeight: 30)
            .background {
                shape.fill(LinearGradient(stops: stops, startPoint: .top, endPoint: .bottom))
                    .overlay { shape.strokeBorder(.black.opacity(0.45), lineWidth: 1) }
                    .shadow(color: .white.opacity(0.25), radius: 0, x: 0, y: 1)
            }
            .opacity(isEnabled ? 1 : 0.5)
            // The finger gets more room than the eye.
            .padding(.vertical, 7).contentShape(.rect)
    }
}

extension View {
    /// For a button on a bar.
    func barButton(_ kind: GlossBarButtonStyle.Kind = .plain) -> some View { buttonStyle(GlossBarButtonStyle(kind: kind)) }

    /// For a menu on a bar.
    func barMenu() -> some View { menuStyle(.button).buttonStyle(GlossBarButtonStyle()) }

    /// The bars change with light and dark mode, and with the phone that the app looks like.
    func glossBars() -> some View { modifier(BarsFollowMode()) }
}

/// The clock over these bars is white. Left to itself, iOS takes black for this blue, until a question darkens the screen.
extension UINavigationController {
    open override var preferredStatusBarStyle: UIStatusBarStyle { .lightContent }
}

extension View {
    /// The way back to this page says its name, and so does the one from it. iOS 26 leaves only an arrow, except for pages that name it themselves.
    func backName() -> some View { background { BackName().frame(width: 0, height: 0).accessibilityHidden(true) } }
}

private struct BackName: UIViewControllerRepresentable {
    func makeUIViewController(context: Context) -> Finder { Finder() }
    func updateUIViewController(_ finder: Finder, context: Context) { finder.name() }

    final class Finder: UIViewController {
        override func viewWillAppear(_ animated: Bool) {
            super.viewWillAppear(animated)
            name()
        }

        override func viewDidAppear(_ animated: Bool) {
            super.viewDidAppear(animated)
            name()
        }

        func name() {
            for page in navigationController?.viewControllers ?? [] {
                guard let title = page.navigationItem.title, !title.isEmpty, page.navigationItem.backBarButtonItem?.title != title else { continue }
                let back = UIBarButtonItem(title: title, style: .plain, target: nil, action: nil)
                back.accessibilityIdentifier = "BackButton"
                page.navigationItem.backBarButtonItem = back
            }
        }
    }
}

private struct BarsFollowMode: ViewModifier {
    @Environment(\.colorScheme) private var scheme
    @Environment(\.androidAppearance) private var holo
    func body(content: Content) -> some View {
        content.onChange(of: [scheme == .dark, holo], initial: true) { GlossBars.install(dark: scheme == .dark, holo: holo) }
    }
}
