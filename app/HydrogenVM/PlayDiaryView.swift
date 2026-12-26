import Combine
import SwiftUI

/// The play diary: this week, the streak, every game's time, and the year as a picture to share. PlayDiary.swift counts.
struct PlayDiaryView: View {
    @State private var diary = PlayDiary()
    @State private var isLoaded = false
    /// There is a file: maybe one that can't be read.
    @State private var isThere = false
    /// Counted up each time the file changes: also by the visit that has just ended, which is written a moment later.
    @State private var changes = 0
    /// The day whose time is written over its bar. nil: the one with most.
    @State private var day: Date?
    @AppStorage(DiaryFile.offKey) private var isOff = false
    @State private var isClearing = false
    @State private var problem: String?

    var body: some View {
        List {
            if isLoaded && diary.visits.isEmpty { nothing }
            if !diary.visits.isEmpty { week; numbers; games; years }
            settings
        }
        .glossList()
        .navigationTitle("Play diary")
        .navigationBarTitleDisplayMode(.inline)
        .task(id: changes) { await load() }
        .onReceive(NotificationCenter.default.publisher(for: DiaryFile.changed).receive(on: RunLoop.main)) { _ in changes += 1 }
        .alert("Clear the diary?", isPresented: $isClearing) {
            Button("Clear It", role: .destructive) { change { try $0.clear() } }
            Button("Cancel", role: .cancel) {}
        } message: { Text("All of it is deleted from this iPhone. Your games and saves stay as they are.") }
        .alert("That didn't work", isPresented: Binding(get: { problem != nil }, set: { if !$0 { problem = nil } })) {
            Button("OK", role: .cancel) {}
        } message: { Text(problem ?? "") }
    }

    private func load() async {
        let now = await Task.detached(priority: .userInitiated) { (DiaryFile.usual.read(), DiaryFile.usual.isThere) }.value
        guard !Task.isCancelled else { return }   // the next one knows better
        (diary, isThere) = now
        isLoaded = true
    }
    private func change(_ work: @escaping @Sendable (DiaryFile) throws -> Void) {
        Task {
            problem = await Task.detached(priority: .userInitiated) { () -> String? in
                do { try work(.usual); return nil } catch { return error.localizedDescription }
            }.value
        }
    }

    // MARK: Sections

    private var nothing: some View {
        Section {
            ContentUnavailableView("Nothing here yet", systemImage: "book.closed", description: Text("Play something, and come back."))
        }
        .listRowBackground(Color.clear)
    }

    private var week: some View {
        let days = diary.lastDays(7), most = days.max { $0.seconds < $1.seconds }, total = days.reduce(0) { $0 + $1.seconds }
        let shown = days.first { $0.date == day } ?? most
        return Section {
            VStack(alignment: .leading, spacing: 14) {
                VStack(alignment: .leading, spacing: 0) {
                    Text(total > 0 ? PlayDiary.text(total) : "No games").font(.system(size: 34, weight: .semibold)).foregroundStyle(Gloss.ink)
                    Text("in the last 7 days").font(.subheadline).foregroundStyle(Gloss.inkSoft)
                }
                HStack(alignment: .bottom, spacing: 0) {
                    ForEach(days) { one in
                        DayBar(day: one, part: one.seconds / max(most?.seconds ?? 0, 1), isShown: one.date == shown?.date && one.seconds > 0)
                            .onTapGesture { day = one.date }
                    }
                }
            }
            .padding(.vertical, 6)
        }
        .listRowBackground(Gloss.card)
    }

    private var numbers: some View {
        let streak = diary.streaks(), all = diary.games.reduce(0) { $0 + $1.seconds }
        return Section {
            LabeledContent("Days in a row") { Text(streak.now == streak.best ? "\(streak.now)" : "\(streak.now), best \(streak.best)") }
                .accessibilityIdentifier("diary-streak")
            LabeledContent("In all", value: PlayDiary.text(all))
                .accessibilityIdentifier("diary-all")
        } footer: {
            if let first = diary.visits.map(\.start).min() { Text("Since \(first.formatted(date: .long, time: .omitted)).") }
        }
        .listRowBackground(Gloss.card)
    }

