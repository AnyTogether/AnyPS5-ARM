@testable import AnyPS5
@testable import AnyPS5Core
import AppKit
import XCTest

/// Something a test opens by hand, and every call waiting for it.
final class PlayGate: @unchecked Sendable {
    private let lock = NSLock()
    private var opened = false
    private var waiters: [CheckedContinuation<Void, Never>] = []

    func wait() async {
        await withCheckedContinuation { (continuation: CheckedContinuation<Void, Never>) in
            lock.lock()
            if opened {
                lock.unlock()
                continuation.resume()
            } else {
                waiters.append(continuation)
                lock.unlock()
            }
        }
    }

    func open() {
        let waiting: [CheckedContinuation<Void, Never>] = lock.withLock {
            opened = true
            defer { waiters = [] }
            return waiters
        }
        for waiter in waiting { waiter.resume() }
    }
}

/// An emulator host the launcher's tests drive by hand: every call recorded, `status` what the
/// test set, `start` taken, and a shutdown that ends it cleanly. No process runs.
final class FakePlayHost: RetroHostSession, @unchecked Sendable {
    private let lock = NSLock()
    private var calls: [(String, RetroJSON)] = []
    private var starts: [RetroJSON] = []
    private var current: RetroStatus?
    private var endValue: RetroHostEnd?
    private var waiting: [CheckedContinuation<RetroHostEnd, Never>] = []
    private var focus: [Bool] = []
    private(set) var shutdowns = 0

    private func locked<T>(_ body: () -> T) -> T { lock.withLock(body) }

    var methods: [String] { locked { calls.map(\.0) } }
    func args(_ method: String) -> [RetroJSON] { locked { calls.filter { $0.0 == method }.map(\.1) } }
    var started: [RetroJSON] { locked { starts } }
    var focusSent: [Bool] { locked { focus } }
    var gameStatus: RetroStatus? {
        get { locked { current } }
        set { locked { current = newValue } }
    }

    func ready() async throws {}

    func ended() async -> RetroHostEnd {
        await withCheckedContinuation { continuation in
            lock.lock()
            if let endValue {
                lock.unlock()
                continuation.resume(returning: endValue)
            } else {
                waiting.append(continuation)
                lock.unlock()
            }
        }
    }

    var end: RetroHostEnd? { locked { endValue } }
    private var ps2 = false
    /// Whether the host's welcome lists `ps2`.
    var canPlayPs2: Bool {
        get { locked { ps2 } }
        set { locked { ps2 = newValue } }
    }

    private var states = false
    private var resolutionLimits = false
    /// Whether the host's welcome lists `ps2ResolutionLimits`.
    var limitsPs2Resolution: Bool {
        get { locked { resolutionLimits } }
        set { locked { resolutionLimits = newValue } }
    }
    /// Whether the host's welcome lists `saveStates`; false, as for the signed host v1.0.0, unless a
    /// test says.
    var canSaveStates: Bool {
        get { locked { states } }
        set { locked { states = newValue } }
    }
    private var performance = false
    /// Whether the host's welcome lists `gamePerformance`; false, as a host before it, unless a test
    /// says.
    var reportsPerformance: Bool {
        get { locked { performance } }
        set { locked { performance = newValue } }
    }
    var hostVersion: String { "1.2.0" }
    private var results: [String: RetroJSON] = [:]
    private var errors: [String: RetroCallError] = [:]
    private var gate: PlayGate?
    private var hook: ((String, RetroJSON) -> Void)?
    private var stopCode: String?
    /// What `saveState`, `loadState` and `option` return, by method; `false` for a state call not
    /// set, `true` for an `option`.
    func answer(_ method: String, _ result: RetroJSON) { locked { results[method] = result; errors[method] = nil } }
    /// The `error` reply `saveState` or `loadState` gets instead.
    func refuse(_ method: String, _ error: RetroCallError?) { locked { errors[method] = error } }
    /// When set, every call is answered only once it opens.
    var callGate: PlayGate? {
        get { locked { gate } }
        set { locked { gate = newValue } }
    }
    /// Runs as each call is taken, before it is answered: what the host does meanwhile (writes a
    /// state's file).
    var onCall: ((String, RetroJSON) -> Void)? {
        get { locked { hook } }
        set { locked { hook = newValue } }
    }
    /// The `errorCode` the game ends with when it is stopped.
    var stopErrorCode: String? {
        get { locked { stopCode } }
        set { locked { stopCode = newValue } }
    }

    func setInputFocus(_ focused: Bool) { locked { focus.append(focused) } }

    func startGame(_ args: RetroJSON) async throws -> Int {
        locked {
            starts.append(args)
            current = try? RetroHostPlayTests.status(ready: false)
            return starts.count
        }
    }

    func call(_ method: String, _ args: RetroJSON) async throws -> RetroJSON {
        let (waiting, taken) = locked {
            calls.append((method, args))
            return (gate, hook)
        }
        taken?(method, args)
        await waiting?.wait()
        let answer: Result<RetroJSON, Error> = locked {
            switch method {
            case "release":
                if current?.ended == true { current = nil }
                return .success(.null)
            case "connectedPorts", "changeDisc": return .success(.bool(true))
            case "option": return .success(results[method] ?? .bool(true))
            case "saveState", "loadState":
                if let error = errors[method] { return .failure(error) }
                return .success(results[method] ?? .bool(false))
            default: return .success(.null)
            }
        }
        return try answer.get()
    }

    func status() async throws -> RetroStatus? { locked { current } }

    func stopGame() async throws -> RetroStatus? {
        locked {
            calls.append(("stop", .null))
            guard var status = current else { return nil }
            status.ended = true
            if let stopCode { status.errorCode = stopCode }
            current = status
            return status
        }
    }

    func input(port: Int, buttons: Int, leftX: Int, leftY: Int, rightX: Int, rightY: Int) {}

    private var exits = true
    /// Whether the host exits as soon as it is asked to shut down; when false it exits only once
    /// `finish` is called, as a host still writing its files does.
    var exitsOnShutdown: Bool {
        get { locked { exits } }
        set { locked { exits = newValue } }
    }

    func shutdown() {
        let exitsNow: Bool = locked {
            shutdowns += 1
            return exits
        }
        if exitsNow { finish(.clean) }
    }

    func close() async {}

    func setHandlers(frame: ((RetroFrameEvent) -> Void)?, rumble: ((RetroRumble) -> Void)?) {}

    /// The host ends by itself (it crashed).
    func finish(_ end: RetroHostEnd) {
        let told: [CheckedContinuation<RetroHostEnd, Never>] = locked {
            guard endValue == nil else { return [] }
            endValue = end
            defer { waiting = [] }
            return waiting
        }
        for continuation in told { continuation.resume(returning: end) }
    }
}

/// A clock a test moves by hand.
final class PlayClock: @unchecked Sendable {
    var now: Duration = .zero
}

/// The fake hosts a launcher under test opened, in order.
final class PlayHosts: @unchecked Sendable {
    var hosts: [FakePlayHost] = []
}

/// A PS1 disc played in the launcher's window through the emulator host, as on Windows and Linux
/// (AnyPS5 Desktop's test/ui/retro_host_play_test.dart), with a fake host: the setting and its
/// rows, the start and what it is given, PS and the game's menu with its sections in the host's
/// order, Close game keeping the host for the next game, the error and clean ends, captures, and
/// quitting.
@MainActor
final class RetroHostPlayTests: XCTestCase {
    private var made: [URL] = []

    override func tearDown() {
        for url in made { try? FileManager.default.removeItem(at: url) }
        made = []
    }

    /// A status as protocol.md "status" writes it, with options in this order: a console, a
    /// graphics, an audio, a hidden and an advanced one.
    nonisolated static func status(ready: Bool, ended: Bool = false, errorCode: String = "", progressLabel: String? = nil) throws -> RetroStatus {
        let label = progressLabel.map { "\"\($0)\"" } ?? "null"
        let text = """
        {"ready":\(ready),"ended":\(ended),"error":"\(errorCode.isEmpty ? "" : "failed")","errorCode":"\(errorCode)","aspect":1.3333333333333333,\
        "hardware":false,"resolutionError":"","graphicsPending":false,"progressLabel":\(label),"progressPercent":null,"cardUnreadable":false,\
        "options":{\
        "swanstation_Console_Region":{"title":"Console Region (Restart)","values":["Auto","NTSC-U"],"labels":["Auto-Detect","NTSC-U (US)"],"selected":0,"activeValue":"Auto","restart":true},\
        "swanstation_GPU_ResolutionScale":{"title":"Internal Resolution","values":["1","2"],"labels":["1x","2x"],"selected":0,"activeValue":"1","restart":false},\
        "swanstation_CDROM_MuteCDAudio":{"title":"Mute CD Audio","values":["false","true"],"labels":["Off","On"],"selected":0,"activeValue":"false","restart":false},\
        "swanstation_Display_ShowOSDMessages":{"title":"Display OSD Messages","values":["true","false"],"labels":["On","Off"],"selected":0,"activeValue":"true","restart":false},\
        "swanstation_CPU_ExecutionMode":{"title":"CPU Execution Mode","values":["Interpreter","Recompiler"],"labels":["Interpreter","Recompiler"],"selected":1,"activeValue":"Recompiler","restart":false},\
        "swanstation_BIOS_PatchFastBoot":{"title":"Fast Boot","values":["false","true"],"labels":["Off","On"],"selected":0,"activeValue":"false","restart":false}\
        }}
        """
        return try RetroStatus.parse(try RetroJSON.parse(Array(text.utf8)))
    }

