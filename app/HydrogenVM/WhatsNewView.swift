import SwiftUI

/// What changed for the player, newest first. Add an entry at the top with every update players get.
struct WhatsNew: Identifiable, Equatable {
    struct Item: Identifiable, Equatable { let icon: String; let title: String; let text: String; var id: String { title } }
    /// The day, as year-month-day; also remembers which updates were seen.
    let id: String
    let date: String
    let items: [Item]

    static let seenKey = "whatsNew.seen"

    static let all: [WhatsNew] = [
        WhatsNew(id: "2026-12-22", date: "December 2026", items: [
            Item(icon: "paintbrush", title: "Mods", text: "Give a game new pictures, sounds or levels from a .zip. Your game and your save stay as they were."),
            Item(icon: "clock.arrow.circlepath", title: "Automatic backups", text: "When a game starts, its save is copied first. Go back any time from Files & Saves."),
            Item(icon: "arrow.down.app", title: "Safer updates", text: "A game\u{2019}s save stays where it is while the game is updated. Before, an Android update that came with its own data file could remove it."),
            Item(icon: "folder", title: "A new Files screen", text: "Backups first, then your saves. Search, sort, select several files, and share a backup."),
            Item(icon: "square.grid.2x2", title: "A simpler app", text: "Two tabs, Library and Settings, and one page for each game."),
            Item(icon: "gamecontroller", title: "More games run", text: "Hundreds of system functions were added, so fewer games stop with \u{201C}Missing function\u{201D}. Random levels now come out as on a real phone."),
        ]),
    ]

    /// Shown by itself once after an update, and never on a first install: nothing is new then.
    static func shouldShow(seen: String, hasGames: Bool) -> Bool { hasGames && seen < (all.first?.id ?? "") }
}

struct WhatsNewView: View {
    var body: some View {
        List {
            ForEach(WhatsNew.all) { update in
                Section(update.date) {
                    ForEach(update.items) { item in
                        Label {
                            VStack(alignment: .leading, spacing: 3) {
                                Text(item.title).fontWeight(.semibold).foregroundStyle(Gloss.ink)
                                Text(item.text).font(.subheadline).foregroundStyle(Gloss.inkSoft)
                            }
                        } icon: { Image(systemName: item.icon).foregroundStyle(Gloss.link) }
                        .padding(.vertical, 4)
                        .accessibilityElement(children: .combine)
                    }
                }
                .listRowBackground(Gloss.card)
            }
        }
        .glossList()
        .navigationTitle("What's New")
        .navigationBarTitleDisplayMode(.inline)
    }
}

/// `WhatsNewView` by itself after an update.
struct WhatsNewSheet: View {
    @Environment(\.dismiss) private var dismiss
    var body: some View {
        NavigationStack {
            WhatsNewView().toolbar { ToolbarItem(placement: .confirmationAction) { Button("Done") { dismiss() } } }
        }
    }
}
