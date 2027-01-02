import SwiftUI

/// Keys of the settings that hold for every game.
enum LibrarySettings {
    static let layoutKey = "library.layout"
    static let keepGoingKey = "player.keepGoing"
    static let keepOriginalsKey = "keepIpaForReinstall"
}

/// Everything that holds for all games, in one place. What belongs to one game is on its page.
struct SettingsView: View {
    @Environment(DeviceDesk.self) private var desk
    @Environment(\.androidAppearance) private var android
    @State private var showHome = false
    @State private var showAdvanced = false
    @AppStorage(LibrarySettings.layoutKey) private var layout = "icons"
    @AppStorage("library.filter") private var filter = LibraryFilter.iphone
    @AppStorage("library.forceClassic") private var forceClassic = false
    private var selectedLayout: Binding<String> {
        Binding(get: { android ? "android" : layout }, set: { choice in
            if choice == "icons" { filter = .iphone; forceClassic = true }
            if choice == "android" { filter = .android }
            layout = choice
        })
    }
    @AppStorage("library.classicEra") private var era = 6
    @AppStorage(Wallpaper.key) private var wallpaper = Wallpaper.ocean.rawValue
    @AppStorage(LibrarySettings.keepOriginalsKey) private var keepOriginals = true
    /// Default display mode for games that have no setting of their own (PlayerSettings).
    @AppStorage(PlayerSettings.scaleModeKey) private var scaleMode = PlayerScaleMode.fit.rawValue
    @AppStorage(PlayerOverlay.settingKey) private var showOverlay = PlayerOverlay.settingDefault
    @AppStorage("player.safeModeAlwaysRetry") private var safeModeAlwaysRetry = false
    @AppStorage(AndroidPhone.tabKey) private var tabBoots = true
    @AppStorage(ClipRecorder.settingKey) private var savesClips = false
    @AppStorage(SaveBackup.automaticKey) private var autoBackup = true

    var body: some View {
        NavigationStack {
            GlossForm {
                Group {
                    librarySection
                    if AndroidPhone.isIncluded { androidSection }
                    playingSection
                    savesSection
                    ImprovementPackSettingsSection()
                    moreSection
                }
                .listRowBackground(GlossRow())
            }
            .glossList()
            .navigationTitle(android ? "" : "Settings")
            .navigationDestination(isPresented: $showHome) { DevicePreferences() }
            .navigationDestination(isPresented: $showAdvanced) { AdvancedSettingsView() }
            .toolbar {
                if android {
                    ToolbarItem(placement: .topBarLeading) {
                        Label("Settings", systemImage: "gearshape.fill").labelStyle(.titleAndIcon)
                            .font(Holo.title).foregroundStyle(.white)
                    }
                    ToolbarItem(placement: .topBarTrailing) {
                        Menu {
                            Button("Home screen") { showHome = true }
                            Button("Advanced") { showAdvanced = true }
                        } label: { Text("⋮").font(.title).frame(width: 44, height: 44) }
                        .accessibilityLabel("More settings")
                    }
                }
            }
            .navigationBarTitleDisplayMode(.inline)
        }
    }

    private var librarySection: some View {
        GlossSection {
            Picker("Show games as", selection: selectedLayout) {
                Text("Classic iOS").tag("icons")
                Text("Classic Android").tag("android")
                Text("List").tag("list")
            }
            if layout == "icons" && !android {
                Picker("Home style", selection: $era) {
                    ForEach(3...6, id: \.self) { number in Text("iOS " + String(number)).tag(number) }
                }.onChange(of: era) { _, value in
                    if value != 3 { wallpaper = (value == 4 ? Wallpaper.rain : value == 5 ? Wallpaper.linen : Wallpaper.ocean).rawValue }
                }
                NavigationLink { WallpaperPage() } label: { LabeledContent("Wallpaper", value: WallpaperPage.title(wallpaper)) }
                    .accessibilityIdentifier("settings-wallpaper")
            }
            NavigationLink("Home screen") { DevicePreferences() }.accessibilityIdentifier("device-preferences")
            NavigationLink("Compatibility Library") { CompatibilityLibrary() }
            Toggle("Keep imported files", isOn: $keepOriginals)
        } header: {
            Text("Library")
        } footer: {
            Text("A kept .ipa or .apk lets you check and reinstall a game later. It takes the file's size in storage again.")
        }
    }

    private var androidSection: some View {
        GlossSection {
            Button("Boot into Android", systemImage: "power") { desk.bootAndroid() }.accessibilityIdentifier("settings-boot-android")
            Toggle("\u{201C}Android\u{201D} in the library opens it", isOn: $tabBoots)
        } header: {
            Text("Android")
        } footer: {
            Text("Android 4\u{2019}s own home screen, with your Android games, its Calculator and its Clock. A game that you open there uses the same save as always. Its HydrogenVM icon leads back to your games\u{2019} pages, for mods, files and saves.")
        }
    }

