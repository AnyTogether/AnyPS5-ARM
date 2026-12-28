import AnyPS5Core
import Foundation

/// The PS1 emulator host as a managed download, as on Windows and Linux (AnyPS5 Desktop's
/// lib/ui/retro_host/retro_host_download_model.dart): Settings › Emulators offers it from the host
/// repository's signed releases, the player selects it to download or update it, and it is
/// checked on download and before every game (`RetroHostStore`). The PS2 emulator is a download of
/// its own from the same release (`ps2`): either can be set up first, or alone, and the player never
/// has to know that they share a host. A debug build that runs the host `ANYPS5_RETRO_HOST` names
/// offers none.
@MainActor
final class RetroHostDownloads {
    /// How far a download is: looking for the release, fetching its files, or checking them.
    struct Progress: Equatable {
        enum Phase: Equatable { case looking, download, checking }
        var phase: Phase
        var received: Int64 = 0
        var total: Int64 = 0

        var fraction: Double { total > 0 ? min(1, Double(received) / Double(total)) : (phase == .checking ? 1 : 0) }
    }

    /// What the player is told of a download, by the emulator it is for.
    private struct Words {
        let upToDate, ready, notYet, failed: TRetro.Key

        static let ps1 = Words(upToDate: .retroHostUpToDate, ready: .retroHostReady, notYet: .retroHostNotYet, failed: .retroHostDownloadFailed)
        static let ps2 = Words(upToDate: .retroHostPs2UpToDate, ready: .retroHostPs2Ready, notYet: .retroHostPs2NotYet,
                               failed: .retroHostPs2DownloadFailed)
    }

    unowned let app: AppModel
    let store: RetroHostStore
    /// The PS2 emulator, LRPS2, added beside the installed host from its release.
    private(set) lazy var ps2 = RetroHostCoreDownloads(host: self, core: .lrps2)
    /// Where the host's releases are read; nil where none can be (the tests, unless they give one).
    let releases: (@Sendable () async throws -> [RetroHostUpstreamRelease])?
    let configuration: URLSessionConfiguration

    init(app: AppModel, store: RetroHostStore, releases: (@Sendable () async throws -> [RetroHostUpstreamRelease])?,
         configuration: URLSessionConfiguration) {
        self.app = app
        self.store = store
        self.releases = releases
        self.configuration = configuration
        look()
        hadPs1 = app.preferences.retroHostPs1 == true || installed != nil
    }

    /// Whether the PS1 emulator was set up as the launcher started, for a settings file from before
    /// that was kept: a host here was then always the PS1 emulator's, and PS2 was added to it.
    private var hadPs1 = false

    /// Whether the PS1 emulator is set up (`Preferences.retroHostPs1SetUp`) and its host here.
    var ps1SetUp: Bool { installed != nil && app.preferences.retroHostPs1SetUp ?? hadPs1 }

    /// Keeps what an older settings file left unsaid before the host changes: afterwards a host here
    /// no longer tells whose it is.
    func keepPs1SetUp() {
        if app.preferences.retroHostPs1SetUp == nil { app.preferences.retroHostPs1SetUp = hadPs1 }
    }

    /// The installed host to start, as `RetroHostStore.installed()` last found it; checked before
    /// each start all the same.
    private(set) var installed: RetroHostInstall?
    /// The installed host's version, for its rows.
    private(set) var version: RetroHostVersion?
    /// The core packages added beside the installed host, and those its release has, as the last
    /// look found them (`RetroHostStore.installedCores`, `RetroHostStore.offeredCores`).
    private(set) var installedCores: Set<RetroHostCorePackage> = []
    private(set) var offeredCores: Set<RetroHostCorePackage> = []

    /// Reads the installed host from disk: when the model is made, and again only when its folder
    /// may have changed (a new host put in place, a core package added or removed, or the installed
    /// one failing its check), not on every play or Settings row.
    private func look() {
        installed = store.installed()
        version = installed == nil ? nil : store.version
        installedCores = installed == nil ? [] : store.installedCores
        offeredCores = installed == nil ? [] : store.offeredCores
    }

