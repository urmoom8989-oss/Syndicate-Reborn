import Foundation

/// The seasons Syndicate for Mac can play: each takes the Fortnite iOS IPA of the same version the PC runs for it.
/// iOS builds exist from Chapter 1 Season 3 to Chapter 2 Season 3 (13.40, the last one).
struct Season: Identifiable, Hashable {
    let chapter: Int
    let number: Int
    /// Fortnite's major version for the season (3 to 10 in Chapter 1, 11 to 13 in Chapter 2).
    let major: Int
    /// The version the PC's Syndicate launcher uses for this season. The IPA must be the same version, or the
    /// match server turns the Mac away.
    let pcVersion: String

    var id: String { "s\(major)" }
    var title: String {
        if chapter == 2 { return "Chapter 2 Season \(number)" }
        return number == 10 ? "Season X" : "Season \(number)"
    }
    var bundleIdentifier: String { "com.syndicate.mac.fortnite.s\(major)" }

    static let all: [Season] = [
        Season(chapter: 1, number: 3, major: 3, pcVersion: "3.5"),
        Season(chapter: 1, number: 4, major: 4, pcVersion: "4.5"),
        Season(chapter: 1, number: 5, major: 5, pcVersion: "5.10"),
        Season(chapter: 1, number: 6, major: 6, pcVersion: "6.20"),
        Season(chapter: 1, number: 7, major: 7, pcVersion: "7.40"),
        Season(chapter: 1, number: 8, major: 8, pcVersion: "8.50"),
        Season(chapter: 1, number: 9, major: 9, pcVersion: "9.40"),
        Season(chapter: 1, number: 10, major: 10, pcVersion: "10.40"),
        Season(chapter: 2, number: 1, major: 11, pcVersion: "11.00"),
        Season(chapter: 2, number: 2, major: 12, pcVersion: "12.50"),
        Season(chapter: 2, number: 3, major: 13, pcVersion: "13.40"),
    ]

    /// The season of a Fortnite version such as "13.40" or "12.41.0".
    static func forVersion(_ version: String) -> Season? {
        guard let major = Int(version.split(separator: ".").first ?? "") else { return nil }
        return all.first { $0.major == major }
    }

    /// "13.40.0" and "13.40" are the same build; any 12.x is the 12.50 slot and any 13.x the 13.40 slot, like the PC.
    func matchesPC(_ version: String) -> Bool {
        if major == 12 || major == 13 { return Season.forVersion(version) == self }
        let parts = version.split(separator: ".").map(String.init)
        let wanted = pcVersion.split(separator: ".").map(String.init)
        guard parts.count >= 2, wanted.count >= 2 else { return false }
        return Int(parts[0]) == Int(wanted[0]) && (Int(parts[1]) ?? -1) == (Int(wanted[1]) ?? -2)
    }
}
