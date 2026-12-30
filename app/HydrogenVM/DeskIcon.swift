import SwiftUI

/// The built-in apps' icons, drawn here: glossy tiles for iOS 6, free shapes for Android 4. Nothing of them comes from
/// either company. The player's own picture takes the place of any of them.
struct DeskIcon: View {
    let app: DeskApp
    var size: CGFloat = 60
    @Environment(DeviceDesk.self) private var desk

    var body: some View {
        let holo = desk.era.isHolo
        VStack(spacing: holo ? 4 : 5) {
            DeskArt(app: app, size: size)
            if holo { HoloIconName(text: app.title(desk.era)) } else { IconName(text: app.title(desk.era)) }
        }
        .frame(maxWidth: .infinity).contentShape(.rect)
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(app.title(desk.era))
        .accessibilityAddTraits(.isButton)
    }
}

/// White words on a wallpaper, whatever it shows.
struct IconName: View {
    let text: String
    var body: some View {
        Text(text).font(.old(fixed: 12, .bold)).foregroundStyle(.white)
            .shadow(color: .black.opacity(0.9), radius: 1, x: 0, y: 1)
            .shadow(color: .black.opacity(0.5), radius: 3, x: 0, y: 1)
            .lineLimit(1).minimumScaleFactor(0.82).truncationMode(.tail)
    }
}
struct HoloIconName: View {
    let text: String
    var body: some View {
        Text(text).font(.custom("RobotoCondensed-Regular", fixedSize: 13)).foregroundStyle(.white)
            .shadow(color: .black.opacity(0.85), radius: 2, x: 0, y: 1).lineLimit(1)
    }
}

/// Only the picture.
struct DeskArt: View {
    let app: DeskApp
    let size: CGFloat
    @Environment(DeviceDesk.self) private var desk

    var body: some View {
        Group {
            if let picture = desk.choices.icons[app] { Image(uiImage: picture).resizable().scaledToFit() }
            else if desk.era.isHolo { HoloArt(app: app, size: size) }
            else { GlossArt(app: app, size: size) }
        }
        .frame(width: size, height: size)
        .shadow(color: .black.opacity(desk.era.isHolo ? 0.45 : 0.55), radius: 2, x: 0, y: 2)
        .accessibilityHidden(true)
    }
}

/// A tile with the round shine of that time.
struct GlossTile<Picture: View>: View {
    let size: CGFloat
    let colors: [Color]
    var shines = true
    @ViewBuilder let picture: Picture

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: size * 0.18)
        shape.fill(LinearGradient(colors: colors, startPoint: .top, endPoint: .bottom))
            .overlay { picture }
            .overlay {
                if shines {
                    Ellipse().fill(LinearGradient(colors: [.white.opacity(0.62), .white.opacity(0.12)], startPoint: .center, endPoint: .bottom))
                        .frame(width: size * 1.75, height: size * 1.3).offset(y: -size * 0.66)
                }
            }
            .clipShape(shape)
            .overlay { shape.strokeBorder(LinearGradient(colors: [.white.opacity(0.55), .white.opacity(0.08)], startPoint: .top, endPoint: .bottom), lineWidth: max(0.5, size / 70)) }
            .frame(width: size, height: size)
    }
}

private func shade(_ hex: UInt32) -> Color {
    Color(red: Double((hex >> 16) & 255) / 255, green: Double((hex >> 8) & 255) / 255, blue: Double(hex & 255) / 255)
}

private struct GlossArt: View {
    let app: DeskApp
    let size: CGFloat

    private func mark(_ name: String, _ part: CGFloat = 0.6, _ color: Color = .white) -> some View {
        Image(systemName: name).resizable().scaledToFit().frame(width: size * part, height: size * part)
            .foregroundStyle(color).shadow(color: .black.opacity(0.4), radius: size / 60, y: size / 40)
    }