    /// `look()` once the model is made: where the host gained or lost LRPS2, the library is scanned
    /// again, as it lists PS2 cue sheets only while the host plays PS2 discs.
    func lookAgain() {
        let ps2 = installed?.ps2Core != nil
        look()
        if (installed?.ps2Core != nil) != ps2, app.listsRetroGames {
            if app.persists { app.rescan() } else { app.scanAtOnce() }
        }
    }

    /// The last look found no signed host release yet.
    private(set) var notYet = false
    /// Why the last download failed; a sentence, or nil.
    private(set) var error: String?
    /// Why the installed host failed its check before a start, until it is downloaded again.
    private(set) var broken: String?
    private(set) var progress: Progress?
    private var task: Task<Void, Never>?
    var downloading: Bool { task != nil }
    /// The new host is being put in place of the old, or a core package is being added or removed:
    /// no host may start until it is. Set by the download; the tests set it by hand.
    var installing = false
    /// The checked files are being written over the old host's: past the point of stopping, so the
    /// row no longer offers it (`cancel()` does nothing).
    private(set) var placing = false
    private var starts = 0
    /// The launcher is going (`close()`).
    private(set) var closed = false
    /// The last half percent of the download the row was drawn at.
    private var shownStep = -1

    /// A start of a game in the host holds the installed host from its checks until its play is
    /// set (`releaseStart()`), so a download does not put a new host in place meanwhile: it refuses,
    /// as for a game playing. False, and nothing held, while a new host is being put in place.
    func holdForStart() -> Bool {
        if installing { return false }
        starts += 1
        return true
    }

    /// The start `holdForStart()` held has its play, or did not start.
    func releaseStart() {
        starts = max(0, starts - 1)
    }

    /// Whether this launcher can download a host: it has the releases to read and a system the
    /// host is released for (an Apple silicon Mac).
    var offered: Bool { releases != nil && store.system != nil }

    /// The installed host failed its check before a start: `reason` says how. Its row then offers
    /// it again.
    func failedCheck(_ reason: String) {
        broken = reason
        lookAgain()
        app.objectWillChange.send()
    }

    /// A game plays in a host, or one is starting.
    var hostInUse: Bool { starts > 0 || app.retroPlay != nil }

    /// The package of the emulator the download under way is for, whose row shows it; nil for PS1.
    private(set) var asking: RetroHostCoreDownloads?

    /// Sets up the PS1 emulator: the host downloaded, or, where the PS2 emulator's setup already
    /// brought it, PS1 games only turned on.
    func setUp() {
        guard installed != nil, broken == nil else { return download(turnOn: true) }
        app.setRetroHostPs1(true)
        Sounds.shared.play(.unlocked)
        app.show(TRetro.format(.retroHostReady, version.map { "\($0)" } ?? ""), symbol: "checkmark.circle.fill")
    }

    /// Downloads the newest signed host, or a newer one than the installed host, checks it and puts
    /// it in place, with the packages added before. Runs only when the player selected it; said to
    /// the player however it ends. It is the PS1 emulator's, which a first host turns on, or, with
    /// `asking`, that package's: added in the same step, turned on, and spoken of instead of PS1.
    /// With `turnOn` the emulator is turned on even where its files were there before, as when a
    /// damaged one is set up again.
    func download(asking: RetroHostCoreDownloads? = nil, turnOn: Bool = false) {
        guard task == nil, !ps2.busy, !closed, let releases, store.system != nil else { return }
        if hostInUse { return app.show(TRetro.text(.retroHostDownloadCloseGame), symbol: "opticaldisc") }
        keepPs1SetUp()
        self.asking = asking
        ended(nil)
        progress = Progress(phase: .looking)
        app.objectWillChange.send()
        task = Task { [weak self] in await self?.run(releases, turnOn: turnOn) }
    }

    /// How the last download ended, on the row of the emulator it was for.
    private func ended(_ reason: String?, notYet: Bool = false) {
        if let asking { return asking.ended(reason, notYet: notYet) }
        error = reason
        self.notYet = notYet
    }

