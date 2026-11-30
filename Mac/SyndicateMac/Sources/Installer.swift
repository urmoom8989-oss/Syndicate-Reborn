import Foundation

/// What is installed for a season (Builds/<season>/install.json next to the app).
struct InstallInfo: Codable {
    var version: String
    var ipaName: String
    var appName: String
    var pakFiles: Int
    var pakBytes: Int64
    var installedAt: Date

    func appURL(in folder: URL) -> URL { folder.appendingPathComponent(appName, isDirectory: true) }
}

/// Turns a Fortnite iOS IPA into an app this Mac can start:
/// unzip, check it is decrypted, mark every binary as Mac Catalyst (how iPad apps run on Apple Silicon), add
/// SyndicateRedirect.dylib, allow plain-HTTP to the PC, and sign it for this Mac.
enum Installer {
    static let redirectLibrary = "SyndicateRedirect.dylib"

    static func install(ipa: URL, into chosen: Season?, log: @escaping (String) -> Void) throws -> (Season, InstallInfo) {
        guard let patcher = Paths.resource("syndicate-patch"), let library = Paths.resource(redirectLibrary) else {
            throw ToolError(message: "Syndicate.app is missing syndicate-patch or \(redirectLibrary). Build it again with Mac/build.sh.")
        }
        let files = FileManager.default
        try files.createDirectory(at: Paths.builds, withIntermediateDirectories: true)
        let staging = Paths.builds.appendingPathComponent(".install-\(UUID().uuidString)", isDirectory: true)
        try files.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? files.removeItem(at: staging) }

        log("Unpacking \(ipa.lastPathComponent) (a full IPA is several GB; this takes a while)...")
        try runTool("/usr/bin/ditto", ["-x", "-k", ipa.path, staging.path])
        let payload = staging.appendingPathComponent("Payload", isDirectory: true)
        guard let appName = try files.contentsOfDirectory(atPath: payload.path).first(where: { $0.hasSuffix(".app") }) else {
            throw ToolError(message: "\(ipa.lastPathComponent) is not an iOS app (no Payload/*.app inside).")
        }
        let app = payload.appendingPathComponent(appName, isDirectory: true)
        let plistURL = app.appendingPathComponent("Info.plist")
        var format = PropertyListSerialization.PropertyListFormat.binary
        guard var info = try PropertyListSerialization.propertyList(from: Data(contentsOf: plistURL), options: [.mutableContainersAndLeaves], format: &format) as? [String: Any],
              let executableName = info["CFBundleExecutable"] as? String else {
            throw ToolError(message: "The app's Info.plist could not be read.")
        }
        let version = (info["CFBundleShortVersionString"] as? String) ?? "?"
        guard let detected = Season.forVersion(version) ?? chosen else {
            throw ToolError(message: "This IPA is Fortnite \(version); Syndicate for Mac plays Chapter 1 Season 3 to Chapter 2 Season 3.")
        }
        let season = chosen ?? detected
        if season != detected { log("Warning: this IPA is Fortnite \(version), which is \(detected.title), not \(season.title).") }
        if !season.matchesPC(version) {
            log("Warning: the PC plays \(season.title) as \(season.pcVersion). The Mac can only join a match server of the same version as the IPA (\(version)).")
        }
        log("Fortnite \(version) for \(season.title).")

        let executable = app.appendingPathComponent(executableName)
        let check = try runTool(patcher.path, ["check", executable.path], allowFailure: true)
        if check.status == 2 {
            throw ToolError(message: "This IPA is encrypted (an App Store copy). Only a decrypted IPA can run on the Mac.")
        }
        if check.status != 0 { throw ToolError(message: "The game's executable could not be read: \(check.output)") }

