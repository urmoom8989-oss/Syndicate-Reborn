import Foundation
import Security

enum Paths {
    static let home = FileManager.default.homeDirectoryForCurrentUser
    /// ~/Library/Application Support/Syndicate: installed builds and the redirect settings.
    static let support = home.appendingPathComponent("Library/Application Support/Syndicate", isDirectory: true)
    static let builds = support.appendingPathComponent("Builds", isDirectory: true)
    /// Read by SyndicateRedirect.dylib inside the game.
    static let redirectSettings = support.appendingPathComponent("redirect.json")
    static let logs = home.appendingPathComponent("Library/Logs/Syndicate", isDirectory: true)

    static func seasonFolder(_ season: Season) -> URL { builds.appendingPathComponent(season.id, isDirectory: true) }

    /// A file shipped inside Syndicate.app (Contents/Resources).
    static func resource(_ name: String) -> URL? {
        guard let url = Bundle.main.resourceURL?.appendingPathComponent(name),
              FileManager.default.fileExists(atPath: url.path) else { return nil }
        return url
    }
}

struct ToolError: LocalizedError {
    let message: String
    var errorDescription: String? { message }
}

/// Runs a command-line tool and returns its output and exit status.
@discardableResult
func runTool(_ path: String, _ arguments: [String], allowFailure: Bool = false) throws -> (output: String, status: Int32) {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: path)
    process.arguments = arguments
    let pipe = Pipe()
    process.standardOutput = pipe
    process.standardError = pipe
    try process.run()
    // Read before waiting: a full pipe would otherwise block the tool forever.
    let data = pipe.fileHandleForReading.readDataToEndOfFile()
    process.waitUntilExit()
    let output = String(data: data, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
    if process.terminationStatus != 0 && !allowFailure {
        let name = URL(fileURLWithPath: path).lastPathComponent
        throw ToolError(message: "\(name) failed (\(process.terminationStatus)): \(output.isEmpty ? arguments.joined(separator: " ") : output)")
    }
    return (output, process.terminationStatus)
}

/// The Syndicate account password, kept in the login keychain (never in a file).
enum Keychain {
    private static let service = "Syndicate for Mac"

    static func password(for account: String) -> String? {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne,
        ]
        var item: CFTypeRef?
        guard SecItemCopyMatching(query as CFDictionary, &item) == errSecSuccess, let data = item as? Data else { return nil }
        return String(data: data, encoding: .utf8)
    }

    static func save(_ password: String, for account: String) {
        let base: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
        ]
        SecItemDelete(base as CFDictionary)
        guard !password.isEmpty else { return }
        var add = base
        add[kSecValueData as String] = Data(password.utf8)
        SecItemAdd(add as CFDictionary, nil)
    }
}
