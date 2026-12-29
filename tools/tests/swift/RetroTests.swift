import Foundation

@main struct RetroTests {
    static func main() {
        var waves: Set<Data> = []
        for era in DeviceEra.allCases {
            for cue in DeviceCue.allCases {
                let data = cue.wave(era)
                precondition(data.count > 100 && data.prefix(4) == Data("RIFF".utf8))
                precondition(data[8..<12] == Data("WAVE".utf8))
                let size = data[40..<44].reversed().reduce(0) { $0 * 256 + Int($1) }
                precondition(size + 44 == data.count && size % 2 == 0)
                precondition(data == cue.wave(era) && waves.insert(data).inserted)
            }
        }
        func result(_ input: String) -> String {
            var m = PocketMath()
            for key in input { m.press(String(key)) }
            return m.display
        }
        precondition(result("1.5×4=") == "6")
        precondition(result("5÷0=") == "Error")
        precondition(result("8÷0=C9−2=") == "7")
        precondition(result("3+4+5=") == "12")
        precondition(result("4±×2=") == "-8")
        precondition(result("1..25+2=") == "3.25")
        precondition(PocketLink.phone("+1 555-0100", message: false)?.absoluteString == "tel:+15550100")
        precondition(PocketLink.phone("", message: true) == nil)
        precondition(PocketLink.web(" example.org ")?.scheme == "https")
        for bad in ["file:///tmp", "javascript:alert(1)", "https://user:pass@example.com", "tel://1234"] {
            precondition(PocketLink.web(bad) == nil)
        }
        print("retro: \(waves.count) original PCM cues, calculator and handoffs passed")
    }
}