    var body: some View {
        switch app {
        case .phone:
            GlossTile(size: size, colors: [shade(0x8fe27c), shade(0x18a30a)]) {
                ZStack {
                    Lines(count: 9, slanted: true).stroke(.white.opacity(0.12), lineWidth: size * 0.05)
                    mark("phone.fill")
                }
            }
        case .messages:
            GlossTile(size: size, colors: [shade(0x9af07f), shade(0x14b40a)]) { mark("message.fill", 0.66) }
        case .contacts:
            GlossTile(size: size, colors: [shade(0xd9a86a), shade(0x8a5a2a)], shines: false) {
                ZStack {
                    RoundedRectangle(cornerRadius: size * 0.05).fill(shade(0xf6f1e4)).padding(size * 0.13)
                    mark("person.fill", 0.46, shade(0x6f7f94))
                    VStack(spacing: size * 0.06) { ForEach(0..<5, id: \.self) { _ in Capsule().fill(shade(0x4a3014)).frame(width: size * 0.1, height: size * 0.04) } }
                        .frame(maxWidth: .infinity, alignment: .leading).padding(.leading, size * 0.04)
                }
            }
        case .calendar:
            GlossTile(size: size, colors: [.white, shade(0xe4e4e4)], shines: false) {
                VStack(spacing: 0) {
                    Text(Date.now, format: .dateTime.weekday(.wide)).font(.old(fixed: size * 0.17, .bold)).foregroundStyle(.white)
                        .lineLimit(1).minimumScaleFactor(0.6).frame(maxWidth: .infinity).frame(height: size * 0.27)
                        .background(LinearGradient(colors: [shade(0xe0736a), shade(0xa8160f)], startPoint: .top, endPoint: .bottom))
                    Text(Date.now, format: .dateTime.day()).font(.old(fixed: size * 0.6, .bold)).foregroundStyle(shade(0x222222))
                        .frame(maxHeight: .infinity)
                }
            }
        case .photos:
            GlossTile(size: size, colors: [shade(0x7fb8ea), shade(0x2e6fb0)]) {
                ZStack {
                    ForEach(0..<14, id: \.self) { i in
                        Ellipse().fill(LinearGradient(colors: [shade(0xffe04a), shade(0xf0900c)], startPoint: .top, endPoint: .bottom))
                            .frame(width: size * 0.17, height: size * 0.42).offset(y: -size * 0.24).rotationEffect(.degrees(Double(i) * 360 / 14))
                    }
                    Circle().fill(RadialGradient(colors: [shade(0x8a5a22), shade(0x3d2208)], center: .center, startRadius: 0, endRadius: size * 0.17)).frame(width: size * 0.33)
                }.offset(y: size * 0.06)
            }
        case .camera:
            GlossTile(size: size, colors: [shade(0xd5d8dc), shade(0x878d95)], shines: false) { Lens(size: size * 0.74) }
        case .weather:
            GlossTile(size: size, colors: [shade(0x7cc0f2), shade(0x1c63b7)]) {
                ZStack {
                    Circle().fill(RadialGradient(colors: [shade(0xfff3a0), shade(0xfdb913)], center: .center, startRadius: 0, endRadius: size * 0.26)).frame(width: size * 0.5)
                    mark("cloud.fill", 0.56).offset(x: size * 0.1, y: size * 0.18)
                }
            }
        case .clock:
            GlossTile(size: size, colors: [shade(0x4b4b4b), shade(0x0c0c0c)], shines: false) {
                ClockFace(size: size * 0.86, face: .white, ink: shade(0x1a1a1a), second: shade(0xd62014))
            }
        case .calculator:
            GlossTile(size: size, colors: [shade(0x5d5148), shade(0x211a15)]) {
                let keys = ["plus", "minus", "multiply", "equal"], tones: [UInt32] = [0x6b6f75, 0x6b6f75, 0x6b6f75, 0xf08a1c]
                LazyVGrid(columns: Array(repeating: GridItem(.fixed(size * 0.37), spacing: size * 0.06), count: 2), spacing: size * 0.06) {
                    ForEach(0..<4, id: \.self) { i in
                        RoundedRectangle(cornerRadius: size * 0.05).fill(shade(tones[i])).frame(height: size * 0.37)
                            .overlay { Image(systemName: keys[i]).font(.system(size: size * 0.2, weight: .heavy)).foregroundStyle(.white) }
                    }
                }.frame(width: size * 0.8)
            }
        case .notes:
            GlossTile(size: size, colors: [shade(0xfdf3a7), shade(0xf5df6b)], shines: false) {
                ZStack(alignment: .top) {
                    Lines(count: 8).stroke(shade(0xa8b4c8).opacity(0.7), lineWidth: max(0.5, size / 80)).padding(.top, size * 0.22)
                    Rectangle().fill(LinearGradient(colors: [shade(0x7a4a22), shade(0x4d2a0f)], startPoint: .top, endPoint: .bottom)).frame(height: size * 0.22)
                    Rectangle().fill(shade(0xd87a6a).opacity(0.7)).frame(width: max(0.5, size / 70)).padding(.trailing, size * 0.62).padding(.top, size * 0.22)
                }
            }
        case .browser:
            GlossTile(size: size, colors: [shade(0xbfe0f7), shade(0x2a78c4)]) {
                ZStack {
                    Circle().fill(LinearGradient(colors: [shade(0x5fb0ea), shade(0x0c4f98)], startPoint: .top, endPoint: .bottom)).frame(width: size * 0.78)
                    Circle().strokeBorder(.white, lineWidth: size * 0.045).frame(width: size * 0.78)
                    Needle().fill(shade(0xe03a2a)).frame(width: size * 0.13, height: size * 0.3).offset(y: -size * 0.15).rotationEffect(.degrees(45))
                    Needle().fill(.white).frame(width: size * 0.13, height: size * 0.3).offset(y: -size * 0.15).rotationEffect(.degrees(225))
                }
            }
        case .music:
            GlossTile(size: size, colors: [shade(0xffc163), shade(0xe86f0a)]) { mark("music.note", 0.62) }
        case .settings:
            GlossTile(size: size, colors: [shade(0xb9bec5), shade(0x5d646d)]) {
                ZStack {
                    mark("gearshape.fill", 0.78, shade(0x3f454d))
                    mark("gearshape.fill", 0.62, shade(0xd4d8dd))
                    Circle().fill(shade(0x4c535c)).frame(width: size * 0.16)
                }
            }
        }
    }
}

