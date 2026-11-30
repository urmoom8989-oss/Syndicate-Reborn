import AppKit
import Foundation

/// The app's state: the PC to play on, the account, controls, and what is installed for each season.
@MainActor
final class Store: ObservableObject {
    @Published var pcAddress: String { didSet { UserDefaults.standard.set(pcAddress, forKey: "pcAddress") } }
    @Published var email: String { didSet { UserDefaults.standard.set(email, forKey: "email") } }
    @Published var controls: String { didSet { UserDefaults.standard.set(controls, forKey: "controls") } }
    @Published var sensitivity: Double { didSet { UserDefaults.standard.set(sensitivity, forKey: "sensitivity") } }
    @Published var invertY: Bool { didSet { UserDefaults.standard.set(invertY, forKey: "invertY") } }
    @Published var hasPassword = false
    @Published var installs: [String: InstallInfo] = [:]
    @Published var busy = false
    @Published var connection = "Not checked yet"
    @Published var log: [String] = []

    static let backendPort = 3551

    init() {
        let defaults = UserDefaults.standard
        pcAddress = defaults.string(forKey: "pcAddress") ?? ""
        email = defaults.string(forKey: "email") ?? ""
        controls = defaults.string(forKey: "controls") ?? "both"
        sensitivity = defaults.object(forKey: "sensitivity") as? Double ?? 1.0
        invertY = defaults.bool(forKey: "invertY")
        hasPassword = !email.isEmpty && Keychain.password(for: email) != nil
        refresh()
    }

    var appleSilicon: Bool {
        var value: Int32 = 0
        var size = MemoryLayout<Int32>.size
        return sysctlbyname("hw.optional.arm64", &value, &size, nil, 0) == 0 && value == 1
    }

    func refresh() {
        var found: [String: InstallInfo] = [:]
        for season in Season.all { if let info = Installer.installed(season) { found[season.id] = info } }
        installs = found
    }

    func say(_ line: String) {
        let stamp = DateFormatter.localizedString(from: Date(), dateStyle: .none, timeStyle: .medium)
        log.append("[\(stamp)] \(line)")
        if log.count > 300 { log.removeFirst(log.count - 300) }
    }

    func savePassword(_ password: String) {
        guard !email.isEmpty else { say("Enter the account's email first."); return }
        Keychain.save(password, for: email)
        hasPassword = Keychain.password(for: email) != nil
        say(hasPassword ? "Password saved in your keychain." : "Password removed.")
    }

    func install(_ ipa: URL, into season: Season?) {
        guard !busy else { return }
        guard appleSilicon else { say("This Mac has an Intel processor: iOS apps only run on Apple Silicon (M1 or later)."); return }
        busy = true
        let report: (String) -> Void = { line in Task { @MainActor in self.say(line) } }
        Task.detached(priority: .userInitiated) {
            do {
                let (done, _) = try Installer.install(ipa: ipa, into: season, log: report)
                await MainActor.run { self.refresh(); self.busy = false; self.say("Ready: press Play on \(done.title).") }
            } catch {
                await MainActor.run { self.busy = false; self.say("Could not install \(ipa.lastPathComponent): \(error.localizedDescription)") }
            }
        }
    }

    func remove(_ season: Season) {
        do { try Installer.remove(season); say("Removed \(season.title).") }
        catch { say("Could not remove \(season.title): \(error.localizedDescription)") }
        refresh()
    }

    /// The PC's backend answers GET / with {"status":"ok"} when it is running and lets this Mac in.
    func checkConnection() async -> Bool {
        let host = pcAddress.trimmingCharacters(in: .whitespaces)
        guard !host.isEmpty, let url = URL(string: "http://\(host):\(Store.backendPort)/") else {
            connection = "Enter your PC's address (Settings on the PC: Network, IPv4 address, like 192.168.1.20)."
            return false
        }
        var request = URLRequest(url: url)
        request.timeoutInterval = 4
        do {
            let (data, response) = try await URLSession.shared.data(for: request)
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            if status == 403 {
                connection = "Your PC turned this Mac away: Syndicate is in Offline mode there. Switch it to ONLINE."
                return false
            }
            let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
            if json?["status"] as? String == "ok" {
                connection = "Connected to Syndicate on \(host)."
                return true
            }
            connection = "Something answered on \(host):\(Store.backendPort), but it is not Syndicate (HTTP \(status))."
        } catch {
            connection = "Cannot reach \(host):\(Store.backendPort). Is Syndicate open on the PC, on the same network, and allowed through Windows Firewall?"
        }
        return false
    }

    func play(_ season: Season) {
        guard let info = installs[season.id] else { return }
        guard !email.isEmpty, let password = Keychain.password(for: email) else {
            say("Enter the email and password of your Syndicate account (one that is not signed in on the PC) and press Save.")
            return
        }
        Task {
            guard await checkConnection() else { say(connection); return }
            do { try writeRedirectSettings() } catch { say("Could not save the redirect settings: \(error.localizedDescription)"); return }
            let configuration = NSWorkspace.OpenConfiguration()
            configuration.activates = true
            configuration.arguments = [
                "-epicapp=Fortnite", "-epicenv=Prod", "-epiclocale=en-us", "-epicportal",
                "-AUTH_TYPE=epic", "-AUTH_LOGIN=\(email)", "-AUTH_PASSWORD=\(password)",
            ]
            let app = info.appURL(in: Paths.seasonFolder(season))
            say("Starting Fortnite \(info.version) (\(season.title)). On the PC, \(season.title) must be running in Syndicate.")
            NSWorkspace.shared.openApplication(at: app, configuration: configuration) { _, error in
                if let error {
                    Task { @MainActor in self.say("Fortnite did not start: \(error.localizedDescription)") }
                }
            }
        }
    }

    private func writeRedirectSettings() throws {
        try FileManager.default.createDirectory(at: Paths.support, withIntermediateDirectories: true)
        let settings: [String: Any] = [
            "host": pcAddress.trimmingCharacters(in: .whitespaces),
            "port": Store.backendPort,
            "controls": controls,
            "sensitivity": sensitivity,
            "invertY": invertY,
        ]
        let data = try JSONSerialization.data(withJSONObject: settings, options: [.prettyPrinted])
        try data.write(to: Paths.redirectSettings, options: .atomic)
    }

    func openLogs() {
        try? FileManager.default.createDirectory(at: Paths.logs, withIntermediateDirectories: true)
        NSWorkspace.shared.open(Paths.logs)
    }
}