    private func write(_ data: Data, _ url: URL) throws {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url)
    }

    /// A launcher with one PS1 disc, emulator games on, and a debug build's host found unchecked.
    private func launcher(host: Bool = true, setting: Bool = true) throws -> (AppModel, Game, [FakePlayHost]) {
        let model = try LauncherFixture.model(games: 1)
        made.append(contentsOf: model.libraryRoots)
        let root = try XCTUnwrap(model.libraryRoots.first)
        let folder = root.appendingPathComponent("Night Racer")
        try write(Data(), folder.appendingPathComponent("game.cue"))
        try write(try JSONSerialization.data(withJSONObject: ["platform": "ps1", "titleId": "SLUS00001", "name": "Night Racer", "disc": "game.cue"]),
                  folder.appendingPathComponent("retro.json"))
        let scratch = FileManager.default.temporaryDirectory.appendingPathComponent("AnyPS5-retro-play-\(UUID().uuidString)")
        made.append(scratch)
        model.retroHostRoot = scratch.appendingPathComponent("RetroHost")
        // Releases to read, so the download row is there; none is published.
        model.retroHostReleases = { [] }
        model.retroFolder = scratch.appendingPathComponent("retro")
        model.retroHostUnchecked = host ? RetroHostInstall(host: "/test/anyps5-retro-host", core: "/test/swanstation_libretro.dylib") : nil
        model.retroStatusEvery = .seconds(3600)
        model.retroAutoEvery = .seconds(3600)
        model.retroPads = RetroPadReader(pads: { [] }, state: { _ in nil })
        model.preferences.retroHostPs1 = setting ? true : nil
        model.setRetroLibrary(true)
        let game = try XCTUnwrap(model.games.first { $0.retro != nil })
        model.selected = try XCTUnwrap(model.games.firstIndex(of: game))
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        return (model, game, hosts)
    }

    private func settle(_ condition: () -> Bool, _ message: String = "") async throws {
        for _ in 0..<300 where !condition() { try await Task.sleep(for: .milliseconds(10)) }
        XCTAssertTrue(condition(), message)
    }

    /// Plays the disc and waits for its `start` and the first `status` the start itself asks; the
    /// fake host made for it. The phase is `.loading` before that status is in, and a `refresh()`
    /// asked while it is out waits for the one after it (`RetroHostGame.refresh`), so a test sets
    /// its own status once the start's is in.
    private func play(_ model: AppModel, _ game: Game, opened: () -> [FakePlayHost]) async throws -> FakePlayHost {
        let before = opened().count
        model.play(game)
        try await settle({ opened().count > before || (model.retroPlay != nil && opened().last?.started.isEmpty == false) }, "a host opened")
        let host = try XCTUnwrap(opened().last)
        try await settle({ !host.started.isEmpty && model.retroPlay?.host.phase == .loading && model.retroPlay?.host.status != nil },
                         "the game is loading, its first status in")
        return host
    }

    // MARK: Settings › Emulators

    func testThePs1PageOffersItsEmulatorThenChoosesWhatPs1GamesPlayIn() throws {
        let (none, _, _) = try launcher(host: false)
        XCTAssertEqual(none.emulatorRows(.ps1).map(\.id), ["retro-host-download", "emulator-bios", "retro-ps1"], "no host, no choice")
        XCTAssertEqual(none.emulatorRows(.ps1).last?.title, "Use DuckStation instead")
        XCTAssertEqual(none.emulatorStatus(.ps1), "Not set up")
        XCTAssertEqual(none.state(of: try XCTUnwrap(none.games.first { $0.retro != nil })), .needsEmulator, "DuckStation as before")

        let (model, game, _) = try launcher(setting: false)
        let rows = model.emulatorRows(.ps1)
        XCTAssertEqual(rows.map(\.id), ["retro-host-unchecked", "emulator-bios", "emulator-choice", "retro-ps1"])
        let choice = try XCTUnwrap(rows.first { $0.id == "emulator-choice" })
        XCTAssertEqual(choice.title, "Play PS1 games in")
        XCTAssertEqual(model.state(of: game), .needsEmulator)
        guard case .choice(let options, 1, let set) = choice.kind else { return XCTFail("a choice, DuckStation selected") }
        XCTAssertEqual(options, ["This window", "DuckStation"])
        set(0)
        XCTAssertEqual(model.state(of: game), .installed(outdated: false), "a PS1 disc needs no DuckStation once it plays in the host")
        XCTAssertEqual(model.emulatorStatus(.ps1), "Add your PS1 BIOS to finish")
    }

    func testTheBiosStepTakesThePlayersOwnFileAndSaysWhatIsWrongWithAnother() async throws {
        let (model, _, _) = try launcher()
        func row() throws -> PanelRow { try XCTUnwrap(model.emulatorRows(.ps1).first { $0.id == "emulator-bios" }) }
        func select() throws {
            guard case .action(_, let run) = try row().kind else { return XCTFail("an action") }
            run()
        }
        XCTAssertEqual(try row().title, "PS1 BIOS")
        XCTAssertEqual(try row().detail, "Not added yet. Select to choose your own BIOS file.")
        let scratch = try XCTUnwrap(made.last).appendingPathComponent("chosen")
        let wrong = scratch.appendingPathComponent("game.bin"), right = scratch.appendingPathComponent("scph1001.bin")
        try write(Data(count: 1000), wrong)
        try write(Data(count: 512 * 1024), right)

        var picked: URL?
        var asked: [String] = []
        model.pickBios = { title in asked.append(title); return picked }
        try select()
        XCTAssertEqual(asked, ["PS1 BIOS"])
        XCTAssertNil(model.toast, "given up")
        picked = wrong
        try select()
        try await settle({ model.toast?.text == "That file is not a PS1 BIOS" }, "a wrong file is said to be one")
        XCTAssertEqual(try row().detail, "Not added yet. Select to choose your own BIOS file.")
        picked = right
        try select()
        try await settle({ model.toast?.text == "PS1 BIOS added" }, "the BIOS is added")
        XCTAssertEqual(try row().detail, "Added: scph1001.bin")
        XCTAssertTrue(FileManager.default.fileExists(atPath: model.retroSystemFolder.appendingPathComponent("scph1001.bin").path))
        XCTAssertTrue(FileManager.default.fileExists(atPath: right.path), "copied, not moved")
        XCTAssertEqual(model.emulatorStatus(.ps1), "Ready to play")
    }

    // MARK: Playing

    func testADiscStartsInTheHostWithThePlayersPathsVolumeAndShownOptions() async throws {
        var (model, game, hosts) = try launcher()
        model.openRetroHost = { install, checked, volume, muted in
            XCTAssertEqual(install.host, "/test/anyps5-retro-host")
            XCTAssertNil(checked, "a debug build's host is not checked")
            XCTAssertEqual(volume, 0.7)
            XCTAssertTrue(muted)
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        model.preferences.retroHostVolume = 70
        model.preferences.retroHostMuted = true
        model.preferences.retroHostOptions = ["swanstation_Console_Region": "NTSC-U", "swanstation_GPU_ResolutionScale": "2",
                                              "swanstation_Display_ShowOSDMessages": "false", "pcsx2_bios": "x"]
        let host = try await play(model, game) { hosts }
        let start = try XCTUnwrap(host.started.first?.objectValue)
        XCTAssertEqual(start["core"], .string("/test/swanstation_libretro.dylib"))
        XCTAssertEqual(start["disc"]?.stringValue.map { URL(fileURLWithPath: $0).resolvingSymlinksInPath().path },
                       game.retro?.path.resolvingSymlinksInPath().path)
        XCTAssertEqual(start["system"], .string(model.retroFolder.appendingPathComponent("system").standardizedFileURL.path))
        XCTAssertEqual(start["saves"], .string(model.retroFolder.appendingPathComponent("saves/ps1").standardizedFileURL.path))
        let options: [String: RetroJSON] = ["swanstation_Console_Region": .string("NTSC-U"), "swanstation_GPU_ResolutionScale": .string("2"),
                                            "swanstation_GPU_PGXPEnable": .string("true"), "swanstation_GPU_TrueColor": .string("true")]
        XCTAssertEqual(start["options"], .object(options),
                       "the internal resolution goes, which the menu offers, with the Graphics defaults; a hidden option and another core's are not sent")
        XCTAssertNil(start["console"], "a PS1 start is the same on every host")
        XCTAssertEqual(model.retroPlay?.game, game)
        XCTAssertTrue(model.playing)
        XCTAssertTrue(model.retroInGame)
        XCTAssertNotNil(model.preferences.lastPlayed[game.id])
        XCTAssertEqual(AppModel.retroLoadingText(nil), "Loading the game…")
        XCTAssertEqual(AppModel.retroLoadingText(try Self.status(ready: false, progressLabel: "Reading the disc")), "Reading the disc",
                       "the host's own words where the launcher speaks English")
    }

    func testPsOpensTheMenuWithItsSectionsInTheHostsOrderAndResumes() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        let host = try await play(model, game) { hosts }
        host.gameStatus = try Self.status(ready: true)
        await model.retroPlay?.host.refresh()
        XCTAssertEqual(model.retroPlay?.host.phase, .playing)

        // The controller is the game's: Cross and Circle do nothing of the launcher.
        XCTAssertTrue(model.handle(.select))
        XCTAssertTrue(model.handle(.back))
        XCTAssertNil(model.overlay)
        XCTAssertTrue(model.handle(.home))
        XCTAssertEqual(model.overlay, .retroMenu)
        try await settle({ host.args("pause").contains(.bool(true)) }, "the game is paused under its menu")
        let rows = model.retroMenuPanelRows()
        XCTAssertEqual(rows.map(\.id), ["resume", "section-audio", "section-console", "section-advanced", "closeGame"],
                       "no Controller section without its options, and no Graphics one")
        XCTAssertEqual(rows.map(\.title), ["Resume", "Audio", "Console", "Advanced", "Close Game"])

        // Console: its options in the host's order, " (Restart)" said under the option instead.
        model.menuIndex = 2
        XCTAssertTrue(model.handle(.select))
        XCTAssertEqual(model.retroMenuTitle, "Console")
        let console = model.retroMenuPanelRows()
        XCTAssertEqual(console.map(\.id), ["option-swanstation_Console_Region", "option-swanstation_BIOS_PatchFastBoot"])
        XCTAssertEqual(console.first?.title, "Console Region")
        XCTAssertEqual(console.first?.detail, "Changes take effect when the game is started again.")
        // Back goes to the first page, on Console.
        XCTAssertTrue(model.handle(.back))
        XCTAssertNil(model.retroPlay?.menuSection)
        XCTAssertEqual(model.menuIndex, 2)
        // Audio: Volume and Mute first.
        model.menuIndex = 1
        XCTAssertTrue(model.handle(.select))
        XCTAssertEqual(model.retroMenuPanelRows().map(\.id), ["volume", "mute", "option-swanstation_CDROM_MuteCDAudio"])
        XCTAssertTrue(model.handle(.back))
        // PS resumes.
        XCTAssertTrue(model.handle(.home))
        XCTAssertNil(model.overlay)
        try await settle({ host.args("pause").last == .bool(false) }, "the game goes on")
    }

    func testCloseGameKeepsTheHostForTheNextGameAndLeavingThePs1GamesShutsItDown() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        let host = try await play(model, game) { hosts }
        host.gameStatus = try Self.status(ready: true)
        await model.retroPlay?.host.refresh()
        await model.closeRetroGame()
        XCTAssertNil(model.retroPlay, "the library is back")
        XCTAssertTrue(host.methods.contains("stop"), "the memory card is written")
        XCTAssertTrue(model.retroHostKeeper.holding, "the host stays for the next game")
        XCTAssertEqual(host.shutdowns, 0)

        _ = try await play(model, game) { hosts }
        XCTAssertEqual(hosts.count, 1, "the next game starts on the kept host")
        XCTAssertEqual(host.started.count, 2)
        host.gameStatus = try Self.status(ready: true)
        await model.retroPlay?.host.refresh()
        await model.closeRetroGame()
        XCTAssertTrue(model.retroHostKeeper.holding)

        // The player leaves the PS1 games: the setting off.
        model.setRetroHostPs1(false)
        try await settle({ host.shutdowns == 1 }, "the kept host is shut down")
    }

    func testAGameWithoutABiosStaysOnItsErrorScreenAndAsksForTheFile() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        var asked: [String] = []
        model.pickBios = { title in asked.append(title); return nil }
        let host = try await play(model, game) { hosts }
        host.gameStatus = try Self.status(ready: false, ended: true, errorCode: RetroErrorCode.bios)
        await model.retroPlay?.host.refresh()
        let play = try XCTUnwrap(model.retroPlay, "an error stays on its screen")
        XCTAssertEqual(play.problem, .retroHostBiosDetail)
        XCTAssertEqual(TRetro.text(.retroHostBiosDetail),
                       "No PS1 BIOS was found. Add yours in Settings › Emulators › PS1, then start the game again.")
        XCTAssertTrue(model.handle(.options))
        XCTAssertEqual(asked, ["PS1 BIOS"])
        XCTAssertTrue(model.handle(.select))
        try await settle({ model.retroPlay == nil }, "Enter or Cross goes back to the library")
        XCTAssertEqual(AppModel.retroHostErrorKey("somethingNew"), .retroHostOtherDetail, "a code the launcher does not know")
        XCTAssertNil(AppModel.retroHostErrorKey(""))
    }

    func testAGameThatEndsWithoutAnErrorGoesBackToTheLibrary() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        let host = try await play(model, game) { hosts }
        host.gameStatus = try Self.status(ready: true, ended: true)
        await model.retroPlay?.host.refresh()
        try await settle({ model.retroPlay == nil }, "a clean end goes back to the library")
    }

    func testCapturesSayTheyAreNotThereYetAndDownloadsWait() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        _ = try await play(model, game) { hosts }
        model.saveClip()
        XCTAssertEqual(model.toast?.text, "Screenshots and clips are not available yet for PS1 games in the emulator host.")
        model.toast = nil
        model.takeScreenshot()
        XCTAssertEqual(model.toast?.text, "Screenshots and clips are not available yet for PS1 games in the emulator host.")

        // The PS1 emulator is not downloaded while a game plays in it.
        let row = try XCTUnwrap(model.retroHostDownload.rows(uncheckedHost: false, setUpBefore: false).first)
        guard case .action(_, let download) = row.kind else { return XCTFail("an action") }
        model.toast = nil
        download()
        XCTAssertFalse(model.retroHostDownload.downloading, "nothing is asked of GitHub")
        XCTAssertEqual(model.toast?.text, "Close the game first, then change the emulator")
    }

    func testAnotherGameStartingWithThePs1TileStillSelectedEndsTheKeptHost() async throws {
        for running in [false, true] {
            let (model, game, _) = try launcher()
            var hosts: [FakePlayHost] = []
            model.openRetroHost = { _, _, _, _ in
                let fake = FakePlayHost()
                hosts.append(fake)
                return fake
            }
            let host = try await play(model, game) { hosts }
            host.gameStatus = try Self.status(ready: true)
            await model.retroPlay?.host.refresh()
            await model.closeRetroGame()
            XCTAssertTrue(model.retroHostKeeper.holding)
            let ps5 = try XCTUnwrap(model.games.first { $0.retro == nil })
            XCTAssertEqual(model.selectedGame, game, "the PS1 tile stays selected")
            // A PS5 game starts without the selection moving (an unlock that plays after, a phone).
            if running {
                model.previewRunning(ps5, app: NSRunningApplication.current)
            } else {
                model.previewStarting(ps5)
            }
            try await settle({ host.shutdowns == 1 }, "the kept host is shut down (\(running ? "running" : "starting"))")
            XCTAssertFalse(model.retroHostKeeper.holding)
        }
    }

    func testQuittingShutsTheHostDown() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        let host = try await play(model, game) { hosts }
        let quit = try XCTUnwrap(model.shutDownRetroHosts(limit: .seconds(2)))
        await quit.value
        XCTAssertEqual(host.shutdowns, 1, "the host is told to shut down, which writes the memory card")
    }

    // MARK: PS2 games, as on Windows and Linux (Desktop's test/ui/retro_host_ps2_test.dart)

    /// A launcher with one PS2 disc and a debug build's host, with LRPS2 beside it or not.
    private func ps2Launcher(lrps2: Bool) throws -> (AppModel, Game) {
        let (model, _, _) = try launcher()
        let root = try XCTUnwrap(model.libraryRoots.first)
        let folder = root.appendingPathComponent("Street Kings")
        try write(Data(), folder.appendingPathComponent("game.iso"))
        try write(try JSONSerialization.data(withJSONObject: ["platform": "ps2", "titleId": "SLUS20001", "name": "Street Kings", "disc": "game.iso"]),
                  folder.appendingPathComponent("retro.json"))
        model.retroHostUnchecked = RetroHostInstall(host: "/test/anyps5-retro-host", core: "/test/swanstation_libretro.dylib",
                                                    ps2Core: lrps2 ? "/test/pcsx2_libretro.dylib" : nil)
        model.scanAtOnce()
        let game = try XCTUnwrap(model.games.first { $0.retro?.platform == .ps2 })
        model.selected = try XCTUnwrap(model.games.firstIndex(of: game))
        return (model, game)
    }

    func testThePs2PageChoosesWhatPs2GamesPlayInOnlyWhereTheHostHasLrps2() throws {
        let (without, _) = try ps2Launcher(lrps2: false)
        XCTAssertEqual(without.emulatorRows(.ps2).map(\.id), ["retro-ps2"], "no LRPS2, PCSX2 alone")
        XCTAssertEqual(without.emulatorRows(.ps2).first?.title, "PCSX2")
        let (model, game) = try ps2Launcher(lrps2: true)
        XCTAssertEqual(model.state(of: game), .needsEmulator, "PCSX2 as before while the setting is off")
        let rows = model.emulatorRows(.ps2)
        XCTAssertEqual(rows.map(\.id), ["retro-host-unchecked", "emulator-bios", "emulator-choice", "retro-ps2"])
        guard case .choice(let options, 1, let set) = rows[2].kind else { return XCTFail("a choice, PCSX2 selected") }
        XCTAssertEqual(options, ["This window", "PCSX2"])
        set(0)
        XCTAssertEqual(model.state(of: game), .installed(outdated: false), "a PS2 disc needs no PCSX2 once it plays in the host")
        XCTAssertEqual(model.emulatorStatus(.ps2), "Add your PS2 BIOS to finish")
        XCTAssertEqual(model.retroBios(.ps2)?.folder.path, model.retroFolder.appendingPathComponent("system/pcsx2/bios").path)
    }

    func testAPs2DiscStartsOnLrps2WithItsOwnSavesAndOptions() async throws {
        let (model, game) = try ps2Launcher(lrps2: true)
        model.setRetroHostPs2(true)
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            fake.canPlayPs2 = true
            hosts.append(fake)
            return fake
        }
        model.preferences.retroHostOptions = ["pcsx2_fastboot": "enabled", "swanstation_Console_Region": "NTSC-U", "pcsx2_upscale_multiplier": "2x"]
        let host = try await play(model, game) { hosts }
        let start = try XCTUnwrap(host.started.first?.objectValue)
        XCTAssertEqual(start["console"], .string("ps2"))
        XCTAssertEqual(start["core"], .string("/test/pcsx2_libretro.dylib"))
        XCTAssertEqual(start["saves"], .string(model.retroFolder.appendingPathComponent("saves/ps2").standardizedFileURL.path))
        XCTAssertEqual(start["options"], .object(["pcsx2_fastboot": .string("enabled"), "pcsx2_anisotropic_filtering": .string("16x")]),
                       "only LRPS2's options, and its resolution not to a host without ps2ResolutionLimits; sharper textures start on")
        XCTAssertNil(start["initialDisc"])
    }

    func testAPs2GameOnAHostWithoutPs2SaysItNeedsUpdatingAndAMissingBiosAsksForItsFile() async throws {
        let (model, game) = try ps2Launcher(lrps2: true)
        model.setRetroHostPs2(true)
        var hosts: [FakePlayHost] = []
        var lists = false
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            fake.canPlayPs2 = lists
            hosts.append(fake)
            return fake
        }
        model.play(game)
        try await settle({ model.retroPlay?.host.phase == .ended }, "the game is never sent")
        XCTAssertEqual(hosts.first?.started.count, 0)
        XCTAssertEqual(model.retroPlay?.problem, .retroHostNoPs2Detail)
        XCTAssertEqual(TRetro.text(.retroHostNoPs2Detail), "This emulator host cannot play PS2 games. It needs updating.")
        await model.closeRetroGame()
        // That host, kept with no game, plays no PS2 game: a host that lists ps2 comes next.
        await model.retroHostKeeper.shutdown()

        lists = true
        let host = try await play(model, game) { hosts }
        host.gameStatus = try Self.status(ready: false, ended: true, errorCode: RetroErrorCode.bios)
        await model.retroPlay?.host.refresh()
        XCTAssertEqual(model.retroPlay?.problem, .retroHostPs2BiosDetail)
        var asked: [String] = []
        model.pickBios = { title in asked.append(title); return nil }
        XCTAssertTrue(model.handle(.options))
        XCTAssertEqual(asked, ["PS2 BIOS"])
    }

    // MARK: The Graphics page, as on Windows and Linux (Desktop's test/ui/retro_host_play_test.dart and retro_host_ps2_test.dart after #183)

    private static func coreFixture(_ name: String) throws -> RetroJSON {
        let url = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .appendingPathComponent("../AnyPS5CoreTests/Fixtures/\(name)").standardized
        return try RetroJSON.parse(Array(try Data(contentsOf: url)))
    }

    /// The status of the real host with SwanStation drawing on the GPU (AnyPS5CoreTests'
    /// Fixtures/retro-host-swanstation-status.json), with the option at each key of `selected` chosen
    /// and in effect at that index.
    private static func recordedStatus(selected: [String: Int] = [:], hardware: Bool = true) throws -> RetroStatus {
        var status = try RetroStatus.parse(try XCTUnwrap(try coreFixture("retro-host-swanstation-status.json").objectValue?["status"]))
        status.hardware = hardware
        for (key, index) in selected {
            let option = try XCTUnwrap(status.options[key])
            status.options[key] = RetroOption(key: key, title: option.title, values: option.values, labels: option.labels, selected: index,
                                              activeValue: option.values[index], restart: option.restart)
        }
        return status
    }

    /// LRPS2's options of the real host (AnyPS5CoreTests' Fixtures/retro-host-lrps2-status.json),
    /// as a game that is playing on the GPU.
    private static func lrps2Status() throws -> RetroStatus {
        var status = try RetroStatus.parse(try XCTUnwrap(try coreFixture("retro-host-lrps2-status.json").objectValue?["status"]), ps2: true)
        status.ready = true
        status.ended = false
        status.error = ""
        status.errorCode = ""
        status.hardware = true
        return status
    }

    private let hack = "swanstation_GPU_WidescreenHack"
    private let aspect = "swanstation_Display_AspectRatio"
    private let filter = "swanstation_GPU_TextureFilter"

    private func option(_ key: String, _ value: String) -> RetroJSON { .object(["key": .string(key), "value": .string(value)]) }

    /// A PS1 game playing `status` on a fake host, its menu open; the host.
    private func menuOpen(_ model: AppModel, _ game: Game, status: RetroStatus, hosts: @escaping () -> [FakePlayHost]) async throws -> FakePlayHost {
        let host = try await play(model, game, opened: hosts)
        host.gameStatus = status
        await model.retroPlay?.host.refresh()
        XCTAssertEqual(model.retroPlay?.host.phase, .playing)
        XCTAssertTrue(model.handle(.home))
        return host
    }

    private func choice(_ model: AppModel, _ id: String) throws -> (options: [String], selected: Int, set: (Int) -> Void) {
        guard case .choice(let options, let selected, let set) = try row(model, id).kind else {
            XCTFail("\(id) is not a choice")
            return ([], -1, { _ in })
        }
        return (options, selected, set)
    }

    func testTheGraphicsRowAfterAudioHoldsTheInternalResolutionNativeTo8xAndKeepsAChoiceTheHostTook() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        let host = try await menuOpen(model, game, status: try Self.recordedStatus()) { hosts }
        XCTAssertEqual(ids(model), ["resume", "section-audio", "section-graphics", "section-controller", "section-console", "section-advanced", "closeGame"],
                       "the internal resolution is no longer on the first page")
        let graphics = try row(model, "section-graphics")
        XCTAssertEqual(graphics.title, "Graphics")
        XCTAssertEqual(graphics.detail, "Resolution, textures and widescreen.")
        model.menuIndex = 2
        XCTAssertTrue(model.handle(.select))
        XCTAssertEqual(model.retroMenuTitle, "Graphics")
        XCTAssertEqual(ids(model), ["resolution", "smoothTextures", "fixWobbly3d", "widescreen"])
        let resolution = try row(model, "resolution")
        XCTAssertEqual(resolution.title, "Internal resolution")
        XCTAssertEqual(resolution.detail, "Draws the game sharper. Higher values need a faster graphics card.")
        let values = try choice(model, "resolution")
        XCTAssertEqual(values.options, ["Native", "2x", "3x", "4x", "6x", "8x"], "the host lists 1 to 8; 5x and 7x are not offered")
        XCTAssertEqual(values.selected, 0)
        values.set(3)
        try await settle({ model.preferences.retroHostOptions?["swanstation_GPU_ResolutionScale"] == "4" }, "kept once the host took it")
        XCTAssertTrue(host.args("option").contains(option("swanstation_GPU_ResolutionScale", "4")))
        XCTAssertEqual(model.retroPlay?.menuSection, .graphics, "the menu stays on Graphics")
        XCTAssertTrue(model.handle(.back))
        XCTAssertEqual(model.menuIndex, 2, "back on the Graphics row")
        XCTAssertEqual(AppModel.retroResolutionDetail(try XCTUnwrap(RetroResolutionChoice.of({
            var refused = try! Self.recordedStatus()
            refused.resolutionError = "too large"
            return refused
        }(), limitsPs2: false))), "The emulator can't show the resolution you saved, so the game uses Native.")
    }

    func testTheGraphicsRowsOfferWhatTheHostListsSendTheirOptionsTogetherAndKeepThem() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        let host = try await menuOpen(model, game, status: try Self.recordedStatus()) { hosts }
        try choose(model, "section-graphics")

        let smooth = try row(model, "smoothTextures")
        XCTAssertEqual(smooth.title, "Smooth textures")
        XCTAssertEqual(smooth.detail, "Softens blocky textures and sprites; 2D art can show seams.")
        XCTAssertEqual(try choice(model, "smoothTextures").options, ["Off", "Smooth", "Extra smooth"],
                       "Nearest, Bilinear and xBR; JINC2 and the No Edge Blending values are not offered")
        XCTAssertEqual(try choice(model, "smoothTextures").selected, 0)
        XCTAssertEqual(try row(model, "fixWobbly3d").title, "Fix wobbly 3D")
        XCTAssertEqual(try choice(model, "fixWobbly3d").options, ["Off", "On"])
        XCTAssertEqual(try choice(model, "fixWobbly3d").selected, 0, "the recorded game started without PGXP")
        XCTAssertEqual(try row(model, "widescreen").title, "Widescreen")
        XCTAssertEqual(try row(model, "widescreen").detail, "Shows more of a 3D game at 16:9. 2D games and drawn backgrounds can look wrong.")

        host.gameStatus = try Self.recordedStatus(selected: [hack: 0, aspect: 1])
        try choice(model, "widescreen").set(1)
        try await settle({ model.preferences.retroHostGameOptions?[game.titleID] == [self.hack: "true", self.aspect: "16:9"] },
                         "widescreen is kept for this game, under its states folder's name")
        XCTAssertEqual(host.args("option"), [option(hack, "true"), option(aspect, "16:9")], "the hack and its aspect ratio change together")
        XCTAssertEqual(model.retroStatesFolder(game, ps2: false).lastPathComponent, game.titleID)
        XCTAssertNil(model.preferences.retroHostOptions?[hack], "not for every game")
        XCTAssertEqual(try choice(model, "widescreen").selected, 1)
        XCTAssertEqual(try row(model, "widescreen").detail, "Shows more of a 3D game at 16:9. 2D games and drawn backgrounds can look wrong.", "in effect")

        host.answer("option", .bool(false))
        try choice(model, "fixWobbly3d").set(1)
        try await settle({ host.args("option").last == self.option("swanstation_GPU_PGXPEnable", "true") }, "sent")
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertNil(model.preferences.retroHostOptions?["swanstation_GPU_PGXPEnable"], "refused, so not kept")
    }

    func testWidescreenNeverStaysHalfSetARefusedAspectRatioSetsTheHackBackOneChoiceAtATime() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        let host = try await menuOpen(model, game, status: try Self.recordedStatus()) { hosts }
        try choose(model, "section-graphics")
        let aspect = self.aspect
        host.onCall = { [unowned host] method, args in
            guard method == "option" else { return }
            host.answer("option", .bool(args.objectValue?["key"] != .string(aspect)))
        }
        try choice(model, "widescreen").set(1)
        try await settle({ host.args("option").count == 3 }, "the hack, the refused aspect ratio, the hack set back")
        XCTAssertEqual(host.args("option"), [option(hack, "true"), option(aspect, "16:9"), option(hack, "false")],
                       "the hack is set back to what the host had")
        XCTAssertNil(model.preferences.retroHostGameOptions)
        XCTAssertNil(model.preferences.retroHostOptions?[hack])

        host.onCall = nil
        host.answer("option", .bool(true))
        let gate = PlayGate()
        host.callGate = gate
        try choice(model, "widescreen").set(1)
        try await settle({ host.args("option").count == 4 }, "the hack is being sent")
        try choice(model, "smoothTextures").set(1)
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertEqual(host.args("option").count, 4, "the second choice waits for none: it is not taken")
        host.callGate = nil
        gate.open()
        try await settle({ model.preferences.retroHostGameOptions?[game.titleID] == [self.hack: "true", aspect: "16:9"] }, "kept once both were taken")
        XCTAssertEqual(Array(host.args("option").dropFirst(3)), [option(hack, "true"), option(aspect, "16:9")], "widescreen's two options, and no texture filter")
        XCTAssertNil(model.preferences.retroHostOptions?[filter])
    }

    func testWhileTheHostDrawsWithoutTheGpuGraphicsOffersOnlyWidescreen() async throws {
        let (model, game, _) = try launcher()
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        _ = try await menuOpen(model, game, status: try Self.recordedStatus(hardware: false)) { hosts }
        try choose(model, "section-graphics")
        XCTAssertEqual(ids(model), ["widescreen"])
    }

    func testWidescreenChosenInOnePs1GameStartsThatGameOnlyWithItAlsoOnTheKeptHostAndSurvivesARestart() async throws {
        let (model, first, _) = try launcher()
        let root = try XCTUnwrap(model.libraryRoots.first)
        let folder = root.appendingPathComponent("Day Racer")
        try write(Data(), folder.appendingPathComponent("game.cue"))
        try write(try JSONSerialization.data(withJSONObject: ["platform": "ps1", "titleId": "SLUS00002", "name": "Day Racer", "disc": "game.cue"]),
                  folder.appendingPathComponent("retro.json"))
        model.scanAtOnce()
        let second = try XCTUnwrap(model.games.first { $0.name == "Day Racer" })
        let game = try XCTUnwrap(model.games.first { $0.name == first.name })
        XCTAssertNotEqual(game.titleID, second.titleID)
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            hosts.append(fake)
            return fake
        }
        model.selected = try XCTUnwrap(model.games.firstIndex(of: game))
        let host = try await menuOpen(model, game, status: try Self.recordedStatus()) { hosts }
        try choose(model, "section-graphics")
        host.gameStatus = try Self.recordedStatus(selected: [hack: 0, aspect: 1])
        try choice(model, "widescreen").set(1)
        try await settle({ model.preferences.retroHostGameOptions?[game.titleID]?[self.hack] == "true" }, "widescreen kept for the first game")
        try choice(model, "smoothTextures").set(1)
        try await settle({ model.preferences.retroHostOptions?[self.filter] == "Bilinear" }, "smooth textures kept for every game")
        XCTAssertNil(model.preferences.retroHostOptions?[hack])
        await model.closeRetroGame()
        XCTAssertTrue(model.retroHostKeeper.holding, "the host stays for the next game")

        func startedOptions(_ index: Int) throws -> [String: RetroJSON] {
            try XCTUnwrap(host.started[index].objectValue?["options"]?.objectValue)
        }
        model.selected = try XCTUnwrap(model.games.firstIndex(of: second))
        _ = try await play(model, second) { hosts }
        try await settle({ host.started.count == 2 }, "the other game started")
        XCTAssertEqual(hosts.count, 1, "on the kept host")
        let other = try startedOptions(1)
        XCTAssertNil(other[hack], "the other game starts without widescreen")
        XCTAssertNil(other[aspect])
        XCTAssertEqual(other[filter], .string("Bilinear"), "a choice kept for every game still reaches it")
        XCTAssertEqual(other["swanstation_GPU_PGXPEnable"], .string("true"))
        await model.closeRetroGame()

        let data = try XCTUnwrap(model.preferences.encoded())
        let saved = try XCTUnwrap(Preferences.read(data))
        XCTAssertEqual(saved.retroHostGameOptions, model.preferences.retroHostGameOptions, "saved and read back")
        model.preferences.retroHostGameOptions = nil
        model.preferences.retroHostGameOptions = saved.retroHostGameOptions
        model.selected = try XCTUnwrap(model.games.firstIndex(of: game))
        _ = try await play(model, game) { hosts }
        try await settle({ host.started.count == 3 }, "the first game started again")
        let again = try startedOptions(2)
        XCTAssertEqual(again[hack], .string("true"))
        XCTAssertEqual(again[aspect], .string("16:9"))
        XCTAssertEqual(again[filter], .string("Bilinear"))
    }

    func testAPs2GamesGraphicsRowSaysTheRefusalAndItsPageOffersSharperTexturesAndWidescreen() async throws {
        let (model, game) = try ps2Launcher(lrps2: true)
        model.setRetroHostPs2(true)
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            fake.canPlayPs2 = true
            fake.limitsPs2Resolution = true
            hosts.append(fake)
            return fake
        }
        let refusal = try RetroStatus.parse(try XCTUnwrap(try Self.coreFixture("retro-host-ps2-resolution-status.json").objectValue?["reply"]?.objectValue?["result"]),
                                            ps2: true)
        let host = try await menuOpen(model, game, status: refusal) { hosts }
        XCTAssertTrue(ids(model).contains("section-graphics"))
        XCTAssertFalse(ids(model).contains("section-advanced"), "LRPS2's VR, the recording's other option, is not shown")
        XCTAssertEqual(try row(model, "section-graphics").detail, "The emulator can't show the resolution you saved, so the game uses 4x.",
                       "the refusal shows before Graphics is opened")
        try choose(model, "section-graphics")
        XCTAssertEqual(ids(model), ["resolution"], "the recording lists no other graphics option")
        XCTAssertEqual(try row(model, "resolution").detail, "The emulator can't show the resolution you saved, so the game uses 4x.")

        host.gameStatus = try Self.lrps2Status()
        await model.retroPlay?.host.refresh()
        XCTAssertEqual(ids(model), ["resolution", "sharperTextures", "widescreen"])
        XCTAssertEqual(try choice(model, "resolution").options, ["Native", "2x", "4x", "8x"])
        XCTAssertEqual(try row(model, "sharperTextures").title, "Sharper textures")
        XCTAssertEqual(try row(model, "sharperTextures").detail, "Keeps textures sharp on surfaces seen at an angle.")
        XCTAssertEqual(try choice(model, "sharperTextures").options, ["Off", "On"])
        XCTAssertEqual(try choice(model, "widescreen").options, ["Off", "On"], "16:10, 21:9 and 32:9 are not offered")
        XCTAssertEqual(try row(model, "widescreen").detail, "Changes take effect when the game is started again.", "LRPS2 patches the game at boot")
        let settled = RetroGraphicsChoice(setting: .widescreenPs2, values: [], selected: 0, note: .none)
        XCTAssertEqual(AppModel.retroGraphicsDetail(settled), "Shows the game at 16:9 if the game supports it.")
        try choice(model, "widescreen").set(1)
        try await settle({ model.preferences.retroHostOptions?["pcsx2_widescreen_hint"] == "enabled (16:9)" }, "kept for every PS2 game")
        XCTAssertNil(model.preferences.retroHostGameOptions, "PS2 widescreen is not kept per game")
        XCTAssertEqual(host.args("option").last, option("pcsx2_widescreen_hint", "enabled (16:9)"))
    }

    // MARK: Auto, as on Windows and Linux (Desktop's test/ui/retro_host_play_test.dart after #199)

    private let scaleKey = RetroResolution.ps1Key

    /// The recorded real status at `scale`, with the host's measurement of the game (`speed`, or
    /// none yet) and its GPU, as a host with `gamePerformance` sends it.
    private static func measured(_ scale: Int, _ speed: Double?, work: Double = 0.1) throws -> RetroStatus {
        var status = try recordedStatus(selected: [RetroResolution.ps1Key: scale - 1])
        status.performance = speed.map { RetroPerformance(speed: $0, work: work, seconds: 5) }
        status.gpu = RetroGpu(renderer: "RTX", vendor: "NVIDIA", maxTexture: 16384)
        return status
    }

    /// A launcher whose hosts list `gamePerformance` (or, with `reports` false, do not), with Auto
    /// judging only when a test asks, by `clock`, for a view `height` pixels high.
    private func autoLauncher(reports: Bool = true, height: Double = 1080, clock: PlayClock = PlayClock()) throws
        -> (AppModel, Game, () -> [FakePlayHost]) {
        let (model, game, _) = try launcher()
        let made = PlayHosts()
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            fake.reportsPerformance = reports
            made.hosts.append(fake)
            return fake
        }
        model.retroAutoEvery = .seconds(3600)
        model.retroAutoClock = { clock.now }
        model.retroDisplayHeight = { height }
        return (model, game, { made.hosts })
    }

    private func optionValues(_ host: FakePlayHost) -> [String] {
        host.args("option").compactMap { $0.objectValue?["value"]?.stringValue }
    }

    func testAutoOnAHostThatMeasuresSpeedTheStartScaleTheRowAndAHandPickedValue() async throws {
        let (model, game, hosts) = try autoLauncher()
        let host = try await menuOpen(model, game, status: try Self.recordedStatus(selected: [scaleKey: 1]), hosts: hosts)
        XCTAssertEqual(host.started.first?.objectValue?["options"]?.objectValue?[scaleKey], .string("2"),
                       "nothing learned of this game yet: 2x, below the 5x a 1080-line view needs")
        XCTAssertNotNil(model.retroPlay?.auto)
        try choose(model, "section-graphics")
        let values = try choice(model, "resolution")
        XCTAssertEqual(values.options, ["Auto (2x)", "Native", "2x", "3x", "4x", "6x", "8x"])
        XCTAssertEqual(values.selected, 0)

        values.set(2)
        try await settle({ model.preferences.retroHostOptions?[self.scaleKey] == "2" }, "kept")
        XCTAssertEqual(host.args("option"), [], "the scale Auto chose, picked by hand, is kept without being sent again")
        XCTAssertNil(model.retroPlay?.auto, "a hand-picked value turns Auto off")
        XCTAssertEqual(try choice(model, "resolution").selected, 2)

        try choice(model, "resolution").set(0)
        try await settle({ model.retroPlay?.auto != nil }, "Auto again")
        XCTAssertNil(model.preferences.retroHostOptions?[scaleKey])
        XCTAssertEqual(try choice(model, "resolution").selected, 0)
    }

    /// A game on Auto at 4x that reads slow twice, so Auto asks for 3x, and the host holds that
    /// change until the test opens `gate`; the menu is then open on its Graphics page.
    private func autoChangeOnItsWay(_ model: AppModel, _ game: Game, _ hosts: @escaping () -> [FakePlayHost], _ clock: PlayClock) async throws
        -> (FakePlayHost, RetroAutoController, PlayGate) {
        let host = try await play(model, game, opened: hosts)
        host.gameStatus = try Self.measured(4, nil)
        await model.retroPlay?.host.refresh()
        let auto = try XCTUnwrap(model.retroPlay?.auto)
        let gate = PlayGate()
        clock.now = .seconds(20)
        host.gameStatus = try Self.measured(4, 0.6, work: 1.5)
        await model.retroPlay?.host.refresh()
        await auto.tick()
        clock.now = .seconds(25)
        await model.retroPlay?.host.refresh()
        host.callGate = gate
        Task { await auto.tick() }
        try await settle({ self.optionValues(host) == ["3"] }, "Auto lowers 4x to 3x; the host has not answered")
        XCTAssertTrue(model.handle(.home))
        try choose(model, "section-graphics")
        return (host, auto, gate)
    }

    func testAValueChosenWhileAnAutoChangeIsStillBeingSentIsTheOneTheGameKeeps() async throws {
        let clock = PlayClock()
        let (model, game, hosts) = try autoLauncher(clock: clock)
        let (host, _, gate) = try await autoChangeOnItsWay(model, game, hosts, clock)
        let row = try choice(model, "resolution")
        row.set(try XCTUnwrap(row.options.firstIndex(of: "4x")))
        try await Task.sleep(for: .milliseconds(50))
        XCTAssertEqual(optionValues(host), ["3"], "the player's 4x waits for Auto's change to be answered")

        host.gameStatus = try Self.measured(3, nil)
        host.callGate = nil
        gate.open()
        try await settle({ model.preferences.retroHostOptions?[self.scaleKey] == "4" }, "kept once the host took it")
        XCTAssertEqual(optionValues(host), ["3", "4"], "the player's value is sent last, so the game draws at it")
        XCTAssertNil(model.retroPlay?.auto)
    }

    func testChoicesMadeWhileAnAutoChangeIsBeingSentOnlyTheLastOneMadeIsActedOn() async throws {
        for last in ["2x", "3x", "Auto"] {
            let clock = PlayClock()
            let (model, game, hosts) = try autoLauncher(clock: clock)
            let (host, auto, gate) = try await autoChangeOnItsWay(model, game, hosts, clock)
            let row = try choice(model, "resolution")
            row.set(try XCTUnwrap(row.options.firstIndex(of: "4x")))
            try await Task.sleep(for: .milliseconds(20))
            let index = try last == "Auto" ? 0 : XCTUnwrap(row.options.firstIndex(of: last))
            row.set(index)
            try await Task.sleep(for: .milliseconds(20))
            host.gameStatus = try Self.measured(3, nil)
            host.callGate = nil
            gate.open()
            switch last {
            case "2x":
                try await settle({ model.preferences.retroHostOptions?[self.scaleKey] == "2" }, "2x kept")
                XCTAssertEqual(optionValues(host), ["3", "2"], "the 4x made before 2x is never sent")
                XCTAssertNil(model.retroPlay?.auto)
            case "3x":
                try await settle({ model.preferences.retroHostOptions?[self.scaleKey] == "3" }, "3x kept")
                XCTAssertEqual(optionValues(host), ["3"], "3x is the scale Auto's change left: kept, not sent again")
                XCTAssertNil(model.retroPlay?.auto)
            default:
                try await settle({ model.retroPlay?.auto.map { $0 !== auto } ?? false }, "Auto, the last choice, goes on")
                try await Task.sleep(for: .milliseconds(30))
                XCTAssertEqual(optionValues(host), ["3"], "the 4x made before Auto is never sent")
                XCTAssertNil(model.preferences.retroHostOptions?[scaleKey])
            }
            await model.closeRetroGame()
        }
    }

    func testAValueTheHostRefusesLeavesAGameOnAuto() async throws {
        let (model, game, hosts) = try autoLauncher()
        let host = try await menuOpen(model, game, status: try Self.measured(2, nil), hosts: hosts)
        host.answer("option", .bool(false))
        try choose(model, "section-graphics")
        let row = try choice(model, "resolution")
        row.set(try XCTUnwrap(row.options.firstIndex(of: "4x")))
        try await settle({ self.optionValues(host) == ["4"] }, "sent")
        try await settle({ model.retroPlay?.auto != nil }, "still on Auto")
        XCTAssertNil(model.preferences.retroHostOptions?[scaleKey])
        XCTAssertEqual(try choice(model, "resolution").selected, 0)
    }

    func testAutoStartsAGameAtWhatItLearnedOfIt() async throws {
        let (model, game, hosts) = try autoLauncher(height: 1440)
        model.preferences.retroHostAuto = RetroAutoMemories([game.titleID: RetroAutoMemory(gpu: "RTX", host: "1.2.0", config: "", scale: 8, slow: [8])])
        let host = try await play(model, game, opened: hosts)
        XCTAssertEqual(host.started.first?.objectValue?["options"]?.objectValue?[scaleKey], .string("6"),
                       "the scale it last used ran slow: the largest below it, within the 6x a 1440-line view needs")

        let data = try XCTUnwrap(model.preferences.encoded())
        XCTAssertEqual(Preferences.read(data)?.retroHostAuto, model.preferences.retroHostAuto, "kept in the preferences")
        var file = try XCTUnwrap(try JSONSerialization.jsonObject(with: data) as? [String: Any])
        var auto = try XCTUnwrap(file["retroHostAuto"] as? [String: Any])
        auto["SLUS99999"] = ["gpu": 3]
        file["retroHostAuto"] = auto
        let read = try XCTUnwrap(Preferences.read(try JSONSerialization.data(withJSONObject: file)), "one bad memory never loses the preferences")
        XCTAssertEqual(read.retroHostAuto?.games.keys.sorted(), [game.titleID])
    }

    func testWithoutGamePerformanceThereIsNoAutoAndTheGameStartsAsBefore() async throws {
        let (model, game, hosts) = try autoLauncher(reports: false)
        let host = try await menuOpen(model, game, status: try Self.recordedStatus(), hosts: hosts)
        XCTAssertNil(host.started.first?.objectValue?["options"]?.objectValue?[scaleKey])
        try choose(model, "section-graphics")
        XCTAssertEqual(try choice(model, "resolution").options.first, "Native")
    }

    func testAKeptResolutionStartsTheGameAtItWithAutoOfferedButNotChosen() async throws {
        let (model, game, hosts) = try autoLauncher()
        model.preferences.retroHostOptions = [scaleKey: "3"]
        let host = try await menuOpen(model, game, status: try Self.recordedStatus(selected: [scaleKey: 2]), hosts: hosts)
        XCTAssertEqual(host.started.first?.objectValue?["options"]?.objectValue?[scaleKey], .string("3"))
        XCTAssertNil(model.retroPlay?.auto)
        try choose(model, "section-graphics")
        let values = try choice(model, "resolution")
        XCTAssertEqual(values.options.first, "Auto (3x)", "offered, not chosen")
        XCTAssertEqual(values.selected, 3)
    }

    func testTheAutoWordsInTurkish() throws {
        let turkish = try XCTUnwrap(try JSONSerialization.jsonObject(with: Data(contentsOf: T.sourceFolder.appendingPathComponent("tr.json"))) as? [String: String])
        XCTAssertEqual(turkish["retroResolutionAuto"], "Otomatik (%@)")
        XCTAssertEqual(TRetro.format(.retroResolutionAuto, "2x"), "Auto (2x)", "the launcher speaks English in tests")
    }

    func testTheMenuWordsInTurkishSayKontrolcu() throws {
        let turkish = try XCTUnwrap(try JSONSerialization.jsonObject(with: Data(contentsOf: T.sourceFolder.appendingPathComponent("tr.json"))) as? [String: String])
        XCTAssertEqual(turkish["retroMenuController"], "Kontrolcü")
        XCTAssertEqual(turkish["retroHostLoading"], "Oyun yükleniyor…")
    }

    // MARK: Save states, as on Windows and Linux (Desktop's test/ui/retro_host_save_states_test.dart)

    /// What the recorded host built from the save-states branch answered (AnyPS5CoreTests'
    /// Fixtures/retro-host-save-states-recording.json, Desktop's recording): a save, a load, and the
    /// words of its refusals.
    private static let saved: RetroJSON = .object(["bytes": .int(88), "micros": .int(15207)])
    private static let loaded: RetroJSON = .object(["bytes": .int(88), "micros": .int(3253)])
    private static func refusal(_ code: String) -> RetroCallError {
        let words = [RetroCallError.otherCore: "The state was saved by another core or core build.",
                     RetroCallError.otherGame: "The state was saved from another game.",
                     RetroCallError.badState: "The file is not a state file this host reads.",
                     RetroCallError.coreRefused: "The core could not save or load the state.",
                     RetroCallError.fileError: "The state file could not be written or read.",
                     RetroCallError.noState: "There is no state file there."]
        return RetroCallError(code: code, message: words[code] ?? "")
    }

    private func ids(_ model: AppModel) -> [String] { model.retroMenuPanelRows().map(\.id) }

    private func row(_ model: AppModel, _ id: String) throws -> PanelRow {
        try XCTUnwrap(model.retroMenuPanelRows().first { $0.id == id }, "no row \(id)")
    }

    /// Chooses the row `id`, as Select on it does.
    private func choose(_ model: AppModel, _ id: String) throws {
        guard case .action(_, let run) = try row(model, id).kind else { return XCTFail("\(id) cannot be chosen") }
        run()
    }

    private func chosen(_ model: AppModel, _ id: String) throws -> Bool {
        if case .action = try row(model, id).kind { return true }
        return false
    }

    /// The game's states folder, as the launcher keeps it, for the disc `start.disc` names.
    private func folder(_ model: AppModel, _ game: Game, ps2: Bool = false) throws -> RetroStateFolder {
        RetroStateFolder(folder: model.retroStatesFolder(game, ps2: ps2).standardizedFileURL.path,
                         disc: try XCTUnwrap(game.retro?.path.standardizedFileURL.path))
    }

    private func saveCalls(_ host: FakePlayHost) -> [RetroJSON] { host.args("saveState") }

    /// A PS1 game playing on a host that lists `saveStates` (unless `lists` is false), with a state in
    /// each slot of `slots` (and a picture for each of `pictures`) before it starts, its first frame
    /// shown unless `ready` is false.
    private func playing(lists: Bool = true, slots: [Int] = [], pictures: [Int: Data] = [:],
                         ready: Bool = true) async throws -> (AppModel, Game, FakePlayHost) {
        let (model, game, _) = try launcher()
        let states = try folder(model, game)
        for slot in slots { try write(Data([1]), URL(fileURLWithPath: states.statePath(slot))) }
        for (slot, png) in pictures { try write(png, URL(fileURLWithPath: states.picturePath(slot))) }
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            fake.canSaveStates = lists
            hosts.append(fake)
            return fake
        }
        let host = try await play(model, game) { hosts }
        if ready {
            host.gameStatus = try Self.status(ready: true)
            await model.retroPlay?.host.refresh()
        }
        await model.retroPlay?.states.refresh()
        return (model, game, host)
    }

    /// PS in the game, and the game paused under its menu, so a gate set after it holds only what
    /// the test asks for.
    private func openMenu(_ model: AppModel, _ host: FakePlayHost) async throws {
        XCTAssertTrue(model.handle(.home))
        XCTAssertEqual(model.overlay, .retroMenu)
        try await settle({ host.args("pause").last == .bool(true) }, "the game is paused under its menu")
    }

    /// The host writes a state's file as it saves it, as the recorded host did.
    private func hostWritesStates(_ host: FakePlayHost, _ states: RetroStateFolder) {
        host.onCall = { method, args in
            guard method == "saveState", let slot = args.objectValue?["slot"]?.intValue else { return }
            let path = states.statePath(slot)
            try? FileManager.default.createDirectory(atPath: (path as NSString).deletingLastPathComponent, withIntermediateDirectories: true)
            try? Data([1, 2, 3]).write(to: URL(fileURLWithPath: path))
        }
    }

    func testAGameStartsWithItsOwnStatesFolderAndItsMenuHasSaveStateAndLoadState() async throws {
        let (model, game, host) = try await playing()
        let states = model.retroStatesFolder(game, ps2: false).standardizedFileURL.path
        XCTAssertEqual(host.started.first?.objectValue?["states"], .string(states))
        XCTAssertEqual((states as NSString).lastPathComponent, "PS1-SLUS00001", "named by the game's title ID")
        XCTAssertEqual(((states as NSString).deletingLastPathComponent as NSString).lastPathComponent, "ps1")
        XCTAssertEqual(TRetro.text(.retroMenuSaveState), "Save state", "sentence case, as every row")
        XCTAssertEqual(TRetro.text(.retroMenuLoadState), "Load state")
        XCTAssertTrue(model.handle(.home))
        XCTAssertEqual(ids(model), ["resume", "saveState", "loadState", "section-audio", "section-console", "section-advanced", "closeGame"],
                       "after the discs (none here), before the sections")
        XCTAssertEqual(try row(model, "saveState").detail, "Keep this moment in a slot, to come back to it later.")
        XCTAssertFalse(try chosen(model, "loadState"), "nothing to load yet")
        XCTAssertEqual(try row(model, "loadState").detail, "No state of this game is saved yet.")
        // Focus passes over Load state, which cannot be chosen.
        model.menuIndex = 1
        XCTAssertTrue(model.handle(.down))
        XCTAssertEqual(model.menuIndex, 3)
    }

    func testAPs2GamesStatesAreKeptApartFromPs1Games() async throws {
        let (model, game) = try ps2Launcher(lrps2: true)
        model.setRetroHostPs2(true)
        var hosts: [FakePlayHost] = []
        model.openRetroHost = { _, _, _, _ in
            let fake = FakePlayHost()
            fake.canPlayPs2 = true
            fake.canSaveStates = true
            hosts.append(fake)
            return fake
        }
        let host = try await play(model, game) { hosts }
        let states = model.retroStatesFolder(game, ps2: true).standardizedFileURL.path
        XCTAssertEqual(host.started.first?.objectValue?["states"], .string(states))
        XCTAssertTrue(states.hasSuffix("/retro/states/ps2/PS2-SLUS20001"), states)
    }

    func testTwoGamesWhoseDiscsHaveTheSameNameKeepTheirStatesApart() throws {
        let (model, night, _) = try launcher()
        let root = try XCTUnwrap(model.libraryRoots.first)
        let other = root.appendingPathComponent("Day Racer")
        try write(Data(), other.appendingPathComponent("game.cue"))
        try write(try JSONSerialization.data(withJSONObject: ["platform": "ps1", "titleId": "SLUS0-0001", "name": "Day Racer", "disc": "game.cue"]),
                  other.appendingPathComponent("retro.json"))
        model.scanAtOnce()
        let day = try XCTUnwrap(model.games.first { $0.name == "Day Racer" })
        let dayStates = try folder(model, day)
        let nightStates = try folder(model, night)
        XCTAssertEqual((dayStates.statePath(0) as NSString).lastPathComponent, (nightStates.statePath(0) as NSString).lastPathComponent,
                       "the host names both alike")
        XCTAssertNotEqual(dayStates.statePath(0), nightStates.statePath(0))
    }

    func testAHostWithoutSaveStatesIsSentNoStatesFolderAndTheMenuHasNoSaveState() async throws {
        let (model, _, host) = try await playing(lists: false)
        XCTAssertNil(host.started.first?.objectValue?["states"])
        XCTAssertTrue(model.handle(.home))
        XCTAssertFalse(ids(model).contains("saveState"))
        XCTAssertFalse(ids(model).contains("loadState"))
    }

    func testSaveStateAnEmptySlotSavesAtOnceAndAUsedOneAsksFirst() async throws {
        let (model, game, host) = try await playing()
        hostWritesStates(host, try folder(model, game))
        host.answer("saveState", Self.saved)
        try await openMenu(model, host)
        try choose(model, "saveState")
        XCTAssertEqual(model.retroMenuTitle, "Save state")
        XCTAssertEqual(ids(model), (0..<RetroStateFolder.slots).map { "state-\($0)" })
        XCTAssertEqual(try row(model, "state-0").title, "Slot 1")
        XCTAssertEqual(try row(model, "state-0").detail, "Empty")
        XCTAssertEqual(try row(model, "state-0").pictureAspect, model.retroPlay?.host.aspect, "its picture's place is kept")
        XCTAssertEqual(model.menuIndex, 0)

        try choose(model, "state-0")
        try await settle({ model.overlay == nil }, "back to the game once it is saved")
        XCTAssertEqual(saveCalls(host), [.object(["slot": .int(0)])])
        XCTAssertEqual(model.toast?.text, "Saved in slot 1")
        try await settle({ host.args("pause").last == .bool(false) }, "the game goes on")

        XCTAssertTrue(model.handle(.home))
        XCTAssertTrue(try chosen(model, "loadState"))
        XCTAssertEqual(try row(model, "loadState").detail, "Go back to a moment you saved. The memory card goes back to that moment too.",
                       "a PS1 card goes back too")
        try choose(model, "saveState")
        let when = try XCTUnwrap(try row(model, "state-0").detail)
        XCTAssertNotNil(when.range(of: #"^\d{4}-\d\d-\d\d \d\d:\d\d$"#, options: .regularExpression), when)
        model.menuIndex = 0
        try choose(model, "state-0")
        XCTAssertEqual(model.overlay, .retroOverwriteState)
        XCTAssertEqual(model.retroOverwriteQuestion?.title, "Overwrite slot 1?")
        XCTAssertEqual(model.retroOverwriteQuestion?.detail, "The state saved \(when) is replaced by this moment.")
        XCTAssertEqual(model.menuIndex, 0, "Cancel first, where the focus starts")

        XCTAssertTrue(model.handle(.back))
        XCTAssertEqual(model.overlay, .retroMenu, "Back goes back to Save state")
        XCTAssertEqual(model.retroMenuTitle, "Save state")
        XCTAssertEqual(saveCalls(host).count, 1)
        // The menu opens on a task of its own: once it ran, the question has not closed it.
        try await settle({ model.retroPlay?.menu.isOpen == true }, "the game stays paused")
        XCTAssertEqual(host.args("pause").last, .bool(true))

        try choose(model, "state-0")
        XCTAssertTrue(model.handle(.right))
        XCTAssertEqual(model.menuIndex, 1)
        XCTAssertTrue(model.handle(.select))
        try await settle({ model.overlay == nil }, "overwritten, back to the game")
        XCTAssertEqual(saveCalls(host).count, 2)

        try await openMenu(model, host)
        try choose(model, "saveState")
        XCTAssertTrue(model.handle(.back))
        XCTAssertNil(model.retroPlay?.statePage)
        XCTAssertEqual(model.menuIndex, 1, "on the Save state row")
    }

    func testSaveStateAndLoadStateShowOnceTheGameHasShownItsFirstFrameKeepingTheFocus() async throws {
        let (model, _, host) = try await playing(ready: false)
        XCTAssertEqual(model.retroPlay?.host.phase, .loading)
        // PS gives a start up while the game loads; the menu opened all the same.
        model.openRetroMenu()
        XCTAssertEqual(model.overlay, .retroMenu)
        XCTAssertEqual(ids(model), ["resume", "section-audio", "section-console", "section-advanced", "closeGame"], "the host saves nothing yet")
        model.menuIndex = 4
        host.gameStatus = try Self.status(ready: true)
        await model.retroPlay?.host.refresh()
        XCTAssertEqual(model.retroPlay?.host.phase, .playing)
        XCTAssertEqual(ids(model), ["resume", "saveState", "loadState", "section-audio", "section-console", "section-advanced", "closeGame"])
        XCTAssertEqual(ids(model)[model.menuIndex], "closeGame", "the focus stays on the row it was on")
    }

    func testASlotSaysSavingOrLoadingWhileItsCallRunsAndNothingElseStartsMeanwhile() async throws {
        let (model, game, host) = try await playing()
        hostWritesStates(host, try folder(model, game))
        host.answer("saveState", Self.saved)
        host.answer("loadState", Self.loaded)
        try await openMenu(model, host)
        try choose(model, "saveState")
        let gate = PlayGate()
        host.callGate = gate
        try choose(model, "state-2")
        try await settle({ (try? self.row(model, "state-2").detail) == "Saving…" })
        XCTAssertEqual(try row(model, "state-3").detail, "Empty")
        try choose(model, "state-3")
        await Task.yield()
        XCTAssertEqual(saveCalls(host).count, 1, "one at a time")
        host.callGate = nil
        gate.open()
        try await settle({ model.overlay == nil })

        try await openMenu(model, host)
        try choose(model, "loadState")
        let loading = PlayGate()
        host.callGate = loading
        try choose(model, "state-2")
        try await settle({ (try? self.row(model, "state-2").detail) == "Loading…" })
        host.callGate = nil
        loading.open()
        try await settle({ model.toast?.text == "Slot 3 loaded" })
    }

    func testASecondPressOnAnEmptySlotWhileTheFirstSaveRunsIsLetGo() async throws {
        let (model, game, host) = try await playing()
        hostWritesStates(host, try folder(model, game))
        host.answer("saveState", Self.saved)
        try await openMenu(model, host)
        try choose(model, "saveState")
        let gate = PlayGate()
        host.callGate = gate
        model.toast = nil
        // Both presses, and Cross on another empty slot, come before the first save's task has run.
        try choose(model, "state-2")
        try choose(model, "state-2")
        XCTAssertTrue(model.handle(.select))
        try await settle({ host.methods.contains("saveState") })
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(saveCalls(host).count, 1, "one save")
        XCTAssertNil(model.toast, "the press that came meanwhile says nothing")
        host.callGate = nil
        gate.open()
        try await settle({ model.overlay == nil })
        XCTAssertEqual(model.toast?.text, "Saved in slot 3")
        XCTAssertEqual(saveCalls(host).count, 1)
    }

    func testASaveThatDoesNotWorkSaysSoAndStaysOnSaveState() async throws {
        let (model, _, host) = try await playing()
        host.refuse("saveState", RetroCallError(code: RetroCallError.fileError, message: "not written"))
        try await openMenu(model, host)
        try choose(model, "saveState")
        try choose(model, "state-3")
        try await settle({ model.toast != nil })
        XCTAssertEqual(model.toast?.text, "The state could not be saved.")
        XCTAssertEqual(model.overlay, .retroMenu)
        XCTAssertEqual(model.retroPlay?.statePage, .save)
    }

    func testLoadStateASavedSlotLoadsAndARefusedOneSaysWhyInPlainWords() async throws {
        let png = Data([137, 80, 78, 71, 13, 10, 26, 10])
        let (model, _, host) = try await playing(slots: [1, 4], pictures: [1: png])
        try await openMenu(model, host)
        try choose(model, "loadState")
        XCTAssertEqual(model.retroMenuTitle, "Load state")
        XCTAssertFalse(try chosen(model, "state-0"), "an empty slot cannot be loaded")
        XCTAssertTrue(try chosen(model, "state-1"))
        XCTAssertEqual(try row(model, "state-1").picture, png)
        XCTAssertNil(try row(model, "state-4").picture)
        XCTAssertEqual(try row(model, "state-4").pictureAspect, model.retroPlay?.host.aspect, "its place is kept")
        XCTAssertEqual(model.menuIndex, 1, "on the first slot that holds a state")

        for (code, words) in [(RetroCallError.otherCore, "This state was saved by another version of the emulator, so it cannot be loaded."),
                              (RetroCallError.otherGame, "This state was saved from another game, so it cannot be loaded."),
                              (RetroCallError.badState, "This state file is damaged or was made by a newer emulator, so it cannot be loaded."),
                              (RetroCallError.coreRefused, "The state could not be loaded."),
                              (RetroCallError.fileError, "The state could not be loaded.")] {
            model.toast = nil
            host.refuse("loadState", Self.refusal(code))
            try choose(model, "state-1")
            try await settle({ model.toast != nil }, code)
            XCTAssertEqual(model.toast?.text, words, code)
            XCTAssertEqual(model.overlay, .retroMenu, "\(code): still on Load state")
            XCTAssertEqual(model.retroPlay?.statePage, .load)
        }

        host.refuse("loadState", nil)
        host.answer("loadState", Self.loaded)
        try choose(model, "state-4")
        try await settle({ model.overlay == nil }, "back to the game, which goes on from the state")
        XCTAssertEqual(host.args("loadState").last, .object(["slot": .int(4)]))
        XCTAssertEqual(model.toast?.text, "Slot 5 loaded")
    }

    func testALoadThatAnswersAfterTheMenuWasLeftAndOpenedAgainLeavesTheNewVisitAlone() async throws {
        let (model, _, host) = try await playing(slots: [0])
        host.answer("loadState", Self.loaded)
        try await openMenu(model, host)
        try choose(model, "loadState")
        let gate = PlayGate()
        host.callGate = gate
        try choose(model, "state-0")
        try await settle({ host.methods.contains("loadState") })
        model.resumeRetroGame()
        host.callGate = nil
        model.openRetroMenu()
        try choose(model, "loadState")
        gate.open()
        try await settle({ model.toast?.text == "Slot 1 loaded" })
        XCTAssertEqual(model.overlay, .retroMenu, "the menu opened again stays open")
        XCTAssertEqual(model.retroPlay?.statePage, .load)
    }

    func testASlotFoundEmptyOnLoadSaysItCouldNotBeLoadedAndShowsAsEmpty() async throws {
        let (model, game, host) = try await playing(slots: [2])
        try await openMenu(model, host)
        try choose(model, "loadState")
        try FileManager.default.removeItem(atPath: try folder(model, game).statePath(2))
        host.refuse("loadState", Self.refusal(RetroCallError.noState))
        try choose(model, "state-2")
        try await settle({ model.toast != nil })
        XCTAssertEqual(model.toast?.text, "The state could not be loaded.")
        try await settle({ (try? self.chosen(model, "state-2")) == false }, "read again, the slot is empty")
    }

    func testPsOnOverwriteSlotGoesBackToSaveStateAndTheGameEndingClosesBoth() async throws {
        let (model, _, host) = try await playing(slots: [0])
        host.answer("saveState", Self.saved)
        try await openMenu(model, host)
        try choose(model, "saveState")
        try choose(model, "state-0")
        XCTAssertEqual(model.overlay, .retroOverwriteState)
        XCTAssertTrue(model.handle(.home))
        XCTAssertEqual(model.overlay, .retroMenu)
        XCTAssertEqual(model.retroPlay?.statePage, .save)
        try choose(model, "state-0")
        XCTAssertTrue(model.handle(.options))
        XCTAssertEqual(model.overlay, .retroMenu, "Options goes back to Save state too")
        XCTAssertEqual(model.retroPlay?.statePage, .save)
        XCTAssertEqual(model.menuIndex, 0, "on that slot")
        XCTAssertTrue(saveCalls(host).isEmpty)
        try choose(model, "state-0")
        model.homeButton(hold: true)
        XCTAssertNil(model.overlay, "held PS goes back to the game")
        try await settle({ model.retroPlay?.menu.isOpen == false })

        model.openRetroMenu()
        try choose(model, "saveState")
        try choose(model, "state-0")
        XCTAssertEqual(model.overlay, .retroOverwriteState)
        host.gameStatus = try Self.status(ready: true, ended: true, errorCode: RetroErrorCode.core)
        await model.retroPlay?.host.refresh()
        XCTAssertNil(model.overlay, "the question goes with the game")
        XCTAssertNil(model.retroPlay?.statePage)
    }

    func testAPs1LoadAnsweredFalseThatEndedTheGameWithOtherSaysTheCardMayBeBackAtThatMoment() async throws {
        let (model, _, host) = try await playing(slots: [0])
        host.answer("loadState", .bool(false))
        try await openMenu(model, host)
        try choose(model, "loadState")
        try choose(model, "state-0")
        try await settle({ model.toast != nil })
        XCTAssertEqual(model.toast?.text, "The state could not be loaded.")
        host.gameStatus = try Self.status(ready: true, ended: true, errorCode: RetroErrorCode.other)
        await model.retroPlay?.host.refresh()
        XCTAssertEqual(model.toast?.text, "The game stopped while the state was loading, so the memory card may already be back at that moment.")
    }

    func testAPs1LoadAnsweredFalseThatLeftTheGamePlayingSaysNothingOfTheCardAtALaterOtherEnding() async throws {
        let (model, _, host) = try await playing(slots: [0])
        host.answer("loadState", .bool(false))
        try await openMenu(model, host)
        try choose(model, "loadState")
        try choose(model, "state-0")
        try await settle({ model.toast != nil })
        let play = try XCTUnwrap(model.retroPlay)
        XCTAssertTrue(play.states.loadAnsweredFalse)
        await play.host.refresh()
        XCTAssertFalse(play.states.loadAnsweredFalse, "a status after the reply says the game plays on")
        model.resumeRetroGame()
        host.gameStatus = try Self.status(ready: true, ended: true, errorCode: RetroErrorCode.other)
        await play.host.refresh()
        XCTAssertEqual(play.host.phase, .ended)
        XCTAssertFalse(play.loadCardWarned)
        XCTAssertNotEqual(model.toast?.text, TRetro.text(.retroStateCardAfterEnd), "that ending is not the load's")
    }

    func testClosingAPs1GameWhileALoadRunsThatThenEndsItWithOtherStillSaysSo() async throws {
        let (model, _, host) = try await playing(slots: [0])
        host.answer("loadState", .bool(false))
        try await openMenu(model, host)
        try choose(model, "loadState")
        let gate = PlayGate()
        host.callGate = gate
        try choose(model, "state-0")
        try await settle({ host.methods.contains("loadState") })
        let closing = Task { await model.closeRetroGame() }
        await Task.yield()
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertFalse(host.methods.contains("stop"), "stop waits for the reply")
        host.callGate = nil
        host.stopErrorCode = RetroErrorCode.other
        gate.open()
        await closing.value
        XCTAssertNil(model.retroPlay)
        XCTAssertEqual(model.toast?.text, TRetro.text(.retroStateCardAfterEnd))
    }

    func testTheWordsForAStateThatDidNotWork() {
        XCTAssertEqual(AppModel.retroStateProblem(.otherCore, saving: false), .retroStateOtherCore)
        XCTAssertEqual(AppModel.retroStateProblem(.otherGame, saving: false), .retroStateOtherGame)
        XCTAssertEqual(AppModel.retroStateProblem(.badState, saving: false), .retroStateBad)
        for outcome in [RetroStateOutcome.notNow, .fileError, .failed] {
            XCTAssertEqual(AppModel.retroStateProblem(outcome, saving: false), .retroStateLoadFailed)
            XCTAssertEqual(AppModel.retroStateProblem(outcome, saving: true), .retroStateSaveFailed)
        }
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = .current
        let date = calendar.date(from: DateComponents(year: 2026, month: 11, day: 8, hour: 20, minute: 4))!
        XCTAssertEqual(AppModel.retroStateTime(date), "2026-11-08 20:04")
    }

    func testTheSaveStateWordsInTurkish() throws {
        let turkish = try XCTUnwrap(try JSONSerialization.jsonObject(with: Data(contentsOf: T.sourceFolder.appendingPathComponent("tr.json"))) as? [String: String])
        XCTAssertEqual(turkish["retroMenuSaveState"], "Durumu kaydet")
        XCTAssertEqual(turkish["retroStateOverwriteTitle"], "%@. yuvanın üzerine yazılsın mı?")
    }
}