private struct HoloArt: View {
    let app: DeskApp
    let size: CGFloat
    private var ice: LinearGradient { LinearGradient(colors: [shade(0x8adcf7), shade(0x1487b4)], startPoint: .top, endPoint: .bottom) }

    private func mark(_ name: String, _ part: CGFloat, _ fill: LinearGradient) -> some View {
        Image(systemName: name).resizable().scaledToFit().frame(width: size * part, height: size * part).foregroundStyle(fill)
    }
    private func ramp(_ top: UInt32, _ bottom: UInt32) -> LinearGradient { LinearGradient(colors: [shade(top), shade(bottom)], startPoint: .top, endPoint: .bottom) }

    var body: some View {
        switch app {
        case .phone: mark("phone.fill", 0.8, ice)
        case .messages:
            mark("message.fill", 0.88, ramp(0xb8e56a, 0x5b9a14)).overlay {
                HStack(spacing: size * 0.07) { ForEach(0..<3, id: \.self) { _ in Circle().fill(.white).frame(width: size * 0.1) } }.offset(y: -size * 0.05)
            }
        case .contacts:
            RoundedRectangle(cornerRadius: size * 0.05).fill(ramp(0x4a4f55, 0x24282c)).frame(width: size * 0.84, height: size * 0.84)
                .overlay(alignment: .bottom) { mark("person.fill", 0.66, ice) }
        case .calendar:
            RoundedRectangle(cornerRadius: size * 0.05).fill(ramp(0xffffff, 0xd2d6da)).frame(width: size * 0.82, height: size * 0.82)
                .overlay(alignment: .top) { Rectangle().fill(ice).frame(height: size * 0.2) }
                .overlay { Text(Date.now, format: .dateTime.day()).font(.custom("Roboto-Light", fixedSize: size * 0.48)).foregroundStyle(shade(0x333333)).offset(y: size * 0.1) }
        case .photos:
            ZStack {
                Rectangle().fill(.white).frame(width: size * 0.64, height: size * 0.54).rotationEffect(.degrees(-9)).offset(x: -size * 0.05, y: -size * 0.05)
                Rectangle().fill(.white).frame(width: size * 0.7, height: size * 0.58).offset(x: size * 0.04, y: size * 0.06).shadow(radius: 1)
                Rectangle().fill(ramp(0x7fcdf0, 0x2f8f4a)).frame(width: size * 0.61, height: size * 0.49).offset(x: size * 0.04, y: size * 0.06)
            }
        case .camera: Lens(size: size * 0.9)
        case .weather:
            ZStack {
                Circle().fill(ramp(0xffe36b, 0xf59b0b)).frame(width: size * 0.58).offset(x: -size * 0.1, y: -size * 0.1)
                mark("cloud.fill", 0.72, ramp(0xffffff, 0xb9c4cc)).offset(x: size * 0.08, y: size * 0.14)
            }
        case .clock: ClockFace(size: size * 0.92, face: shade(0x1b1f22), ink: Holo.blue, second: nil)
        case .calculator:
            RoundedRectangle(cornerRadius: size * 0.05).fill(ramp(0x5a6066, 0x2b2f33)).frame(width: size * 0.84, height: size * 0.84).overlay {
                let keys = ["plus", "minus", "multiply", "equal"]
                LazyVGrid(columns: Array(repeating: GridItem(.fixed(size * 0.34), spacing: size * 0.05), count: 2), spacing: size * 0.05) {
                    ForEach(0..<4, id: \.self) { i in
                        Rectangle().fill(i == 3 ? Holo.blue : Color(white: 0.85)).frame(height: size * 0.34)
                            .overlay { Image(systemName: keys[i]).font(.system(size: size * 0.18, weight: .bold)).foregroundStyle(i == 3 ? .white : shade(0x33383d)) }
                    }
                }.frame(width: size * 0.76)
            }
        case .notes:
            Rectangle().fill(ramp(0xfff6b0, 0xf0d860)).frame(width: size * 0.74, height: size * 0.86)
                .overlay { Lines(count: 7).stroke(shade(0x8a7a30).opacity(0.5), lineWidth: 1).padding(size * 0.08) }
        case .browser:
            Circle().fill(RadialGradient(colors: [shade(0x9fe0fa), shade(0x1275a8), shade(0x07344f)], center: .init(x: 0.35, y: 0.3), startRadius: 0, endRadius: size * 0.62))
                .overlay { Image(systemName: "globe.americas.fill").resizable().scaledToFit().foregroundStyle(.white.opacity(0.75)).padding(size * 0.02) }
                .frame(width: size * 0.9, height: size * 0.9)
        case .music: mark("headphones", 0.86, ramp(0xffb84d, 0xe0650c))
        case .settings:
            RoundedRectangle(cornerRadius: size * 0.05).fill(ramp(0x55606a, 0x22282d)).frame(width: size * 0.86, height: size * 0.86).overlay {
                HStack(spacing: size * 0.12) {
                    ForEach([0.12, -0.14, 0.04] as [CGFloat], id: \.self) { place in
                        Rectangle().fill(Color(white: 0.75)).frame(width: size * 0.05, height: size * 0.6)
                            .overlay { Rectangle().fill(ice).frame(width: size * 0.17, height: size * 0.12).offset(y: size * place) }
                    }
                }
            }
        }
    }
}