    private var games: some View {
        Section("Games") {
            ForEach(diary.games) { game in
                HStack(spacing: 12) {
                    GlossIcon(path: Self.icon(game.id), title: game.title, size: 40)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(game.title).foregroundStyle(Gloss.ink).lineLimit(1)
                        Text("\(game.visits) time\(game.visits == 1 ? "" : "s"), last \(game.last.formatted(.relative(presentation: .named)))").font(.footnote).foregroundStyle(Gloss.inkSoft)
                    }
                    Spacer(minLength: 8)
                    Text(PlayDiary.text(game.seconds)).font(.subheadline.monospacedDigit()).foregroundStyle(Gloss.ink)
                }
                .accessibilityElement(children: .combine)
                .accessibilityIdentifier("diary-game-\(game.id)")
                .swipeActions { Button("Forget", role: .destructive) { change { try $0.forget(game.id) } } }
            }
        }
        .listRowBackground(Gloss.card)
    }

    private var years: some View {
        Section {
            ForEach(diary.years(), id: \.self) { year in
                if let one = diary.year(year) {
                    NavigationLink { YearPage(year: one) } label: { Label("Your \(String(year)) in games", systemImage: "sparkles").foregroundStyle(Gloss.ink) }
                        .accessibilityIdentifier("diary-year-\(year)")
                }
            }
        }
        .listRowBackground(Gloss.card)
    }

    private var settings: some View {
        Section {
            Toggle("Keep a diary", isOn: Binding { !isOff } set: { isOff = !$0 }).accessibilityIdentifier("diary-keep")
            if isThere { Button("Clear the diary…", role: .destructive) { isClearing = true }.accessibilityIdentifier("diary-clear") }
        } footer: {
            Text("HydrogenVM keeps the diary on this iPhone and sends it nowhere. If you back up your iPhone, it is in there like the rest of the app. The time that a game is paused doesn't count.")
        }
        .listRowBackground(Gloss.card)
    }

    @MainActor static func icon(_ game: String) -> String? { LibraryStore.shared.apps.first { $0.info.bundleIdentifier == game }?.info.iconPath }
}

/// One day of the week. Only one of them says its time; a tap moves that to another.
private struct DayBar: View {
    let day: PlayDiary.Day
    /// 0...1 of the longest day.
    let part: Double
    let isShown: Bool
    private static let height = 96.0

    var body: some View {
        VStack(spacing: 6) {
            UnevenRoundedRectangle(topLeadingRadius: 4, topTrailingRadius: 4)
                .fill(Gloss.link)
                .frame(width: 22, height: day.seconds > 0 ? max(Self.height * part, 3) : 0)
                .overlay(alignment: .top) {
                    // Above the bar, and wider than it: the days stay the same distance apart. It takes no height, and what is in
                    // it stands on its bottom: on the bar's upper end.
                    if isShown {
                        Text(PlayDiary.text(day.seconds)).font(.caption.weight(.semibold)).foregroundStyle(Gloss.ink).fixedSize()
                            .padding(.bottom, 3).frame(height: 0, alignment: .bottom)
                    }
                }
                .frame(maxWidth: .infinity)
                .frame(height: Self.height + 20, alignment: .bottom)
            .overlay(alignment: .bottom) { Rectangle().fill(Gloss.rowRule).frame(height: 1) }
            Text(day.date.formatted(.dateTime.weekday(.abbreviated))).font(.caption2).foregroundStyle(Gloss.inkSoft)
        }
        .contentShape(.rect)
        .accessibilityElement()
        .accessibilityLabel(day.date.formatted(.dateTime.weekday(.wide)))
        .accessibilityValue(day.seconds > 0 ? PlayDiary.text(day.seconds) : "No games")
    }
}

