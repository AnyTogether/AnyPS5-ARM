import XCTest
@testable import AnyPS5Core

final class GamePatchesTests: XCTestCase {
    private let segmentOffset = 0x1000

    private func executable(_ body: [UInt8], at vmaddr: UInt64, name: String = "__ELF0") -> Data {
        func le<T: FixedWidthInteger>(_ value: T) -> [UInt8] { withUnsafeBytes(of: value.littleEndian, Array.init) }
        var segname = Array(name.utf8)
        segname += [UInt8](repeating: 0, count: 16 - segname.count)
        var command = le(UInt32(0x19)) + le(UInt32(72)) + segname
        command += le(vmaddr) + le(UInt64(body.count)) + le(UInt64(segmentOffset)) + le(UInt64(body.count))
        command += le(Int32(5)) + le(Int32(5)) + le(UInt32(0)) + le(UInt32(0))
        var image = le(UInt32(0xFEED_FACF)) + le(Int32(0x0100_0007)) + le(Int32(3)) + le(UInt32(2))
        image += le(UInt32(1)) + le(UInt32(command.count)) + le(UInt32(0)) + le(UInt32(0)) + command
        image += [UInt8](repeating: 0, count: segmentOffset - image.count)
        return Data(image + body)
    }

    private func folder() throws -> URL {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        addTeardownBlock { try? FileManager.default.removeItem(at: url) }
        return url
    }

    private func patches(_ json: String, in directory: URL) throws -> GamePatches {
        try Data(json.utf8).write(to: directory.appendingPathComponent("TEST00001.json"))
        return try XCTUnwrap(GamePatches.load(titleID: "TEST00001", from: directory))
    }

    private let body: [UInt8] = [UInt8](repeating: 0, count: 12) + [0x0F, 0x84, 0, 0]

    func testImageBaseMovesAddressesToWhereTheImageIs() throws {
        let directory = try folder()
        let title = try patches(#"{"imageBase": "0x400000", "patches": [{"name": "jump", "edits": [{"address": "0x40000c", "original": "0f84", "replacement": "90e9"}]}]}"#, in: directory)
        for base: UInt64 in [0x400000, 0x1_4001_0000] {
            let eboot = directory.appendingPathComponent("eboot-\(base)")
            try executable(body, at: base).write(to: eboot)
            XCTAssertEqual(try title.apply(to: eboot).map(\.1), ["applied"])
            XCTAssertEqual([UInt8](try Data(contentsOf: eboot))[(segmentOffset + 12)..<(segmentOffset + 14)], [0x90, 0xE9])
        }
    }

    func testAddressesWithoutImageBaseAreUsedAsTheyAre() throws {
        let directory = try folder()
        let title = try patches(#"{"patches": [{"name": "jump", "edits": [{"address": "0x14001000c", "original": "0f84", "replacement": "90e9"}]}]}"#, in: directory)
        let eboot = directory.appendingPathComponent("eboot")
        try executable(body, at: 0x1_4001_0000).write(to: eboot)
        XCTAssertEqual(try title.apply(to: eboot).map(\.1), ["applied"])
        try executable(body, at: 0x400000).write(to: eboot)
        XCTAssertThrowsError(try title.apply(to: eboot))
    }

    func testImageBaseNeedsAnElf0Segment() throws {
        let directory = try folder()
        let title = try patches(#"{"imageBase": "0x400000", "patches": [{"name": "jump", "edits": [{"address": "0x40000c", "original": "0f84", "replacement": "90e9"}]}]}"#, in: directory)
        let eboot = directory.appendingPathComponent("eboot")
        try executable(body, at: 0x400000, name: "__TEXT").write(to: eboot)
        XCTAssertThrowsError(try title.apply(to: eboot))
    }

    func testResolutionFieldsFollowTheImageBase() throws {
        let directory = try folder()
        let title = try patches(#"{"imageBase": "0x400000", "resolution": {"default": "1920x1080", "choices": ["1920x1080"], "fields": [{"value": "width", "address": "0x400000", "instruction": "ba000f0000", "offset": 1}, {"value": "height", "address": "0x400008", "instruction": "ba70080000", "offset": 1}]}}"#, in: directory)
        let eboot = directory.appendingPathComponent("eboot")
        try executable([0xBA, 0, 0x0F, 0, 0, 0, 0, 0, 0xBA, 0x70, 0x08, 0, 0, 0, 0, 0], at: 0x1_4001_0000).write(to: eboot)
        let offsets = try XCTUnwrap(title.resolutionOffsets(in: eboot))
        XCTAssertEqual(offsets.width, segmentOffset + 1)
        XCTAssertEqual(offsets.height, segmentOffset + 9)
    }
}
