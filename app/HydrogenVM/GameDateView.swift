import SwiftUI

/// "Time machine": the day that a game thinks it is. The rules are in PlaySettings.swift (GameDate).
struct GameDateView: View {
    let app: InstalledApp
    @AppStorage private var days: Int

    init(app: InstalledApp) {
        self.app = app
        _days = AppStorage(wrappedValue: 0, PlaySettings.key(.dateDays, app.info.bundleIdentifier))
    }

    /// "Thu, Dec 24, 2026"
    static func text(_ days: Int) -> String { GameDate.date(days).formatted(.dateTime.weekday().day().month().year()) }

    private var date: Binding<Date> {
        Binding(get: { GameDate.date(days) }, set: { days = GameDate.days(to: $0) })
    }

    var body: some View {
        List {
            GlossSection {
                DatePicker("The game's day", selection: date, in: GameDate.range(), displayedComponents: .date)
                    .datePickerStyle(.compact)
                HStack {
                    Button("A day back", systemImage: "chevron.left") { days = GameDate.days(to: GameDate.date(days - 1)) }
                    Spacer()
                    Button("A day on") { days = GameDate.days(to: GameDate.date(days + 1)) }
                    Image(systemName: "chevron.right").foregroundStyle(Gloss.link).accessibilityHidden(true)
                }
                .buttonStyle(.borderless)
                if days != 0 {
                    Button("Back to today", systemImage: "arrow.uturn.backward") { days = 0 }
                        .accessibilityIdentifier("date-today")
                }
            } footer: {
                Text("Only the day moves. The time stays yours, and the game's days go on from there.")
            }
            .listRowBackground(Gloss.card)
            GlossSection("Go to the next") {
                ForEach(GameDate.Occasion.allCases) { occasion in
                    let there = GameDate.days(to: occasion.next())
                    Button { days = there } label: {
                        HStack {
                            Text(occasion.rawValue).foregroundStyle(Gloss.ink)
                            Spacer()
                            if there == days { Image(systemName: "checkmark").fontWeight(.bold).foregroundStyle(Gloss.link) }
                            else { Text(occasion.next().formatted(.dateTime.day().month())).font(.old(15)).foregroundStyle(Gloss.inkSoft) }
                        }
                        .contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                }
            }
            .listRowBackground(Gloss.card)
            GlossSection {
                Text("A game may give daily presents again, or show its Christmas levels. Some games lock something when the day goes back, so make a copy of your save first, under \u{201C}Who plays?\u{201D}. A game that asks its own server for the day still gets the real one.")
                    .font(.old(13)).foregroundStyle(Gloss.inkSoft)
            } header: { Text("Good to know") }
            .listRowBackground(Gloss.card)
        }
        .glossList()
        .navigationTitle("Time machine")
        .navigationBarTitleDisplayMode(.inline)
    }
}
