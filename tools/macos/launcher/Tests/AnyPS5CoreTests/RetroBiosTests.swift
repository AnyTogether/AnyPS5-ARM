import AnyPS5Core
import XCTest

/// The files a player may choose as a BIOS, as on Windows and Linux (AnyPS5 Desktop's
/// test/core/retro_host/retro_bios_test.dart): the sizes SwanStation takes, and the ROM directory
/// LRPS2 looks for (`IsBIOS`, BiosTools.c). No real BIOS is here: these are only their frame.
final class RetroBiosTests: XCTestCase {
    private var root = URL(fileURLWithPath: "/")

    override func setUpWithError() throws {
        root = FileManager.default.temporaryDirectory.appendingPathComponent("AnyPS5-retro-bios-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
    }

    override func tearDown() { try? FileManager.default.removeItem(at: root) }

    private func file(_ name: String, _ data: Data) throws -> URL {
        let url = root.appendingPathComponent("chosen").appendingPathComponent(name)
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url)
        return url
    }

    private func ps2Image(version: Bool = true, first: UInt8 = 0) -> Data {
        var image = [UInt8](repeating: 0, count: 4 * 1024 * 1024)
        image[0] = first
        func entry(_ at: Int, _ name: String, _ size: Int) {
            for (index, byte) in name.utf8.enumerated() { image[at + index] = byte }
            for index in 0..<4 { image[at + 12 + index] = UInt8((size >> (8 * index)) & 0xFF) }
        }
        entry(0x2700, "RESET", 0x2700)
        entry(0x2710, "ROMDIR", 0x40)
        if version { entry(0x2720, "ROMVER", 16) }
        return Data(image)
    }

    private func names(_ folder: URL) throws -> Set<String> { Set(try FileManager.default.contentsOfDirectory(atPath: folder.path)) }

    private func assertRefused(_ bios: RetroBios, _ chosen: URL, line: UInt = #line) {
        XCTAssertThrowsError(try bios.add(chosen), line: line) { XCTAssertEqual($0 as? NotABios, NotABios(), line: line) }
    }

    func testAPs1BiosIsTakenByItsSizeWhateverItsNameAndIsThenTheOneAdded() throws {
        let bios = RetroBios(platform: .ps1, folder: root.appendingPathComponent("system"))
        XCTAssertNil(bios.added)
        try bios.add(try file("SCPH1001.BIN", Data(count: 512 * 1024)))
        XCTAssertEqual(bios.added, "SCPH1001.BIN")
        assertRefused(bios, try file("game.bin", Data(count: 512 * 1024 + 1)))
        XCTAssertEqual(try names(bios.folder), ["SCPH1001.BIN"])
    }

    func testAPs2BiosIsToldByItsRomDirectorySoItsOtherDumpsOfTheSameSizeAreRefused() throws {
        let bios = RetroBios(platform: .ps2, folder: root.appendingPathComponent("pcsx2/bios"))
        assertRefused(bios, try file("scph.DIFF", Data(count: 4 * 1024 * 1024)))
        assertRefused(bios, try file("scph.ROM1", ps2Image(version: false)))
        XCTAssertNil(bios.added)

        let chosen = try file("scph.ROM0", ps2Image())
        _ = try file("scph.nvm", Data([1, 2, 3]))
        _ = try file("other.nvm", Data([4]))
        try bios.add(chosen)
        XCTAssertEqual(bios.added, "scph.ROM0")
        XCTAssertEqual(try names(bios.folder), ["scph.ROM0", "scph.nvm"])

        try Data([9]).write(to: bios.folder.appendingPathComponent("scph.nvm"))
        try bios.add(chosen)
        XCTAssertEqual(try Data(contentsOf: bios.folder.appendingPathComponent("scph.nvm")), Data([9]), "the console's settings are kept")
    }

    func testADifferentBiosOfTheSameNameKeepsTheOneThereWhichMayBeTheOnlyCopy() throws {
        let bios = RetroBios(platform: .ps2, folder: root.appendingPathComponent("pcsx2/bios"))
        let first = ps2Image(), second = ps2Image(first: 1)
        try FileManager.default.createDirectory(at: bios.folder, withIntermediateDirectories: true)
        try first.write(to: bios.folder.appendingPathComponent("scph.ROM0"))
        let chosen = try file("scph.ROM0", second)
        _ = try file("scph.nvm", Data([1, 2, 3]))
        try bios.add(chosen)
        XCTAssertEqual(try Data(contentsOf: bios.folder.appendingPathComponent("scph.ROM0")), first)
        XCTAssertEqual(try Data(contentsOf: bios.folder.appendingPathComponent("scph (2).ROM0")), second)
        XCTAssertEqual(try Data(contentsOf: bios.folder.appendingPathComponent("scph (2).nvm")), Data([1, 2, 3]), "its companion follows")

        try bios.add(chosen)
        XCTAssertEqual(try names(bios.folder).count, 3, "the same BIOS again is not copied twice")
    }

    func testTheFileAlreadyInTheFolderCanBeChosenAgain() throws {
        let bios = RetroBios(platform: .ps1, folder: root.appendingPathComponent("chosen"))
        let chosen = try file("SCPH1001.BIN", Data(count: 512 * 1024))
        try bios.add(chosen)
        XCTAssertEqual(try Data(contentsOf: chosen).count, 512 * 1024)
        XCTAssertEqual(try names(bios.folder), ["SCPH1001.BIN"])
    }
}