    private func run(_ releases: @Sendable () async throws -> [RetroHostUpstreamRelease], turnOn: Bool) async {
        defer {
            installing = false
            placing = false
            task = nil
            asking = nil
            progress = nil
            app.objectWillChange.send()
        }
        let words = asking == nil ? Words.ps1 : Words.ps2
        let before = store.version
        let had = store.installedCores
        let cores = asking.map { had.union([$0.core]) } ?? had
        let adding = cores != had
        do {
            let release = RetroHostStore.newest(try await releases())
            let offered = release.flatMap { RetroHostVersion($0.version) }
            if let release, let offered {
                // A newer release without the PS2 emulator added here is not taken: it would remove it.
                let losesPs2 = had.contains(ps2.core) && !ps2.isIn(release, offered)
                if let before, !adding, broken == nil, offered <= before || losesPs2, await installedPassesCheck() {
                    return app.show(TRetro.format(words.upToDate, "\(before)"), symbol: "checkmark.circle.fill")
                }
                if adding, let asking, !asking.isIn(release, offered) {
                    throw RetroHostDownloadError(.notAvailable, "\(release.tag) has no \(asking.core.name)")
                }
            }
            try Task.checkCancellation()
            let store = self.store
            shownStep = -1
            let download = try await store.fetch(release, cores: cores, configuration: configuration) { received, total in
                Task { @MainActor [weak self] in
                    guard let self, self.task != nil, !self.placing else { return }
                    self.progress = Progress(phase: .download, received: received, total: total)
                    let step = Int((self.progress?.fraction ?? 0) * 200)
                    if step != self.shownStep {
                        self.shownStep = step
                        self.app.objectWillChange.send()
                    }
                }
            }
            if closed { return }
            progress = Progress(phase: .checking)
            installing = true
            app.objectWillChange.send()
            if hostInUse { throw RetroHostDownloadError(.badLayout, TRetro.text(.retroHostDownloadCloseGame)) }
            // The host kept for the next game lets go of its files before the new host goes in.
            await app.stopKeptRetroHost()
            if hostInUse { throw RetroHostDownloadError(.badLayout, TRetro.text(.retroHostDownloadCloseGame)) }
            if closed { return }
            try Task.checkCancellation()
            placing = true
            app.objectWillChange.send()
            let version: RetroHostVersion
            do {
                version = try await store.putInPlace(download, cores: cores)
            } catch {
                lookAgain()
                throw error
            }
            lookAgain()
            broken = nil
            // Set up now: its games are turned on, which the player asked for.
            if asking == nil {
                if before == nil || turnOn { app.setRetroHostPs1(true) }
            } else if adding || turnOn {
                app.setRetroHostPs2(true)
            }
            Sounds.shared.play(.unlocked)
            let dropped = cores.subtracting(store.installedCores).contains(.lrps2)
            app.show(dropped ? TRetro.text(.retroHostPs2Dropped) : TRetro.format(words.ready, "\(version)"), symbol: "checkmark.circle.fill")
        } catch let failure as RetroHostDownloadError {
            switch failure.kind {
            case .cancelled:
                break
            case .notAvailable:
                ended(nil, notYet: true)
                app.show(TRetro.text(words.notYet), symbol: "opticaldisc")
            default:
                ended(failure.message)
                app.show(TRetro.format(words.failed, failure.message), symbol: "exclamationmark.triangle.fill")
            }
        } catch is CancellationError {
            // Stopped: what came is kept for the next try.
        } catch {
            ended(error.localizedDescription)
            app.show(TRetro.format(words.failed, error.localizedDescription), symbol: "exclamationmark.triangle.fill")
        }
    }

    /// Removes the PS1 emulator: PS1 games no longer play in it, and the host goes too unless the PS2
    /// emulator runs on it. The PS1 BIOS, memory cards and save states stay. Gives the task that
    /// removes it.
    @discardableResult
    func remove() -> Task<Void, Never>? {
        guard installed != nil, !downloading, !installing, !ps2.busy, !closed else { return nil }
        if hostInUse {
            app.show(TRetro.text(.retroHostDownloadCloseGame), symbol: "opticaldisc")
            return nil
        }
        installing = true
        app.objectWillChange.send()
        return Task { [weak self] in await self?.runRemove() }
    }

