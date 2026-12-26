import SwiftUI

/// iOS's own sheet for sending something on.
struct ShareSheet: UIViewControllerRepresentable {
    let items: [Any]
    /// True: something in it has taken them. False: it was closed without.
    let ended: (@MainActor (Bool) -> Void)?

    init(items: [Any], ended: (@MainActor (Bool) -> Void)? = nil) {
        self.items = items
        self.ended = ended
    }

    func makeUIViewController(context: Context) -> UIActivityViewController {
        let sheet = UIActivityViewController(activityItems: items, applicationActivities: nil)
        sheet.completionWithItemsHandler = { @Sendable [ended] activity, isDone, _, _ in
            // What was given up half-way leads back to the sheet.
            guard isDone || activity == nil else { return }
            Task { @MainActor in ended?(isDone) }
        }
        return sheet
    }

    func updateUIViewController(_ uiViewController: UIActivityViewController, context: Context) {}
}

extension View {
    /// For a file that was made only to be sent. SwiftUI may go on holding it when iOS's sheet closes itself, by its button.
    func shareSheet(_ file: Binding<OutgoingFile?>) -> some View {
        sheet(item: file) { sent in
            ShareSheet(items: [sent.url]) { isDone in
                if isDone { sent.handOn() } else { sent.delete() }
                if file.wrappedValue === sent { file.wrappedValue = nil }
            }
        }
    }
}