/// What only this app has: Import, the play diary, and the way to the other platform's games.
struct ShortcutArt: View {
    enum Kind { case add, diary, play, phone, robot }
    let kind: Kind
    let size: CGFloat
    @Environment(\.androidAppearance) private var holo

    private var look: (String, UInt32, UInt32) {
        switch kind {
        case .add: ("arrow.down.to.line", 0x9af07f, 0x14900a)
        case .diary: ("book.closed.fill", 0xc98a4e, 0x6b3a12)
        case .play: ("play.fill", 0xffb163, 0xd9480a)
        case .phone: ("iphone.gen1", 0x8f98a3, 0x3a4048)
        case .robot: ("square.grid.2x2.fill", 0xb8e56a, 0x4f8a10)
        }
    }
    var body: some View {
        let (symbol, top, bottom) = look
        Group {
            if holo {
                Image(systemName: symbol).resizable().scaledToFit().frame(width: size * 0.78, height: size * 0.78)
                    .foregroundStyle(LinearGradient(colors: [shade(top), shade(bottom)], startPoint: .top, endPoint: .bottom))
            } else {
                GlossTile(size: size, colors: [shade(top), shade(bottom)]) {
                    Image(systemName: symbol).resizable().scaledToFit().frame(width: size * 0.56, height: size * 0.56)
                        .foregroundStyle(.white).shadow(color: .black.opacity(0.4), radius: size / 60, y: size / 40)
                }
            }
        }
        .frame(width: size, height: size)
        .shadow(color: .black.opacity(holo ? 0.45 : 0.55), radius: 2, x: 0, y: 2)
        .accessibilityHidden(true)
    }
}

