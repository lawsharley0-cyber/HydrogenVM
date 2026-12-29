import Foundation

/// The game museum: lists of figures from the tools that games were made with, and what is found in a game's folder.
/// Compiled with SpriteSheet.swift, GameMuseum.swift and SaveSnapshotStore.swift; needs no phone.
@main
struct MuseumTests {
    nonisolated(unsafe) static var checks = 0

    static func check(_ condition: Bool, _ message: String) {
        checks += 1
        if !condition { print("FAILED: \(message)"); exit(1) }
    }

    static func sheet(_ text: String, _ kind: String) -> [SpriteSheet] { SpriteSheet.read(Data(text.utf8), kind: kind) }

    static func plist(_ frames: String, _ about: String = "") -> String {
        """
        <?xml version="1.0" encoding="UTF-8"?>
        <!DOCTYPE plist PUBLIC "-//Apple Computer//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
        <plist version="1.0"><dict>\(about)<key>frames</key><dict>\(frames)</dict></dict></plist>
        """
    }

    static func main() throws {
        cocos()
        others()
        rovio()
        names()
        heads()
        try museum()
        print("museum: \(checks) checks passed")
    }

    static func cocos() {
        // Version 2, as TexturePacker writes it. The size is that of the upright figure.
        let two = sheet(plist("""
            <key>hero.png</key><dict><key>frame</key><string>{{2,3},{40,50}}</string><key>offset</key><string>{0,0}</string><key>rotated</key><false/></dict>
            <key>coin.png</key><dict><key>frame</key><string>{{50, 3}, {10, 20}}</string><key>rotated</key><true/></dict>
            """, "<key>metadata</key><dict><key>format</key><integer>2</integer><key>textureFileName</key><string>units.png</string></dict>"), "plist")
        check(two == [SpriteSheet(picture: "units.png", figures: [Figure(name: "coin.png", x: 50, y: 3, width: 20, height: 10, turn: .clockwise),
                                                                  Figure(name: "hero.png", x: 2, y: 3, width: 40, height: 50)])], "Cocos2D, version 2")
        let zero = sheet(plist("<key>a</key><dict><key>x</key><integer>1</integer><key>y</key><real>2</real><key>width</key><integer>30</integer><key>height</key><integer>40</integer></dict>",
                               "<key>texture</key><dict><key>width</key><integer>64</integer></dict>"), "plist")
        check(zero == [SpriteSheet(picture: nil, figures: [Figure(name: "a", x: 1, y: 2, width: 30, height: 40)])], "version 0: four numbers, and no name for the picture")
        let three = sheet(plist("<key>a.png</key><dict><key>textureRect</key><string>{{5,6},{7,8}}</string><key>textureRotated</key><true/></dict>",
                                "<key>metadata</key><dict><key>realTextureFileName</key><string>big.pvr.ccz</string><key>textureFileName</key><string>big</string></dict>"), "plist")
        check(three == [SpriteSheet(picture: "big.pvr.ccz", figures: [Figure(name: "a.png", x: 5, y: 6, width: 8, height: 7, turn: .clockwise)])], "version 3")
        check(sheet(plist("<key>a</key><string>no figure</string><key>b</key><dict><key>frame</key><string>{{1,2},{3}}</string></dict>"), "plist").isEmpty, "a list without figures is none")
        check(sheet(plist("<key>a</key><dict><key>frame</key><string>{{-4,2},{3,9}}</string></dict><key>b</key><dict><key>frame</key><string>{{4,2},{0,9}}</string></dict>"), "plist").isEmpty, "places that can't be are left out")
        check(sheet("frames, but no list", "plist").isEmpty, "a damaged list")
    }

