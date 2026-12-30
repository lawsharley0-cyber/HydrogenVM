import SwiftUI
import UIKit

final class AppDelegate: NSObject, UIApplicationDelegate {
    func application(_ application: UIApplication,
                     didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]? = nil) -> Bool {
        HVMCrashJournal.installSignalHandlers()
        HVMEngine.installPlatformServices()
        OutgoingFile.deleteLeftovers()
        MainActor.assumeIsolated { GlossBars.install(dark: UITraitCollection.current.userInterfaceStyle == .dark) }
        #if COLD_START_URL_TEST && targetEnvironment(simulator)
        // Before any view exists: separates "the process never started" from "the link never
        // arrived" when the cold-start handoff regresses.
        ColdStartURLTest.record("launched", value: Bundle.main.bundleIdentifier ?? "unknown")
        #endif
        return true
    }

    func application(_ application: UIApplication, supportedInterfaceOrientationsFor window: UIWindow?) -> UIInterfaceOrientationMask {
        MainActor.assumeIsolated { OrientationLock.shared.mask }
    }
}

@main
struct HydrogenVMApp: App {
    @UIApplicationDelegateAdaptor(AppDelegate.self) private var delegate

    @State private var recoveredCrash: CrashReport?
    @Environment(\.scenePhase) private var phase
    private enum Page { case library, settings }
    @State private var packs = PackImport()
    @State private var page = Page.library
    @AppStorage("library.filter") private var filter = LibraryFilter.iphone
    @AppStorage("library.forceClassic") private var forceClassic = false
    private var androidHome: Bool {
        filter.usesAndroidHome(layout: layout, games: LibraryStore.shared.apps, forceClassic: forceClassic)
    }
    @AppStorage(LibrarySettings.layoutKey) private var layout = "icons"

    @ViewBuilder private func tab(_ title: String, _ symbol: String, _ own: Page) -> some View {
        if androidHome { Label(title, systemImage: symbol) }
        else { Label { Text(title) } icon: { Image(uiImage: GlossBars.tabIcon(symbol, isChosen: page == own)).renderingMode(.original) } }
    }

    var body: some Scene {
        WindowGroup {
            DeviceShell(era: androidHome ? .holo : .classic, atLibrary: page == .library,
                        library: { page = .library }, settings: { page = .settings }) {
                TabView(selection: $page) {
                    Tab(value: Page.library) { LibraryView(openSettings: { page = .settings }) } label: { tab("Library", "square.grid.2x2.fill", .library) }
                    Tab(value: Page.settings) { SettingsView() } label: { tab("Settings", "gearshape.fill", .settings) }
                }
                .glossBars()
            }
            .sheet(item: Bindable(packs).preview) { PackReview(candidate: $0) }
            .alert("Pack unavailable", isPresented: Binding(get: { packs.error != nil }, set: { if !$0 { packs.error = nil } })) {
                Button("OK") { packs.error = nil }
            } message: { Text(packs.error ?? "") }
            .environment(packs)
            .task {
                Enhancement.start()
                recoveredCrash = CrashReport.recover()
                await ProblemReporter.flushQueue()   // reports that couldn't be sent earlier
            }
            // At the start and each time the app comes to the front: backups that couldn't be copied before.
            .onChange(of: phase, initial: true) { _, phase in if phase == .active { BackupFolder.shared.run() } }
            .sheet(item: $recoveredCrash) { CrashReportView(report: $0) }
            // A `hydrogenvm://run/<id>` link from a Home Screen icon arrives here, both when the
            // app is already running and when the link is what launched it: a scene-based app
            // receives the launch URL through the scene's connection options, which SwiftUI
            // delivers as this URL action. The app delegate's `configurationForConnecting` is not
            // used: its connection options are not the URL handoff, and returning a scene
            // configuration there replaces SwiftUI's own scene delegate.
            // The link is queued before the library resolves it, and the library stays black
            // while one is pending, so a game link never flashes the library.
            // `.ipa` imports keep going to the library's own `.onOpenURL`.
            // A "Play <game>" shortcut (Add to Home Screen, GameShortcut) arrives as a user
            // activity; it takes the same route as a game link.
            .onContinueUserActivity(GameShortcut.activityType) { activity in
                if let url = GameShortcut.link(activityType: activity.activityType, userInfo: activity.userInfo) {
                    LaunchRouter.shared.open(url)
                }
            }
            .onOpenURL { url in
                if url.isFileURL, url.lastPathComponent.lowercased().hasSuffix(".hvmp.json") {
                    packs.open(.success(url))
                    return
                }
                guard url.scheme?.lowercased() == "hydrogenvm" else { return }
                LaunchRouter.shared.open(url)
                #if COLD_START_URL_TEST && targetEnvironment(simulator)
                // The contract with tools/test_cold_start_url.sh: the link arrived and is queued.
                ColdStartURLTest.record("queued", value: url.absoluteString)
                #endif
            }
        }
    }
}
