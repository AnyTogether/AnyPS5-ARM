import AnyPS5Core
import Foundation

/// A core package as an emulator of its own, as on Windows and Linux (AnyPS5 Desktop's
/// lib/ui/retro_host/retro_host_core_download_model.dart): today the PS2 emulator, LRPS2, which the
/// player adds beside the installed host from the host's own release and removes again
/// (protocol.md "Finding and checking the host", "Adding a core package"). A player who never adds
/// it never downloads it. It moves with the host: a host update puts in place the same packages
/// from the new release (`RetroHostDownloads.download()`). Where there is no host yet, or the
/// installed one's release has no such package, as 1.0.0, the newest release's host comes with it.
@MainActor
final class RetroHostCoreDownloads {
    /// The host download the package is added beside.
    private unowned let host: RetroHostDownloads
    let core: RetroHostCorePackage

    init(host: RetroHostDownloads, core: RetroHostCorePackage) {
        self.host = host
        self.core = core
    }

    private var app: AppModel { host.app }

    /// Whether the package is added beside the installed host, as the host's last look found it.
    var installed: Bool { host.installed != nil && host.installedCores.contains(core) }

    /// Whether `release`, signed as `version`, lists the package for this system; what it holds is
    /// checked against the signed sums when it is fetched.
    func isIn(_ release: RetroHostUpstreamRelease, _ version: RetroHostVersion) -> Bool {
        host.store.system.map { release.named(core.zipName(version, $0)) != nil } ?? false
    }

    /// Why the last download failed; a sentence, or nil.
    private(set) var error: String?
    /// The installed host's release could not be found on GitHub, or lacks the package.
    private(set) var notYet = false

    /// How a download for it ended, its own or the host's (`RetroHostDownloads.asking`).
    func ended(_ reason: String?, notYet: Bool = false) {
        error = reason
        self.notYet = notYet
    }

    private(set) var progress: RetroHostDownloads.Progress?
    private var task: Task<Void, Never>?
    var downloading: Bool { task != nil }
    /// The checked files are being written beside the host: past the point of stopping.
    private(set) var placing = false
    private var removing = false
    /// The last half percent of the download the row was drawn at.
    private var shownStep = -1

    /// A download or a removal is under way: the host is not downloaded meanwhile.
    var busy: Bool { downloading || removing }

    /// Whether a change to the host's folder must wait: the host or this package is being changed,
    /// or the launcher is going.
    private var blocked: Bool { busy || host.downloading || host.installing || host.closed }

    /// Sets the emulator up. Without a host that can take it, the newest one comes with it
    /// (`RetroHostDownloads.download()`); otherwise downloads the package from the installed host's
    /// release, checks it against the SHA256SUMS kept beside the host and adds it there, the host kept
    /// for the next game shut down first. The first one added turns its games on. Runs only when the
    /// player selected it; said to the player however it ends.
    func add() {
        guard !blocked, let releases = host.releases else { return }
        guard host.installed != nil, host.broken == nil, host.offeredCores.contains(core) else {
            return host.download(asking: self, turnOn: true)
        }
        if host.hostInUse { return app.show(TRetro.text(.retroHostPs2CloseGame), symbol: "opticaldisc") }
        host.keepPs1SetUp()
        ended(nil)
        progress = RetroHostDownloads.Progress(phase: .looking)
        app.objectWillChange.send()
        task = Task { [weak self] in await self?.run(releases) }
    }

    private func run(_ releases: @Sendable () async throws -> [RetroHostUpstreamRelease]) async {
        defer {
            host.installing = false
            placing = false
            task = nil
            progress = nil
            app.objectWillChange.send()
        }
        do {
            let store = host.store
            let tag = store.installedTag
            let release = try await releases().first { $0.tag == tag }
            try Task.checkCancellation()
            shownStep = -1
            let download = try await store.fetchCore(release, core, configuration: host.configuration) { received, total in
                Task { @MainActor [weak self] in
                    guard let self, self.task != nil, !self.placing else { return }
                    self.progress = RetroHostDownloads.Progress(phase: .download, received: received, total: total)
                    let step = Int((self.progress?.fraction ?? 0) * 200)
                    if step != self.shownStep {
                        self.shownStep = step
                        self.app.objectWillChange.send()
                    }
                }
            }
            if host.closed { return }
            progress = RetroHostDownloads.Progress(phase: .checking)
            host.installing = true
            app.objectWillChange.send()
            if host.hostInUse { throw RetroHostDownloadError(.badLayout, TRetro.text(.retroHostPs2CloseGame)) }
            // The host kept for the next game lets go of its files before the package goes in.
            await app.stopKeptRetroHost()
            if host.hostInUse { throw RetroHostDownloadError(.badLayout, TRetro.text(.retroHostPs2CloseGame)) }
            if host.closed { return }
            try Task.checkCancellation()
            placing = true
            app.objectWillChange.send()
            do {
                try await store.putCoreInPlace(download, core)
            } catch {
                host.lookAgain()
                throw error
            }
            // The first PS2 emulator added turns PS2 games in the host on: the player asked for it.
            if app.preferences.retroHostPs2 != true { app.preferences.retroHostPs2 = true }
            host.lookAgain()
            Sounds.shared.play(.unlocked)
            app.show(TRetro.format(.retroHostPs2Ready, "\(host.version.map { "\($0)" } ?? "")"), symbol: "checkmark.circle.fill")
        } catch let failure as RetroHostDownloadError {
            switch failure.kind {
            case .cancelled:
                break
            case .notAvailable:
                ended(nil, notYet: true)
                app.show(TRetro.text(.retroHostPs2NotYet), symbol: "opticaldisc")
            default:
                ended(failure.message)
                app.show(TRetro.format(.retroHostPs2DownloadFailed, failure.message), symbol: "exclamationmark.triangle.fill")
            }
        } catch is CancellationError {
            // Stopped: what came is kept for the next try.
        } catch {
            ended(error.localizedDescription)
            app.show(TRetro.format(.retroHostPs2DownloadFailed, error.localizedDescription), symbol: "exclamationmark.triangle.fill")
        }
    }