    private func runRemove() async {
        defer {
            installing = false
            lookAgain()
            app.objectWillChange.send()
        }
        do {
            await app.stopKeptRetroHost()
            if hostInUse { throw RetroHostDownloadError(.badLayout, TRetro.text(.retroHostDownloadCloseGame)) }
            if installedCores.isEmpty { try store.remove() }
            broken = nil
            app.forgetRetroHostPs1()
            app.show(TRetro.text(.retroHostRemoved), symbol: "checkmark.circle.fill")
        } catch {
            let message = (error as? RetroHostDownloadError)?.message ?? error.localizedDescription
            app.show(TRetro.format(.retroHostRemoveFailed, message), symbol: "exclamationmark.triangle.fill")
        }
    }

    /// Whether the installed host is there whole and passes the checks before a start; only then
    /// is a release of the same version not downloaded again.
    private func installedPassesCheck() async -> Bool {
        guard store.installed() != nil else { return false }
        guard let checked = try? await store.check() else { return false }
        checked.release()
        return true
    }

    /// Stops the download; what came is kept, to carry on next time. Once the new host is being put
    /// in place it runs to the end.
    func cancel() {
        if !placing { task?.cancel() }
    }

    /// The launcher goes: a download stops, and one already fetched is not put in place, since the
    /// hosts the launcher shuts down as it goes may not have exited yet.
    func close() {
        closed = true
        cancel()
        ps2.cancel()
    }

    /// The PS1 page's first row: one select to set the emulator up, then how it goes; once set up
    /// (`setUpBefore`: not only brought by the PS2 emulator's setup), its version, and a select looks
    /// for a newer one. Nothing where no host can be downloaded, or the unchecked host
    /// `ANYPS5_RETRO_HOST` names is used.
    func rows(uncheckedHost: Bool, setUpBefore: Bool) -> [PanelRow] {
        guard offered, !uncheckedHost else { return [] }
        if downloading, asking == nil {
            return [Self.progressRow(id: "retro-host-download", title: .retroHostDownloading, progress: progress, placing: placing) { [weak self] in
                self?.cancel()
            }]
        }
        if let version, broken == nil, setUpBefore {
            return [PanelRow(id: "retro-host-download", title: TRetro.format(.retroHostInstalled, "\(version)"),
                             detail: error ?? TRetro.text(notYet ? .retroHostNotYet : .retroHostInstalledDetail), symbol: "checkmark.seal",
                             kind: .action(destructive: false) { [weak self] in self?.download() })]
        }
        let detail = broken != nil && setUpBefore ? TRetro.text(.retroHostBrokenDetail)
            : error ?? TRetro.text(notYet ? .retroHostNotYet : .retroHostDownloadDetail)
        return [PanelRow(id: "retro-host-download", title: TRetro.text(.retroHostDownload), detail: detail, symbol: "arrow.down.circle",
                         kind: .action(destructive: false) { [weak self] in self?.setUp() })]
    }

    /// The row that removes the PS1 emulator, once it is set up and nothing changes the host.
    func removeRows(uncheckedHost: Bool) -> [PanelRow] {
        guard !uncheckedHost, ps1SetUp, !downloading, !installing, !ps2.busy else { return [] }
        return [PanelRow(id: "retro-host-remove", title: TRetro.text(.retroHostRemove), detail: TRetro.text(.retroHostRemoveDetail),
                         symbol: "trash", kind: .action(destructive: true) { [weak self] in _ = self?.remove() })]
    }

    /// A Settings › Emulators row for an emulator download under way, the host's or a core
    /// package's: `title` (a text with the percentage) and how far it is, selected to stop it
    /// (`cancel`) until its files are `placing`, past the point of stopping.
    static func progressRow(id: String, title: TRetro.Key, progress: Progress?, placing: Bool,
                            cancel: @escaping () -> Void) -> PanelRow {
        let detail: String
        if placing {
            detail = TRetro.text(.retroHostChecking)
        } else {
            let step: String
            switch progress?.phase {
            case .download where (progress?.total ?? 0) > 0:
                step = TFiles.format(.filesProgress, (progress?.received ?? 0).byteText, (progress?.total ?? 0).byteText)
            case .checking:
                step = TRetro.text(.retroHostChecking)
            default:
                step = TRetro.text(.retroHostLooking)
            }
            detail = TRetro.format(.retroHostProgress, step)
        }
        return PanelRow(id: id, title: TRetro.format(title, Int((progress?.fraction ?? 0) * 100)), detail: detail,
                        symbol: "arrow.down.circle", kind: .action(destructive: false) { cancel() })
    }
}
