import SwiftUI
import UIKit

/// The old phone around the game's picture. Where everything is, OldPhoneLook decides. It is a phone of our own: no name, and
/// a round button that pauses the game.
struct OldPhoneView: View {
    let phone: OldPhoneLook
    let isPaused: Bool
    let press: () -> Void

    var body: some View {
        ZStack {
            RoundedRectangle(cornerRadius: phone.corner)
                .fill(LinearGradient(colors: [Color(white: 0.13), Color(white: 0.05)], startPoint: .topLeading, endPoint: .bottomTrailing))
                .overlay {
                    RoundedRectangle(cornerRadius: phone.corner)
                        .strokeBorder(LinearGradient(colors: [Color(white: 0.92), Color(white: 0.55), Color(white: 0.8)], startPoint: .topLeading, endPoint: .bottomTrailing),
                                      lineWidth: 3.5)
                }
                .place(phone.body)
            Capsule()
                .fill(Color(white: 0.02))
                .overlay(Capsule().strokeBorder(Color(white: 0.28), lineWidth: 1))
                .place(phone.earpiece)
            Rectangle()
                .fill(.black)
                .place(phone.screen.insetBy(dx: -2, dy: -2))
        }
        .accessibilityHidden(true)
        Button(action: press) {
            Circle()
                .fill(LinearGradient(colors: [Color(white: 0.03), Color(white: 0.16)], startPoint: .top, endPoint: .bottom))
                .overlay(Circle().strokeBorder(Color(white: 0.3), lineWidth: 1))
                .overlay {
                    Image(systemName: isPaused ? "play.fill" : "pause.fill")
                        .font(.system(size: phone.button.width * 0.26, weight: .bold))
                        .foregroundStyle(Color(white: isPaused ? 0.85 : 0.35))
                }
                .contentShape(.circle)
        }
        .buttonStyle(.plain)
        .place(phone.button)
        .accessibilityLabel(isPaused ? "Resume" : "Pause")
        .accessibilityIdentifier("old-phone-button")
    }
}

/// The fine dark lines between the pixels of an early screen. The game's touches go through.
struct EarlyScreenGrid: View {
    let pixelsPerPoint: Int
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        if let tile = Self.tile(pixelsPerPoint, displayScale) {
            Rectangle().fill(ImagePaint(image: Image(uiImage: tile), scale: 1)).allowsHitTesting(false).accessibilityHidden(true)
        }
    }

    /// One pixel of the game: a dark line at the right and at the bottom, one pixel of the display wide.
    @MainActor private static func tile(_ pixels: Int, _ displayScale: CGFloat) -> UIImage? {
        guard pixels > 1, displayScale > 0 else { return nil }
        if let tile = tiles[pixels] { return tile }
        let format = UIGraphicsImageRendererFormat()
        format.scale = displayScale
        format.opaque = false
        let side = CGFloat(pixels) / displayScale, line = 1 / displayScale
        let tile = UIGraphicsImageRenderer(size: CGSize(width: side, height: side), format: format).image { context in
            UIColor.black.withAlphaComponent(0.16).setFill()
            context.fill(CGRect(x: side - line, y: 0, width: line, height: side))
            context.fill(CGRect(x: 0, y: side - line, width: side - line, height: line))
        }
        tiles[pixels] = tile
        return tile
    }
    @MainActor private static var tiles: [Int: UIImage] = [:]
}

extension View {
    /// Exactly there, in the container's points.
    func place(_ rect: CGRect) -> some View {
        frame(width: rect.width, height: rect.height).position(x: rect.midX, y: rect.midY)
    }
}