    private var playingSection: some View {
        GlossSection {
            Picker("Display mode", selection: $scaleMode) {
                ForEach(PlayerScaleMode.allCases) { Text($0.rawValue).tag($0.rawValue) }
            }
            Toggle("Retry crashed games in Safe Mode", isOn: $safeModeAlwaysRetry)
            Toggle("Show speed and log over games", isOn: $showOverlay)
            Toggle("Save that!", isOn: $savesClips)
                .accessibilityIdentifier("settings-save-that")
        } header: {
            Text("Playing")
        } footer: {
            Text("In a game, hold three fingers on the screen for a moment to pause, change the volume or quit. With \u{201C}Save that!\u{201D} you can also save a video of the last \(Int(ClipRecorder.seconds)) seconds there. iOS asks if it may record the screen, and it uses a little more battery.")
        }
    }

    private var savesSection: some View {
        GlossSection {
            Toggle("Back up saves automatically", isOn: $autoBackup)
            BackupFolderRows()
        } header: {
            Text("Saves")
        } footer: {
            Text("When a game starts and its save has changed, HydrogenVM keeps a copy first. The last \(SaveBackup.automaticCount) stay on the game's Files & Saves page. Backups you make yourself are never removed. With a folder, such as one in iCloud Drive, all backups are copied there too. Once a backup has been copied, it is still there if you delete the game or lose this iPhone. Of the automatic ones, the last \(SaveBackup.automaticCount) of each save stay there. Copies leave out a game's cache, as iPhone backups do. The memory card of an Android game is copied.")
        }
    }

    private var moreSection: some View {
        GlossSection {
            NavigationLink("What's new") { WhatsNewView() }
            NavigationLink("Problem reports") {
                GlossForm { ProblemReportSettings().listRowBackground(GlossRow()) }
                    .glossList()
                    .navigationTitle("Problem reports")
                    .navigationBarTitleDisplayMode(.inline)
            }
            NavigationLink("Advanced") { AdvancedSettingsView() }
            NavigationLink("Check this iPhone") { DiagnosticsView() }
            NavigationLink("Thanks to") { ThanksView() }
            LabeledContent("Version", value: Self.version)
        } header: {
            Text("More")
        }
    }

    /// "1.0 (abc1234)": the app's version and the engine build in it.
    private static let version: String = {
        let short = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "?"
        return "\(short) (\(HVMSession.emulatorCommit.prefix(7)))"
    }()
}

/// Tools for finding out why a game fails.
private struct AdvancedSettingsView: View {
    @AppStorage(LibrarySettings.keepGoingKey) private var keepGoing = false
    @AppStorage("hvm.zombies") private var zombies = false
    @State private var testingAllGames = false

    var body: some View {
        GlossForm {
            Group { sections }.listRowBackground(GlossRow())
        }
        .glossList()
        .navigationTitle("Advanced")
        .navigationBarTitleDisplayMode(.inline)
        .sheet(isPresented: $testingAllGames) { BatchTestView(installedApps: LibraryStore.shared.apps) }
    }

    @ViewBuilder private var sections: some View {
        GlossSection {
            Toggle("Continue past missing functions", isOn: $keepGoing)
        } footer: {
            Text("A game that needs something HydrogenVM doesn't have yet carries on instead of stopping. It may misbehave later.")
        }
        GlossSection {
            Toggle("Name freed objects", isOn: $zombies)
        } footer: {
            Text("For crash reports: says which object was used after it was gone. Games run slower and use more memory.")
        }
        GlossSection {
            Button("Test all games…") { testingAllGames = true }
        } footer: {
            Text("Starts every game for a few seconds and lists which ones run.")
        }
    }
}

/// What others made that is in this app, with the words that their licenses ask for.
private struct ThanksView: View {
    var body: some View {
        List {
            GlossSection("AMD FidelityFX Super Resolution 1.0") {
                Text("\u{201C}Sharper 2D\u{201D} enlarges the picture with AMD's method, written anew for this app.").font(.old(15)).foregroundStyle(Gloss.ink)
                Text(Self.mit).font(.old(12)).foregroundStyle(Gloss.inkSoft).textSelection(.enabled)
            }
            .listRowBackground(GlossRow())
            GlossSection("Pictures, letters and sounds") {
                Text("stb_image, stb_truetype and stb_vorbis by Sean Barrett and others, dr_wav by David Reid, and minimp3 by lieff. All three gave their work to the public domain.").font(.old(15))
                    .foregroundStyle(Gloss.ink)
            }
            .listRowBackground(GlossRow())
        }
        .glossList()
        .navigationTitle("Thanks to")
        .navigationBarTitleDisplayMode(.inline)
    }

    private static let mit = """
        Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.

        Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

        The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

        THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
        """
}