/// A year as one picture.
private struct YearPage: View {
    let year: PlayDiary.Year
    @State private var sent: OutgoingFile?

    private var card: YearCard {
        YearCard(year: year, icons: year.games.prefix(YearCard.most).map { PlayDiaryView.icon($0.id).flatMap { AppIcon.cached($0) ?? AppIcon.load($0) } })
    }

    var body: some View {
        ScrollView {
            card.clipShape(.rect(cornerRadius: 22, style: .continuous)).shadow(color: .black.opacity(0.3), radius: 10, y: 4)
                .padding(20)
                .accessibilityElement(children: .combine)
                .accessibilityIdentifier("year-card")
            Button("Share this picture", systemImage: "square.and.arrow.up", action: share)
                .buttonStyle(GlossButtonStyle(kind: .blue)).padding(.horizontal, 20).padding(.bottom, 24)
                .accessibilityIdentifier("year-share")
        }
        .background(LinenBackground())
        .navigationTitle("Your \(String(year.year))")
        .navigationBarTitleDisplayMode(.inline)
        .sheet(item: $sent) { ShareSheet(items: [$0.url]) }
    }

    private func share() {
        let printer = ImageRenderer(content: card)
        printer.scale = 3
        guard let png = printer.uiImage?.pngData() else { return }
        sent = try? OutgoingFile(png, named: "My \(year.year) in games.png")
    }
}

private struct YearCard: View {
    static let most = 5
    let year: PlayDiary.Year
    let icons: [UIImage?]

    private func fact(_ number: String, _ text: String) -> some View {
        VStack(alignment: .leading, spacing: 1) {
            Text(number).font(.system(size: 20, weight: .bold)).lineLimit(1).minimumScaleFactor(0.6)
            Text(text).font(.system(size: 12)).opacity(0.8).lineLimit(3)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            VStack(alignment: .leading, spacing: 2) {
                Text("My \(String(year.year)) in games").font(.system(size: 17, weight: .semibold)).opacity(0.85)
                Text(PlayDiary.text(year.seconds)).font(.system(size: 50, weight: .bold)).lineLimit(1).minimumScaleFactor(0.5)
                Text("most of it \(year.hours.title)").font(.system(size: 15)).opacity(0.85)
            }
            VStack(alignment: .leading, spacing: 10) {
                ForEach(Array(year.games.prefix(Self.most).enumerated()), id: \.element.id) { index, game in
                    HStack(spacing: 10) {
                        Group {
                            if index < icons.count, let icon = icons[index] { Image(uiImage: icon).resizable() } else { Image(systemName: "gamecontroller.fill").resizable().scaledToFit().padding(8).background(.white.opacity(0.2)) }
                        }
                        .frame(width: 38, height: 38).clipShape(.rect(cornerRadius: 9, style: .continuous))
                        Text(game.title).font(.system(size: 16, weight: .semibold)).lineLimit(1)
                        Spacer(minLength: 6)
                        Text(PlayDiary.text(game.seconds)).font(.system(size: 15).monospacedDigit()).fixedSize()
                    }
                }
            }
            HStack(alignment: .top, spacing: 12) {
                fact("\(year.days)", year.days == 1 ? "day with a game" : "days with a game")
                fact("\(year.bestStreak)", year.bestStreak == 1 ? "day in a row" : "days in a row")
                fact(PlayDiary.text(year.longest.seconds), "at one go, \(year.longest.title)")
            }
            Text("HydrogenVM").font(.system(size: 12, weight: .semibold)).opacity(0.6)
        }
        .foregroundStyle(.white)
        .padding(24)
        .frame(width: 340, alignment: .leading)
        .background(LinearGradient(colors: [Color(red: 0.12, green: 0.26, blue: 0.47), Color(red: 0.07, green: 0.12, blue: 0.24)], startPoint: .top, endPoint: .bottom))
    }
}