    static func others() {
        let table = sheet(#"{"frames": {"b.png": {"frame": {"x":1,"y":2,"w":3,"h":4}, "rotated": true}, "a.png": {"frame": {"x":5,"y":6,"w":7,"h":8}}}, "meta": {"image": "s.png"}}"#, "json")
        check(table == [SpriteSheet(picture: "s.png", figures: [Figure(name: "a.png", x: 5, y: 6, width: 7, height: 8), Figure(name: "b.png", x: 1, y: 2, width: 4, height: 3, turn: .clockwise)])], "TexturePacker's table")
        let list = sheet(#"{"frames": [{"filename": "a", "frame": {"x":5,"y":6,"w":7,"h":8}, "rotated": false}, {"frame": {"x":1,"y":1,"w":1,"h":1}}]}"#, "json")
        check(list == [SpriteSheet(picture: nil, figures: [Figure(name: "a", x: 5, y: 6, width: 7, height: 8)])], "and its list")
        let several = sheet(#"{"textures": [{"image": "one.png", "frames": [{"filename": "a", "frame": {"x":5,"y":6,"w":7,"h":8}}]}, {"image": "two.png", "frames": [{"filename": "b", "frame": {"x":1,"y":2,"w":3,"h":4}}]}]}"#, "json")
        check(several.map(\.picture) == ["one.png", "two.png"] && several[1].figures[0].name == "b", "and one for several pictures")
        check(sheet(#"[{"frame": 1}]"#, "json").isEmpty && sheet(#"{"frame""#, "json").isEmpty, "other JSON is none")

        let starling = sheet("""
            <?xml version="1.0"?>
            <TextureAtlas imagePath='atlas.png'>
              <SubTexture name="tom &amp; co" x="1" y="2" width="30" height="40"/>
              <SubTexture name="lying" x="50" y="60" width="70" height="80" rotated="true" frameX="0"
                          frameY="0" />
              <SubTextures name="no" x="1" y="1" width="1" height="1"/>
              <SubTexture name="half" x="1" y="1" />
            </TextureAtlas>
            """, "xml")
        check(starling == [SpriteSheet(picture: "atlas.png", figures: [Figure(name: "tom & co", x: 1, y: 2, width: 30, height: 40),
                                                                      Figure(name: "lying", x: 50, y: 60, width: 70, height: 80, turn: .clockwise)])], "Starling's: the size is that of the place")
        check(sheet("<TextureAtlas><SubTexture name=\"never closed", "xml").isEmpty && sheet("<level/>", "xml").isEmpty, "damaged or other XML")

        let gdx = sheet("""

            pack.png
            size: 1024, 512
            format: RGBA8888
            filter: Linear, Linear
            repeat: none
            walk
              rotate: false
              xy: 2, 3
              size: 40, 50
              orig: 40, 50
              offset: 0, 0
              index: 2
            coin
              rotate: true
              xy: 100, 3
              size: 10, 20
              index: -1

            pack2.png
            size: 64, 64
            star
              bounds: 1, 2, 3, 4
              rotate: 90
            """, "atlas")
        check(gdx == [SpriteSheet(picture: "pack.png", figures: [Figure(name: "walk_2", x: 2, y: 3, width: 40, height: 50), Figure(name: "coin", x: 100, y: 3, width: 20, height: 10, turn: .counterclockwise)]),
                      SpriteSheet(picture: "pack2.png", figures: [Figure(name: "star", x: 1, y: 2, width: 4, height: 3, turn: .counterclockwise)])], "libGDX: two pictures, old and new way of writing")
        check(sheet("Read me first: xy: nothing here", "txt").isEmpty && sheet("hello", "txt").isEmpty, "other texts are none")
        check(SpriteSheet.read(Data("x".utf8), kind: "lua").isEmpty, "a kind that has no lists")
    }

    static func rovio() {
        func number(_ value: Int) -> [UInt8] { [UInt8(value >> 8), UInt8(value & 0xFF)] }
        func text(_ text: String) -> [UInt8] { number(text.utf8.count) + Array(text.utf8) }
        var file: [UInt8] = text("INGAME.png")
        file += number(2)
        file += text("BIRD_RED")
        for value in [300, 4, 50, 60, 25, 30] { file += number(value) }
        file += text("PIG")
        for value in [1, 2, 3, 4, 0, 0] { file += number(value) }
        check(SpriteSheet.read(Data(file), kind: "dat") == [SpriteSheet(picture: "INGAME.png", figures: [Figure(name: "BIRD_RED", x: 300, y: 4, width: 50, height: 60), Figure(name: "PIG", x: 1, y: 2, width: 3, height: 4)])], "Rovio's list")
        check(SpriteSheet.read(Data(file.dropLast()), kind: "dat").isEmpty, "one that is cut off")
        check(SpriteSheet.read(Data(text("INGAME.lua") + number(0)), kind: "dat").isEmpty && SpriteSheet.read(Data(repeating: 0, count: 100), kind: "dat").isEmpty, "other .dat files")
        check(SpriteSheet.read(Data(text("FONT.png") + number(1) + [0, 1, 9] + [UInt8](repeating: 1, count: 12)), kind: "dat").isEmpty, "a font, whose letters have no names")
        let many = text("INGAME.png") + number(20_001) + (0..<20_001).flatMap { _ in [0, 1, 65, 0, 0, 0, 0, 0, 9, 0, 9, 0, 0, 0, 0] as [UInt8] }
        check(SpriteSheet.read(Data(many), kind: "dat").first?.figures.count == 20_000, "no more than anyone could look through")
    }

    static func names() {
        for (name, title) in ["data/BIRD_BLUE_1.png": "Bird blue 1", "btnPlay@2x.png": "Btn play", "x.pvr.ccz": "X", "Default-568h@2x.png": "Default", "menu_music.mp3": "Menu music",
                              "HUD.png": "Hud", "tile3-hd.png": "Tile 3", "__.png": "__.png", "Glocken\u{00FC}berzug.wav": "Glocken\u{00FC}berzug", "level 3d.png": "Level 3d", "-hd.png": "Hd", "BIRD_RED": "Bird red", "collision a1.wav": "Collision a1", "help_2x.png": "Help"] {
            check(GameMuseum.title(name) == title, "\(name) is shown as \(title), not \(GameMuseum.title(name))")
        }
        let same = ["art/Button.png", "art/button@2x.png", "de.lproj/art/Button-hd~ipad.png", "art/Button@2x~iphone.png"].map(GameMuseum.key)
        check(Set(same) == ["art/button.png"], "one picture in several sizes and languages: \(same)")
        check(GameMuseum.key("res/drawable-xhdpi-v4/a.png") == GameMuseum.key("res/drawable/a.png") && GameMuseum.key("a.png") != GameMuseum.key("b/a.png") && GameMuseum.key("a.png") != GameMuseum.key("a.jpg"), "Android's folders; other folders and kinds are others")
    }

    static func png(_ width: Int, _ height: Int, crushed: Bool = false, size: Int = 100) -> Data {
        func be(_ value: Int) -> [UInt8] { [UInt8(value >> 24 & 0xFF), UInt8(value >> 16 & 0xFF), UInt8(value >> 8 & 0xFF), UInt8(value & 0xFF)] }
        var bytes: [UInt8] = [0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A]
        if crushed { bytes += [be(4), Array("CgBI".utf8), be(0x5000_2002), be(0)].joined() }
        bytes += be(13)
        bytes += Array("IHDR".utf8)
        bytes += be(width)
        bytes += be(height)
        return Data(bytes + [UInt8](repeating: 0, count: max(0, size - bytes.count)))
    }
    static func wav(seconds: Double) -> Data {
        func le(_ value: Int) -> [UInt8] { (0..<4).map { UInt8(value >> (8 * $0) & 0xFF) } }
        let size = Int(seconds * 1000)
        let parts: [[UInt8]] = [Array("RIFF".utf8), le(size), Array("WAVE".utf8), Array("LIST".utf8), le(4), [1, 2, 3, 4], Array("fmt ".utf8), le(16), [1, 0, 1, 0],
                                le(500), le(1000), [2, 0, 16, 0], Array("data".utf8), le(size), [UInt8](repeating: 0, count: size)]
        return Data(parts.joined())
    }

    static func heads() {
        check(PictureHead.read(png(300, 200)).map { [$0.width, $0.height] } == [300, 200] && PictureHead.read(png(300, 200, crushed: true)).map { [$0.width, $0.height] } == [300, 200], "a PNG file's size, also of a crushed one")
        check(PictureHead.read(png(16_384, 1)) != nil && PictureHead.read(png(16_385, 1)) == nil && PictureHead.read(png(0xFFFF_FFFF, 0xFFFF_FFFF)) == nil && PictureHead.read(png(0, 5)) == nil,
              "a size that no picture has isn't believed")
        check(PictureHead.read(Data("this is not a picture at all, sorry".utf8)) == nil && PictureHead.read(Data([0x89, 0x50])) == nil, "what is no picture")
        var pvr = [UInt8](repeating: 0, count: 60)
        (pvr[0], pvr[4], pvr[9]) = (52, 64, 1)
        pvr.replaceSubrange(44..<48, with: Array("PVR!".utf8))
        check(PictureHead.read(Data(pvr)).map { [$0.width, $0.height] } == [256, 64], "a texture's size")
        var newer = [UInt8](repeating: 0, count: 60)
        newer.replaceSubrange(0..<4, with: Array("PVR".utf8) + [3])
        (newer[25], newer[28]) = (2, 32)
        check(PictureHead.read(Data(newer)).map { [$0.width, $0.height] } == [32, 512], "and one of the newer kind")
        check(abs((SoundHead.seconds(wav(seconds: 3), bytes: 3000, kind: "wav") ?? 0) - 3) < 0.2, "how long a .wav is")
        // A CAF file with IMA4: 34 bytes hold 64 samples.
        let rate: [UInt8] = withUnsafeBytes(of: 22050.0.bitPattern.bigEndian) { Array($0) }
        let head: [[UInt8]] = [Array("caff".utf8), [0, 1, 0, 0], Array("desc".utf8), [0, 0, 0, 0, 0, 0, 0, 32], rate, Array("ima4".utf8), [0, 0, 0, 0, 0, 0, 0, 34], [0, 0, 0, 64, 0, 0, 0, 1, 0, 0, 0, 0]]
        let caf = [UInt8](head.joined())
        check(abs((SoundHead.seconds(Data(caf), bytes: 34 * 22050 / 64 * 5, kind: "caf") ?? 0) - 5) < 0.05, "and a packed .caf")
        check(SoundHead.seconds(Data("ID3".utf8) + Data(count: 50), bytes: 14_000 * 90, kind: "mp3") == 90 && SoundHead.seconds(Data(count: 60), bytes: 60, kind: "mp3") == nil, "a guess for an .mp3; zeros are no sound")
        let song = Array("ID3".utf8) + [3, 0, 0, 0, 0, 1, 2] + [UInt8](repeating: 0, count: 130) + [0xFF, 0xFB, 0x50, 0, 0, 0, 0, 0]
        check(SoundHead.seconds(Data(song), bytes: 8000 * 90, kind: "mp3") == 90, "an .mp3 that says it has 64 kbit a second")
        // A picture in front of it can look like the start of a sound.
        var cover = song
        cover.replaceSubrange(60..<63, with: [0xFF, 0xFB, 0x90])
        check(SoundHead.seconds(Data(cover), bytes: 8000 * 90, kind: "mp3") == 90, "whatever the names and pictures in front of it look like")
        check(SoundHead.seconds(Data([0xFF, 0xF3, 0x80] + [UInt8](repeating: 0, count: 20)), bytes: 8000 * 90, kind: "mp3") == 90, "and one with half the rate")
    }

    static func museum() throws {
        let fm = FileManager.default, game = fm.temporaryDirectory.appendingPathComponent("museum-\(UUID().uuidString)/Game.app")
        defer { try? fm.removeItem(at: game.deletingLastPathComponent()) }
        func put(_ path: String, _ data: Data) throws {
            let url = game.appendingPathComponent(path)
            try fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
            try data.write(to: url)
        }
        check(GameMuseum.look(in: game).isEmpty, "a folder that isn't there")
        try put("Hero.png", png(32, 32)); try put("Hero@2x.png", png(64, 64)); try put("de.lproj/Hero.png", png(32, 32))
        try put("line.png", png(1, 200)); try put("._Hero.png", png(32, 32)); try put("secret.png", Data("encrypted by the game's makers. Nothing to see here.".utf8))
        try put("_CodeSignature/x.png", png(32, 32)); try put("Game", Data("program".utf8))
        try put("art/units.pvr", { var d = Data(count: 200); d[0] = 52; d[5] = 1; d[9] = 1; d.replaceSubrange(44..<48, with: Data("PVR!".utf8)); return d }())
        try put("art/units.plist", Data(plist("<key>coin.png</key><dict><key>frame</key><string>{{50,3},{10,20}}</string><key>rotated</key><true/></dict><key>dot</key><dict><key>frame</key><string>{{1,1},{2,2}}</string></dict>",
                                              "<key>metadata</key><dict><key>textureFileName</key><string>units.png</string></dict>").utf8))
        try put("art/lost.plist", Data(plist("<key>a</key><dict><key>frame</key><string>{{50,3},{10,20}}</string></dict>").utf8))
        try put("art/more.png", png(64, 64)); try put("art/more.plist", Data(plist("<key>pig.png</key><dict><key>frame</key><string>{{0,0},{30,20}}</string></dict>").utf8))
        // On an iPhone, "Bigbird.png" and "bigbird.png" are two files.
        try put("art/bigbird.png", png(64, 64)); try put("art/birds.plist", Data(plist("<key>owl</key><dict><key>frame</key><string>{{0,0},{30,20}}</string></dict>",
                                                                                       "<key>metadata</key><dict><key>textureFileName</key><string>BigBird.PNG</string></dict>").utf8))
        try put("click.wav", wav(seconds: 1)); try put("theme.wav", wav(seconds: 45)); try put("level.txt", Data("xy: 1".utf8))
        let museum = GameMuseum.look(in: game)
        let pictures = museum.all(.picture)
        check(pictures.map(\.title) == ["Bigbird", "Hero", "More", "Units"], "the pictures: \(pictures.map(\.title))")
        check(pictures[1].places.count == 3 && pictures[1].best.path == "Hero@2x.png" && pictures[1].width == 64, "one entry for a picture in three files, showing the largest")
        let figures = museum.all(.figure)
        check(figures.count == 3 && figures[2].title == "Pig" && figures[2].best.path == "art/more.png", "a list that names no picture belongs to the one with its own name")
        check(figures[0].title == "Coin" && figures[0].best.path == "art/units.pvr" && figures[0].width == 10 && figures[0].height == 20, "a figure on a texture, though the list names a .png")
        check(figures[1].title == "Owl" && figures[1].best.path == "art/bigbird.png", "a list that writes the picture's name in other letters: \(figures[1].best.path)")
        check(museum.all(.sound).map(\.title) == ["Click"] && museum.all(.song).map(\.title) == ["Theme"], "sounds and songs")
        check(!museum.isEmpty && museum.unread == 0 && Set(Exhibit.Kind.allCases.flatMap { museum.all($0) }.map(\.id)).count == 9, "each has a name of its own")
        check(pictures.allSatisfy(\.canChange) && museum.hasPictures, "all of them can be changed")
        try inside(game, put)
        try put("Extra/skins.dat", png(48, 96))
        try put("Extra/step.asset", wav(seconds: 1))
        try put("Extra/sprites.json", png(56, 112))
        try put("Extra/audio.txt", wav(seconds: 2))
        let deep = GameMuseum.look(in: game, deep: true)
        check(deep.all(.picture).contains { $0.best.path == "Extra/sprites.json" }, "binary texture disguised as a list")
        check(deep.all(.sound).contains { $0.best.path == "Extra/audio.txt" }, "audio disguised as text")
        let extra = GameMuseum.look(in: game)
        check(extra.all(.picture).contains { $0.best.path == "Extra/skins.dat" && $0.height == 96 }, "renamed texture")
        check(extra.all(.sound).contains { $0.best.path == "Extra/step.asset" && $0.best.fileKind == "wav" }, "renamed sound")
    }

    /// What the engine finds in other files, of which it tells here what it likes.
    static func inside(_ game: URL, _ put: (String, Data) throws -> Void) throws {
        final class Asked: @unchecked Sendable { var files: [String] = [] }
        let asked = Asked(), large = Data(count: 100)
        for name in ["Data/mainData", "pack.zip", "art.bin", "music.bank", "odd.PNG", "small.bin", "level.dat", "text.json", "a.ttf"] { try put(name, large) }
        try put("letters.png", png(64, 64)); try put("letters.fnt", large); try put("big.TGA", { var d = Data(count: 100); (d[2], d[12], d[14], d[16]) = (10, 40, 30, 32); return d }())
        try put("a.ktx", { var d = Data([0xAB]) + Data("KTX 11".utf8) + Data(count: 90); (d[36], d[40]) = (16, 8); return d }()); try put("a.dds", { var d = Data("DDS ".utf8) + Data(count: 90); (d[12], d[16]) = (12, 24); return d }())
        try put("tiny.bin", Data(count: 10))
        // Letters that are cut out by a list, and not by a .fnt: on a sheet of their own, and among other figures.
        try put("menu_font.png", png(64, 64)); try put("menu_font.json", Data(#"{"frames": {"A.png": {"frame": {"x":0,"y":0,"w":30,"h":30}}}}"#.utf8))
        try put("panel.png", png(64, 64)); try put("panel.json", Data(#"{"frames": {"digits_7.png": {"frame": {"x":0,"y":0,"w":30,"h":30}}, "shield.png": {"frame": {"x":32,"y":0,"w":30,"h":30}}}}"#.utf8))
        func find(_ kind: Finder.Find.Kind, _ file: String, _ part: String, _ name: String = "", _ type: String = "png", side: Int = 50, seconds: Double = 0, isFixed: Bool = false, figures: [Figure] = []) -> Finder.Find {
            Finder.Find(kind: kind, file: file, part: part, name: name, type: type, bytes: 9, width: side, height: side, seconds: seconds, isFixed: isFixed, figures: figures)
        }
        let coin = Figure(name: "coin", x: 1, y: 2, width: 9, height: 9), other = Figure(name: "coin", x: 20, y: 2, width: 9, height: 9), dot = Figure(name: "dot", x: 1, y: 1, width: 2, height: 2)
        let finds = [find(.picture, "Data/mainData", "-p1@1+2", "player_walk", "texture", figures: [coin, other, dot]), find(.picture, "Data/mainData", "-p1@9+2", "player_walk", "texture", isFixed: true),
                     find(.picture, "art.bin", "-f@0+5"), find(.picture, "art.bin", "-f@5+5"), find(.sound, "art.bin", "-f@10+5", "", "mp3", seconds: 3), find(.picture, "odd.PNG", "", "", "png"), find(.picture, "small.bin", "-f@0+1", side: 5),
                     find(.sound, "music.bank", "-w@0+1", "boss", "wav", seconds: 90), find(.picture, "pack.zip", "-z8@1+1", "gfx/Bird.png"), find(.picture, "pack.zip", "-z8@2+1", "gfx/bird@2x.png", side: 100),
                     find(.list, "pack.zip", "-z8@3+1", "gfx/bird.json", "json"), find(.picture, "pack.zip", "-z8@4+1", "gfx/my_font.png"),
                     find(.picture, "Data/mainData", "-p1@20+2", "glyphs", "texture", figures: [Figure(name: "letter_b", x: 1, y: 2, width: 30, height: 30)])]
        let finder = Finder(look: { folder, files in asked.files = files; return (folder == game ? finds : [], 7) }, file: { file, part, _ in
            file.lastPathComponent == "pack.zip" && part == "-z8@3+1" ? Data(#"{"frames": {"wing.png": {"frame": {"x":5,"y":6,"w":7,"h":8}}}}"#.utf8) : nil
        })
        let museum = GameMuseum.look(in: game, with: finder), pictures = museum.all(.picture)
        check(asked.files == ["Data/mainData", "art.bin", "level.dat", "music.bank", "odd.PNG", "pack.zip", "secret.png", "small.bin"], "the engine looks into every file that isn't what its name says, or says nothing: \(asked.files)")
        check(museum.unread == 7, "sounds that nobody can read are counted")
        func one(_ kind: Exhibit.Kind, _ title: String) -> [Exhibit] { museum.all(kind).filter { $0.title == title } }
        let walk = one(.picture, "Player walk")
        check(walk.count == 2 && walk.map(\.canChange) == [true, false] && walk[0].best.part == "-p1@1+2" && walk[0].best.fileKind == "texture" && Set(walk.map(\.id)).count == 2, "two parts of a file with one name are two things, and one can only be looked at")
        check(one(.figure, "Coin").filter { $0.best.path == "Data/mainData" }.map(\.best.figure) == [coin, other] && one(.figure, "Dot").isEmpty, "both its figures with one name, but no dots")
        check(one(.picture, "Art 1").first?.best.part == "-f@0+5" && one(.picture, "Art 2").first?.best.part == "-f@5+5" && one(.sound, "Art").first?.best.fileKind == "mp3", "what has no name is counted by its file, or called like it when it is alone")
        check(one(.picture, "Odd").first?.best.part == nil && one(.picture, "Odd").count == 1 && one(.picture, "Small").isEmpty, "a file as a whole; and nothing too small")
        check(one(.song, "Boss").count == 1 && one(.sound, "Boss").isEmpty, "a long sound is a song there too")
        let bird = one(.picture, "Bird")
        check(bird.count == 1 && bird[0].places.map(\.part) == ["-z8@2+1", "-z8@1+1"] && bird[0].width == 100, "in an archive, one picture in two sizes is one")
        let wing = one(.figure, "Wing")
        check(wing.count == 1 && wing[0].best.path == "pack.zip" && wing[0].best.part == "-z8@1+1" && wing[0].best.figure?.x == 5, "a list in an archive belongs to the picture beside it there")
        check(one(.picture, "My font").first?.isWriting == true && one(.picture, "Letters").first?.isWriting == true && !bird[0].isWriting, "letters are known by their name, or by the list beside them")
        check(["A", "Digits 7", "Letter b"].map { one(.figure, $0).first?.isWriting } == [true, true, true] && one(.figure, "Shield").first?.isWriting == false, "and so are those that a list cuts out")
        check(one(.picture, "Big").first.map { [$0.width, $0.height] } == [40, 30] && pictures.contains { $0.best.path == "a.ktx" && $0.width == 16 && $0.height == 8 } && pictures.contains { $0.best.path == "a.dds" && $0.width == 24 && $0.height == 12 }, "TGA, KTX and DDS files")
        let mix = museum.picturesToMix
        check(!mix.contains(where: \.isWriting) && !mix.contains { $0.kind == .picture && ["Player walk", "Bird", "Units"].contains($0.title) && $0.canChange && $0.best.part != "-z8@2+1" } && mix.contains { $0.title == "Coin" }, "what can be mixed up: no letters, and no sheets that have figures on them")
        // One picture in two languages, with letters in one of them only: whichever comes first, both are left alone.
        for (folder, first, second) in [("early", "de", "en"), ("late", "en", "de")] {
            try put("\(folder)/\(first).lproj/atlas.png", png(64, 64)); try put("\(folder)/\(second).lproj/atlas.png", png(64, 64)); try put("\(folder)/en.lproj/atlas.fnt", large)
            try put("\(folder)/de.lproj/plain.png", png(64, 64)); try put("\(folder)/en.lproj/plain.png", png(64, 64))
        }
        let spoken = GameMuseum.look(in: game)
        func all(_ title: String) -> [Exhibit] { spoken.all(.picture).filter { $0.title == title } }
        check(all("Atlas").count == 2 && all("Atlas").allSatisfy { $0.places.count == 2 && $0.isWriting } && all("Plain").count == 2 && all("Plain").allSatisfy { $0.places.count == 2 && !$0.isWriting }, "a picture is one of letters when it is that in one language")
        check(!spoken.picturesToMix.contains { $0.title == "Atlas" } && spoken.picturesToMix.filter { $0.title == "Plain" }.count == 2, "and then it isn't mixed up with others")
        // An archive that says a few bytes are thousands of lists: not all of them are read, and none is kept.
        // The lists in the game's folder take a little of it too.
        let nothing = Data(repeating: 32, count: 1 << 20), full = Data(("{\"meta\": {\"image\": \"bird.png\"}, \"frames\": {" + (0..<4000).map { "\"f\($0)\": {\"frame\": {\"x\":\($0),\"y\":6,\"w\":7,\"h\":8}}" }.joined(separator: ",") + "}}").utf8)
        for (data, most) in [(nothing, (GameMuseum.mostListed >> 20) - 1), (nil, (GameMuseum.mostListed >> 20) - 1), (full, GameMuseum.mostFigures / 4000)] {
            var many = (0..<3000).map { find(.list, "pack.zip", "-z8@\($0 + 9)+1", "gfx/bird\($0).json", "json") }
            for i in many.indices { many[i].bytes = data?.count ?? 1 << 20 }
            let read = Asked(), size = many[0].bytes, all = many + [find(.picture, "pack.zip", "-z8@1+1", "gfx/Bird.png")]
            let found = GameMuseum.look(in: game, with: Finder(look: { _, _ in (all, 0) }, file: { _, part, most in read.files.append(most == size ? part : "more than it says it has"); return data })).all(.figure).filter { $0.best.path == "pack.zip" }
            check(read.files.count == most && !read.files.contains("more than it says it has") && found.count == (data == full ? 4000 : 0), "read until it is enough, also when nothing comes of it: \(read.files.count) of 3000, \(found.count) figures")
        }
        var fixed = GameMuseum()
        fixed.exhibits = [.picture: [walk[1]], .sound: [Exhibit(kind: .sound, title: "a", places: [.init(path: "x", part: "b", bytes: 1, isFixed: true)])]]
        check(!fixed.isEmpty && !fixed.hasPictures && !fixed.hasSounds && fixed.samples(3).isEmpty, "a museum of things that can only be looked at")
    }
}
