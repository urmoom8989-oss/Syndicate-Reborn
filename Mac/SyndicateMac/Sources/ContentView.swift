import SwiftUI
import UniformTypeIdentifiers

struct ContentView: View {
    @EnvironmentObject var store: Store
    @State private var password = ""
    @State private var importFor: Season?
    @State private var importing = false
    @State private var dropTargeted = false

    private let ipaType = UTType(filenameExtension: "ipa") ?? .data

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            header
            if !store.appleSilicon {
                Text("This Mac has an Intel processor. Fortnite's iOS app only runs on Apple Silicon (M1 or later).")
                    .foregroundColor(.red)
            }
            HStack(alignment: .top, spacing: 14) {
                pcBox
                controlsBox
            }
            seasonsList
            logBox
        }
        .padding(18)
        .fileImporter(isPresented: $importing, allowedContentTypes: [ipaType], allowsMultipleSelection: false) { result in
            if case .success(let urls) = result, let url = urls.first { store.install(url, into: importFor) }
        }
        .onDrop(of: [UTType.fileURL.identifier], isTargeted: $dropTargeted) { providers in
            for provider in providers {
                provider.loadItem(forTypeIdentifier: UTType.fileURL.identifier, options: nil) { item, _ in
                    guard let data = item as? Data, let url = URL(dataRepresentation: data, relativeTo: nil),
                          url.pathExtension.lowercased() == "ipa" else { return }
                    Task { @MainActor in store.install(url, into: nil) }
                }
            }
            return true
        }
        .overlay(dropTargeted ? RoundedRectangle(cornerRadius: 10).stroke(Color.accentColor, lineWidth: 3) : nil)
    }

    private var header: some View {
        HStack {
            VStack(alignment: .leading, spacing: 2) {
                Text("SYNDICATE").font(.system(size: 26, weight: .heavy))
                Text("for Mac: play Fortnite's iOS builds on your Syndicate PC").foregroundColor(.secondary)
            }
            Spacer()
            if store.busy { ProgressView().controlSize(.small) }
            Button("Logs") { store.openLogs() }
        }
    }

    private var pcBox: some View {
        GroupBox("Your PC") {
            VStack(alignment: .leading, spacing: 8) {
                TextField("PC address, e.g. 192.168.1.20", text: $store.pcAddress)
                HStack {
                    Button("Check connection") { Task { _ = await store.checkConnection() } }
                    Text(store.connection).font(.caption).foregroundColor(.secondary).lineLimit(2)
                }
                Divider()
                TextField("Syndicate account email", text: $store.email)
                HStack {
                    SecureField(store.hasPassword ? "Password saved (type to change)" : "Password", text: $password)
                    Button("Save") { store.savePassword(password); password = "" }
                }
                Text("Use an account that is not signed in on the PC: signing in on the Mac signs that account out there.")
                    .font(.caption).foregroundColor(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            .padding(6)
        }
        .frame(maxWidth: .infinity)
    }

    private var controlsBox: some View {
        GroupBox("Controls") {
            VStack(alignment: .leading, spacing: 8) {
                Picker("", selection: $store.controls) {
                    Text("Keyboard + mouse and controller").tag("both")
                    Text("Keyboard + mouse").tag("keyboard")
                    Text("Controller only").tag("controller")
                }
                .pickerStyle(.radioGroup)
                .labelsHidden()
                HStack {
                    Text("Mouse look")
                    Slider(value: $store.sensitivity, in: 0.2...3.0)
                }
                Toggle("Invert mouse look", isOn: $store.invertY)
                Text("WASD move, mouse look, click fire, right click aim, space jump. ` (grave accent) captures and releases the mouse. Builds before controller support use mouse clicks as taps.")
                    .font(.caption).foregroundColor(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            .padding(6)
        }
        .frame(width: 300)
    }

    private var seasonsList: some View {
        GroupBox("Seasons (drop an .ipa file anywhere on this window)") {
            ScrollView {
                VStack(spacing: 6) {
                    ForEach(Season.all) { season in
                        seasonRow(season)
                        if season != Season.all.last { Divider() }
                    }
                }
                .padding(6)
            }
        }
        .frame(maxHeight: .infinity)
    }

    private func seasonRow(_ season: Season) -> some View {
        let info = store.installs[season.id]
        return HStack {
            VStack(alignment: .leading, spacing: 2) {
                Text(season.title).font(.headline)
                if let info {
                    Text("Fortnite \(info.version) · \(info.pakFiles) pak files\(season.matchesPC(info.version) ? "" : " · the PC uses \(season.pcVersion)")")
                        .font(.caption).foregroundColor(season.matchesPC(info.version) ? .secondary : .orange)
                } else {
                    Text("No IPA yet (Fortnite \(season.pcVersion) for iOS)").font(.caption).foregroundColor(.secondary)
                }
            }
            Spacer()
            if info != nil {
                Button("Remove") { store.remove(season) }.disabled(store.busy)
                Button("Play") { store.play(season) }.disabled(store.busy)
            }
            Button(info == nil ? "Add IPA..." : "Replace IPA...") { importFor = season; importing = true }
                .disabled(store.busy)
        }
    }

    private var logBox: some View {
        GroupBox("Activity") {
            ScrollViewReader { reader in
                ScrollView {
                    VStack(alignment: .leading, spacing: 2) {
                        ForEach(Array(store.log.enumerated()), id: \.offset) { index, line in
                            Text(line).font(.system(.caption, design: .monospaced)).textSelection(.enabled).id(index)
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                .onChange(of: store.log.count) { count in if count > 0 { reader.scrollTo(count - 1, anchor: .bottom) } }
            }
            .frame(height: 120)
        }
    }
}

@main
struct SyndicateMacApp: App {
    @StateObject private var store = Store()

    var body: some Scene {
        WindowGroup("Syndicate") {
            ContentView()
                .environmentObject(store)
                .frame(minWidth: 820, minHeight: 640)
        }
    }
}