    /// Its games play in it again, after the setting was put back to its default.
    private func turnOn() {
        app.setRetroHostPs2(true)
        Sounds.shared.play(.unlocked)
        app.show(TRetro.format(.retroHostPs2Ready, host.version.map { "\($0)" } ?? ""), symbol: "checkmark.circle.fill")
    }

    /// Removes the package from beside the host, and the host too where PS1 games were never set up to
    /// use it, the host kept for the next game shut down first. Its games' setting, BIOS, memory cards
    /// and save states stay. Gives the task that removes it.
    @discardableResult
    func remove() -> Task<Void, Never>? {
        guard !blocked, installed else { return nil }
        if host.hostInUse {
            app.show(TRetro.text(.retroHostPs2CloseGame), symbol: "opticaldisc")
            return nil
        }
        host.keepPs1SetUp()
        removing = true
        host.installing = true
        app.objectWillChange.send()
        return Task { [weak self] in await self?.runRemove() }
    }

    private func runRemove() async {
        defer {
            removing = false
            host.installing = false
            host.lookAgain()
            app.objectWillChange.send()
        }
        do {
            await app.stopKeptRetroHost()
            if host.hostInUse { throw RetroHostDownloadError(.badLayout, TRetro.text(.retroHostPs2CloseGame)) }
            if host.ps1SetUp { try host.store.removeCore(core) } else { try host.store.remove() }
            app.show(TRetro.text(.retroHostPs2Removed), symbol: "checkmark.circle.fill")
        } catch {
            let message = (error as? RetroHostDownloadError)?.message ?? error.localizedDescription
            app.show(TRetro.format(.retroHostPs2RemoveFailed, message), symbol: "exclamationmark.triangle.fill")
        }
    }

    /// Stops the download; what came is kept, to carry on next time. Once the files are being
    /// written it runs to the end.
    func cancel() {
        if !placing { task?.cancel() }
    }

    /// The PS2 page's first row: one select to set the emulator up, then how it goes; once added, its
    /// version, which is the host's, and a select looks for a newer release of both, as the host's row
    /// does. Nothing where no host can be downloaded, or the unchecked host `ANYPS5_RETRO_HOST` names
    /// is used.
    func rows(uncheckedHost: Bool, setUpBefore: Bool) -> [PanelRow] {
        guard !uncheckedHost, host.offered else { return [] }
        if host.asking === self {
            return [RetroHostDownloads.progressRow(id: "retro-host-ps2-download", title: .retroHostPs2Downloading, progress: host.progress,
                                                   placing: host.placing) { [weak self] in self?.host.cancel() }]
        }
        if downloading {
            return [RetroHostDownloads.progressRow(id: "retro-host-ps2-download", title: .retroHostPs2Downloading, progress: progress,
                                                   placing: placing) { [weak self] in self?.cancel() }]
        }
        let whole = installed && host.broken == nil
        if whole, setUpBefore {
            return [PanelRow(id: "retro-host-ps2-download", title: TRetro.format(.retroHostPs2Installed, host.version.map { "\($0)" } ?? ""),
                             detail: error ?? TRetro.text(.retroHostInstalledDetail), symbol: "checkmark.seal",
                             kind: .action(destructive: false) { [weak self] in
                guard let self else { return }
                self.host.download(asking: self)
            })]
        }
        let detail = installed && host.broken != nil ? TRetro.text(.retroHostBrokenDetail)
            : error ?? TRetro.text(notYet ? .retroHostPs2NotYet : .retroHostPs2DownloadDetail)
        return [PanelRow(id: "retro-host-ps2-download", title: TRetro.text(.retroHostPs2Download), detail: detail, symbol: "arrow.down.circle",
                         kind: .action(destructive: false) { [weak self] in
            if whole { self?.turnOn() } else { self?.add() }
        })]
    }

    /// The row that removes the package, once it is added and nothing else changes the host: hidden
    /// while the host downloads or installs, when `remove()` would do nothing.
    func removeRows(uncheckedHost: Bool) -> [PanelRow] {
        guard !uncheckedHost, installed, !blocked else { return [] }
        return [PanelRow(id: "retro-host-ps2-remove", title: TRetro.text(.retroHostPs2Remove), detail: TRetro.text(.retroHostPs2RemoveDetail),
                         symbol: "trash", kind: .action(destructive: true) { [weak self] in _ = self?.remove() })]
    }
}
