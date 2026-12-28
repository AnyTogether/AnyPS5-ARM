import AnyPS5Core
import AppKit
import SwiftUI

/// Settings › Emulators, as on Windows and Linux (AnyPS5 Desktop's lib/ui/emulator_pages.dart): a
/// row for each console, saying how far its setup is, and the console's own page behind it
/// (`Overlay.emulator`) with every step: the emulator, its BIOS, and an emulator installed on the
/// Mac to use instead. No page speaks of, or waits for, another console.
extension AppModel {
    /// Settings › Emulators, shown while Emulator games is on.
    func emulatorSettings() -> PanelCategory {
        var rows = RetroPlatform.allCases.map { platform in
            PanelRow(id: "emulator-\(platform.rawValue)", title: platform.label, detail: emulatorStatus(platform), symbol: "opticaldisc",
                     kind: .action(destructive: false) { [weak self] in self?.openEmulator(platform) })
        }
        rows.append(PanelRow(id: "retro-show-folders", title: TRetro.text(.retroShowFolders), symbol: "folder",
                             kind: .toggle(showsRetroFolders) { [weak self] value in self?.setShowRetroFolders(value) }))
        return PanelCategory(id: "emulators", title: TRetro.text(.retroEmulators), symbol: "opticaldisc", rows: rows)
    }

    /// The console's page, from Settings, a game that has no emulator yet or a game's settings;
    /// `closeEmulator()` returns there.
    func openEmulator(_ platform: RetroPlatform) {
        let from = overlay.map { ProfileReturn(overlay: $0, category: panelCategory, row: panelRow, inRows: panelInRows) }
        emulatorPage = platform
        open(.emulator)
        emulatorReturn = from
        panelRow = emulatorRows(platform).firstIndex(where: \.focusable) ?? 0
    }

    /// Back from the console's page: to the panel it was opened from, on the same row, or Home.
    func closeEmulator() {
        guard let back = emulatorReturn else { return closeOverlay() }
        emulatorReturn = nil
        withAnimation(Motion.overlay) {
            overlay = back.overlay
            panelCategory = back.category
            panelRow = back.row
            panelInRows = back.inRows
        }
        Sounds.shared.play(.back)
    }

    /// How far `platform`'s setup is, in a few words.
    func emulatorStatus(_ platform: RetroPlatform) -> String {
        let download = retroHostDownload
        func downloading(_ words: TRetro.Key, _ progress: RetroHostDownloads.Progress?) -> String {
            TRetro.format(words, Int((progress?.fraction ?? 0) * 100))
        }
        if platform == .ps1, download.downloading, download.asking == nil { return downloading(.retroHostDownloading, download.progress) }
        if platform == .ps2, download.asking === download.ps2 || download.ps2.downloading {
            return downloading(.retroHostPs2Downloading, download.progress ?? download.ps2.progress)
        }
        if playsInHost(platform) {
            return retroBios(platform)?.added == nil ? TRetro.format(.emulatorNeedsBios, platform.label) : TRetro.text(.emulatorReady)
        }
        return standaloneEmulator(platform) == nil ? TRetro.text(.emulatorNotSetUp) : TRetro.format(.emulatorPlaysIn, platform.emulator)
    }

    // MARK: The console's page

    func emulatorRows(_ platform: RetroPlatform) -> [PanelRow] {
        let chosen = chosenEmulator(platform)
        let instead = chosen == nil && hasOwnEmulator(platform)
        var rows = ownEmulatorRows(platform, chosen: chosen)
        rows.append(PanelRow(id: "retro-\(platform.rawValue)", title: instead ? TRetro.format(.emulatorUseInstead, platform.emulator) : platform.emulator,
                             detail: chosen ?? TRetro.text(.retroChooseExecutable), symbol: "app.dashed",
                             kind: .action(destructive: false) { [weak self] in self?.chooseStandaloneEmulator(platform) }))
        let unchecked = retroHostUnchecked != nil
        switch platform {
        case .ps1: rows += retroHostDownload.removeRows(uncheckedHost: unchecked)
        case .ps2: rows += retroHostDownload.ps2.removeRows(uncheckedHost: unchecked)
        case .ps3: break
        }
        return rows
    }