/// Lines on paper.
private struct Lines: Shape {
    let count: Int
    var slanted = false
    func path(in area: CGRect) -> Path {
        Path { path in
            for i in 0...count {
                let at = CGFloat(i) / CGFloat(count)
                if slanted {
                    path.move(to: CGPoint(x: area.minX + area.width * (2 * at - 1), y: area.maxY))
                    path.addLine(to: CGPoint(x: area.minX + area.width * 2 * at, y: area.minY))
                } else {
                    path.move(to: CGPoint(x: area.minX, y: area.minY + area.height * at))
                    path.addLine(to: CGPoint(x: area.maxX, y: area.minY + area.height * at))
                }
            }
        }
    }
}
private struct Needle: Shape {
    func path(in area: CGRect) -> Path {
        Path { path in
            path.move(to: CGPoint(x: area.midX, y: area.minY))
            path.addLine(to: CGPoint(x: area.maxX, y: area.maxY))
            path.addLine(to: CGPoint(x: area.minX, y: area.maxY))
            path.closeSubpath()
        }
    }
}
private struct Lens: View {
    let size: CGFloat
    var body: some View {
        ZStack {
            Circle().fill(LinearGradient(colors: [shade(0x5a5f66), shade(0x15181b)], startPoint: .top, endPoint: .bottom))
            Circle().strokeBorder(Color(white: 0.8), lineWidth: size * 0.05)
            Circle().fill(RadialGradient(colors: [shade(0x4aa3dc), shade(0x123a63), .black], center: .init(x: 0.4, y: 0.36), startRadius: 0, endRadius: size * 0.36)).padding(size * 0.2)
            Circle().fill(.white.opacity(0.75)).frame(width: size * 0.12).offset(x: -size * 0.1, y: -size * 0.13)
        }.frame(width: size, height: size)
    }
}

/// A clock with hands that says what time it is.
struct ClockFace: View {
    let size: CGFloat
    let face: Color
    let ink: Color
    let second: Color?

    var body: some View {
        TimelineView(.everyMinute) { tick in
            let parts = Calendar.current.dateComponents([.hour, .minute], from: tick.date)
            let minute = Double(parts.minute ?? 0), hour = Double((parts.hour ?? 0) % 12) + minute / 60
            ZStack {
                Circle().fill(face)
                Circle().strokeBorder(second == nil ? ink : ink.opacity(0.25), lineWidth: size * 0.04)
                ForEach(0..<12, id: \.self) { i in
                    Rectangle().fill(ink.opacity(0.8)).frame(width: size * 0.025, height: size * (i % 3 == 0 ? 0.1 : 0.05))
                        .offset(y: -size * 0.4).rotationEffect(.degrees(Double(i) * 30))
                }
                hand(size * 0.055, size * 0.25, hour * 30, ink)
                hand(size * 0.04, size * 0.36, minute * 6, ink)
                if let second { hand(size * 0.018, size * 0.38, 210, second) }
                Circle().fill(second ?? ink).frame(width: size * 0.09)
            }.frame(width: size, height: size)
        }
    }
    private func hand(_ width: CGFloat, _ length: CGFloat, _ angle: Double, _ color: Color) -> some View {
        Capsule().fill(color).frame(width: width, height: length).offset(y: -length / 2).rotationEffect(.degrees(angle))
    }
}