        // Game data: a full IPA carries the .pak files; the small App Store one downloaded them from Epic at first
        // start, which no longer works.
        var pakFiles = 0
        var pakBytes: Int64 = 0
        if let walker = files.enumerator(at: app, includingPropertiesForKeys: [.fileSizeKey]) {
            for case let url as URL in walker where url.pathExtension.lowercased() == "pak" {
                pakFiles += 1
                pakBytes += Int64((try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0)
            }
        }
        if pakFiles == 0 {
            log("Warning: this IPA has no game data (.pak files). Fortnite will try to download it from Epic, which no longer works: use a full IPA.")
        } else {
            log("Game data: \(pakFiles) pak files, \(ByteCountFormatter.string(fromByteCount: pakBytes, countStyle: .file)).")
        }

        // Parts an iOS install has that the Mac does not use (and that would stop it from being signed).
        for name in ["_CodeSignature", "embedded.mobileprovision", "SC_Info", "PlugIns", "Watch", "WatchKitSupport", "Extensions"] {
            try? files.removeItem(at: app.appendingPathComponent(name))
        }

        log("Adding the Syndicate redirect...")
        let frameworks = app.appendingPathComponent("Frameworks", isDirectory: true)
        try files.createDirectory(at: frameworks, withIntermediateDirectories: true)
        let injected = frameworks.appendingPathComponent(redirectLibrary)
        try? files.removeItem(at: injected)
        try files.copyItem(at: library, to: injected)

        log("Converting the game for the Mac...")
        let binaries = machOFiles(in: app)
        for binary in binaries { try runTool(patcher.path, ["catalyst", binary.path]) }
        try runTool(patcher.path, ["inject", executable.path, "@executable_path/Frameworks/\(redirectLibrary)"])

        info["CFBundleIdentifier"] = season.bundleIdentifier
        info["CFBundleDisplayName"] = "Fortnite (\(season.title))"
        info["LSApplicationCategoryType"] = "public.app-category.games"
        info["NSLocalNetworkUsageDescription"] = "Fortnite connects to the Syndicate server on your PC."
        for key in ["UISupportedDevices", "UIRequiredDeviceCapabilities"] { info.removeValue(forKey: key) }
        var transport = (info["NSAppTransportSecurity"] as? [String: Any]) ?? [:]
        transport["NSAllowsArbitraryLoads"] = true // the PC's backend is plain HTTP on the home network
        transport["NSAllowsLocalNetworking"] = true
        info["NSAppTransportSecurity"] = transport
        try PropertyListSerialization.data(fromPropertyList: info, format: .xml, options: 0).write(to: plistURL)

        log("Signing for this Mac...")
        // Nested code first (deepest paths first), then the app itself.
        var nested: [URL] = []
        var frameworkBundles = Set<String>()
        for binary in binaries where binary.path != executable.path {
            if let bundle = enclosingFramework(of: binary, app: app) {
                if frameworkBundles.insert(bundle.path).inserted { nested.append(bundle) }
            } else {
                nested.append(binary)
            }
        }
        nested.sort { $0.pathComponents.count > $1.pathComponents.count }
        for item in nested { try runTool("/usr/bin/codesign", ["--force", "--sign", "-", "--timestamp=none", item.path]) }
        try runTool("/usr/bin/codesign", ["--force", "--sign", "-", "--timestamp=none", app.path])
        try? runTool("/usr/bin/xattr", ["-cr", app.path])

        let folder = Paths.seasonFolder(season)
        try? files.removeItem(at: folder)
        try files.createDirectory(at: folder, withIntermediateDirectories: true)
        let finalName = "Fortnite \(season.title).app"
        try files.moveItem(at: app, to: folder.appendingPathComponent(finalName, isDirectory: true))
        let record = InstallInfo(version: version, ipaName: ipa.lastPathComponent, appName: finalName, pakFiles: pakFiles,
                                 pakBytes: pakBytes, installedAt: Date())
        try JSONEncoder().encode(record).write(to: folder.appendingPathComponent("install.json"))
        log("\(season.title) is installed.")
        return (season, record)
    }

    static func installed(_ season: Season) -> InstallInfo? {
        let folder = Paths.seasonFolder(season)
        guard let data = try? Data(contentsOf: folder.appendingPathComponent("install.json")),
              let info = try? JSONDecoder().decode(InstallInfo.self, from: data),
              FileManager.default.fileExists(atPath: info.appURL(in: folder).path) else { return nil }
        return info
    }

    static func remove(_ season: Season) throws {
        try FileManager.default.removeItem(at: Paths.seasonFolder(season))
    }

    /// Every 64-bit or fat Mach-O file in the app (executables, dylibs, framework binaries).
    static func machOFiles(in app: URL) -> [URL] {
        var found: [URL] = []
        let keys: [URLResourceKey] = [.isRegularFileKey, .isSymbolicLinkKey, .fileSizeKey]
        guard let walker = FileManager.default.enumerator(at: app, includingPropertiesForKeys: keys) else { return found }
        for case let url as URL in walker {
            guard let values = try? url.resourceValues(forKeys: Set(keys)), values.isRegularFile == true,
                  values.isSymbolicLink != true, (values.fileSize ?? 0) >= 4096 else { continue }
            let ext = url.pathExtension.lowercased()
            if ["pak", "ucas", "utoc", "sig", "png", "jpg", "ttf", "otf", "json", "plist", "txt", "nib", "car", "metallib", "ushaderbytecode", "bin"].contains(ext) { continue }
            if isMachO(url) { found.append(url) }
        }
        return found
    }

    static func isMachO(_ url: URL) -> Bool {
        guard let handle = try? FileHandle(forReadingFrom: url) else { return false }
        defer { try? handle.close() }
        let bytes = [UInt8](handle.readData(ofLength: 4))
        guard bytes.count == 4 else { return false }
        let magic = UInt32(bytes[0]) | UInt32(bytes[1]) << 8 | UInt32(bytes[2]) << 16 | UInt32(bytes[3]) << 24
        return magic == 0xfeedfacf || magic == 0xbebafeca || magic == 0xbfbafeca // arm64, fat, fat64
    }

    private static func enclosingFramework(of binary: URL, app: URL) -> URL? {
        var url = binary.deletingLastPathComponent()
        while url.path.count > app.path.count {
            if url.pathExtension == "framework" { return url }
            url = url.deletingLastPathComponent()
        }
        return nil
    }
}