    /// The launcher's own emulator for `platform`: its setup, its BIOS and, where one on the Mac was
    /// `chosen` too, which of the two plays.
    private func ownEmulatorRows(_ platform: RetroPlatform, chosen: String?) -> [PanelRow] {
        let unchecked = retroHostUnchecked != nil
        let on = ownEmulatorOn(platform), there = ownEmulatorThere(platform)
        // Its games turned off with no other emulator to play them (Restore All): offered again.
        let used = on || chosen != nil
        var rows: [PanelRow] = []
        switch platform {
        case .ps1: rows = retroHostDownload.rows(uncheckedHost: unchecked, setUpBefore: retroHostDownload.ps1SetUp && used)
        case .ps2: rows = retroHostDownload.ps2.rows(uncheckedHost: unchecked, setUpBefore: used)
        case .ps3: break
        }
        if unchecked, there {
            rows.append(PanelRow(id: "retro-host-unchecked", title: TRetro.text(.retroHostUnchecked),
                                 detail: TRetro.text(.retroHostUncheckedDetail), symbol: "flask", kind: .info(""), wraps: true))
        }
        if let bios = retroBios(platform), hasOwnEmulator(platform), chosen == nil || on {
            rows.append(PanelRow(id: "emulator-bios", title: TRetro.format(.emulatorBios, platform.label),
                                 detail: bios.added.map { TRetro.format(.emulatorBiosAdded, $0) } ?? TRetro.text(.emulatorBiosMissing), symbol: "cpu",
                                 kind: .action(destructive: false) { [weak self] in self?.chooseRetroBios(platform) }))
        }
        if there, unchecked || chosen != nil {
            rows.append(PanelRow(id: "emulator-choice", title: TRetro.format(.emulatorPlayGamesIn, platform.label), symbol: "macwindow",
                                 kind: .choice(options: [TRetro.text(.emulatorThisWindow), platform.emulator], selected: on ? 0 : 1) { [weak self] option in
                self?.setOwnEmulator(platform, option == 0)
            }))
        }
        return rows
    }

    /// Whether the launcher's own emulator for `platform` is on this Mac: for PS1, the host set up
    /// from its page, or the unchecked host.
    private func ownEmulatorThere(_ platform: RetroPlatform) -> Bool {
        switch platform {
        case .ps1: return retroHostUnchecked != nil || retroHostDownload.ps1SetUp
        case .ps2: return retroHostInstall?.ps2Core != nil
        case .ps3: return false
        }
    }

    /// Whether the launcher has, or can download, an emulator of its own for `platform`.
    private func hasOwnEmulator(_ platform: RetroPlatform) -> Bool {
        ownEmulatorThere(platform) || (platform != .ps3 && retroHostDownload.offered && retroHostUnchecked == nil)
    }

    private func ownEmulatorOn(_ platform: RetroPlatform) -> Bool {
        switch platform {
        case .ps1: return preferences.retroHostPs1 == true
        case .ps2: return preferences.retroHostPs2 == true
        case .ps3: return false
        }
    }

    private func setOwnEmulator(_ platform: RetroPlatform, _ on: Bool) {
        switch platform {
        case .ps1: setRetroHostPs1(on)
        case .ps2: setRetroHostPs2(on)
        case .ps3: break
        }
    }

    // MARK: The BIOS

    /// The player's BIOS of `platform`, where the launcher's own emulator looks for it; nil for a
    /// console whose emulator here is not the launcher's own.
    func retroBios(_ platform: RetroPlatform) -> RetroBios? {
        switch platform {
        case .ps1: return RetroBios(platform: .ps1, folder: retroSystemFolder)
        case .ps2: return RetroBios(platform: .ps2, folder: retroPs2BiosFolder)
        case .ps3: return nil
        }
    }

    /// The BIOS step of a console's page, also offered on the error screen of a game that found
    /// none: the player chooses their own file, and it is checked and copied where the emulator
    /// looks (`RetroBios`). Said to the player however it ends.
    func chooseRetroBios(_ platform: RetroPlatform) {
        guard !choosingBios, let bios = retroBios(platform) else { return }
        choosingBios = true
        let title = TRetro.format(.emulatorBios, platform.label)
        let picked: URL?
        if let pickBios { picked = pickBios(title) } else { picked = chooseBiosFile(title) }
        guard let picked else {
            choosingBios = false
            return
        }
        Task { [weak self] in
            let result = await Task.detached(priority: .userInitiated) { Result { try bios.add(picked) } }.value
            self?.retroBiosChosen(platform, result)
        }
    }

    private func retroBiosChosen(_ platform: RetroPlatform, _ result: Result<Void, Error>) {
        choosingBios = false
        switch result {
        case .success:
            Sounds.shared.play(.unlocked)
            show(TRetro.format(.emulatorBiosReady, platform.label), symbol: "checkmark.circle.fill")
        case .failure(is NotABios):
            show(TRetro.format(.emulatorBiosWrong, platform.label), symbol: "exclamationmark.triangle.fill")
        case .failure(let error):
            show(TRetro.format(.emulatorBiosFailed, error.localizedDescription), symbol: "exclamationmark.triangle.fill")
        }
        objectWillChange.send()
    }

    private func chooseBiosFile(_ title: String) -> URL? {
        let panel = NSOpenPanel()
        panel.message = title
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        return panel.runModal() == .OK ? panel.url : nil
    }
}
