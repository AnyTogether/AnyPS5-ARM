import Foundation

/// A file chosen as a console's BIOS that its emulator would not take.
public struct NotABios: Error, Equatable {
    public init() {}
}

/// The player's own PS1 or PS2 BIOS, in the `folder` its emulator looks in by itself, as on Windows
/// and Linux (AnyPS5 Desktop's lib/core/retro_host/retro_bios.dart). The launcher only copies the
/// file the player chose there. Nothing of Sony's is shipped or downloaded.
public struct RetroBios: Sendable {
    public let platform: RetroPlatform
    public let folder: URL

    public init(platform: RetroPlatform, folder: URL) {
        self.platform = platform
        self.folder = folder
    }

    private static let mib = 1024 * 1024
    /// The sizes SwanStation takes a BIOS at (`BIOS_SIZE` and the PS2's and PS3's of its bios.h).
    private static let ps1Sizes: Set<Int> = [512 * 1024, 4 * mib, 0x3E66F0]
    private static let part = "part"
    /// What LRPS2 keeps of the console beside its BIOS, under the same name.
    private static let ps2Companions: Set<String> = ["nvm", "mec"]

    private func rightSize(_ size: Int) -> Bool {
        switch platform {
        case .ps1: return Self.ps1Sizes.contains(size)
        case .ps2: return size >= 4 * Self.mib && size <= 8 * Self.mib
        case .ps3: return false
        }
    }

    /// The name of a BIOS there, by its size alone, so also one put there by hand; nil without one.
    public var added: String? {
        let entries = (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? []
        return entries.filter { $0.pathExtension != Self.part && Self.fileSize($0).map(rightSize) == true }
            .map(\.lastPathComponent).sorted().first
    }

    /// Copies the BIOS the player chose at `chosen` into `folder`, a PS2's with its .nvm and .mec
    /// files where they sit beside it and none is there yet. A different file of the same name
    /// there, which may be the player's only copy, is kept: the chosen one gets a free name such as
    /// `scph1001 (2).bin`, and its companions that name too. Throws `NotABios` for another file, and
    /// the file system's error when it cannot be copied; what was there before is then left as it was.
    public func add(_ chosen: URL) throws {
        guard let size = Self.fileSize(chosen), rightSize(size) else { throw NotABios() }
        let bytes = try Data(contentsOf: chosen)
        if platform == .ps2, !Self.isPs2Bios([UInt8](bytes)) { throw NotABios() }
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let to = free(for: chosen, bytes)
        try copy(chosen, to)
        guard platform == .ps2 else { return }
        let name = chosen.deletingPathExtension().lastPathComponent.lowercased()
        let stem = to.deletingPathExtension().lastPathComponent
        // macOS may keep the launcher from listing the folder the file was chosen in: then the BIOS
        // goes alone, and LRPS2 makes its companions.
        let beside = (try? FileManager.default.contentsOfDirectory(at: chosen.deletingLastPathComponent(), includingPropertiesForKeys: nil)) ?? []
        for entry in beside where entry.deletingPathExtension().lastPathComponent.lowercased() == name
            && Self.ps2Companions.contains(entry.pathExtension.lowercased()) && Self.fileSize(entry) != nil {
            try copy(entry, folder.appendingPathComponent("\(stem).\(entry.pathExtension)"))
        }
    }

    /// Where in `folder` the BIOS `chosen`, whose content is `bytes`, goes: under its own name unless
    /// a different file has it, the same BIOS included where it is already there.
    private func free(for chosen: URL, _ bytes: Data) -> URL {
        let stem = chosen.deletingPathExtension().lastPathComponent
        let end = chosen.pathExtension.isEmpty ? "" : "." + chosen.pathExtension
        var number = 1
        while true {
            let to = folder.appendingPathComponent(number == 1 ? stem + end : "\(stem) (\(number))\(end)")
            if !FileManager.default.fileExists(atPath: to.path) { return to }
            if Self.fileSize(to) == bytes.count, (try? Data(contentsOf: to)) == bytes { return to }
            number += 1
        }
    }

    /// Copies `from` to `to` whole or not at all; a file already there is kept.
    private func copy(_ from: URL, _ to: URL) throws {
        let manager = FileManager.default
        if manager.fileExists(atPath: to.path) { return }
        let part = to.appendingPathExtension(Self.part)
        try? manager.removeItem(at: part)
        defer { try? manager.removeItem(at: part) }
        try manager.copyItem(at: from.resolvingSymlinksInPath(), to: part)
        try manager.moveItem(at: part, to: to)
    }

    /// The size of the file at `url`, a link's of the file it names; nil for anything else.
    private static func fileSize(_ url: URL) -> Int? {
        guard let attributes = try? FileManager.default.attributesOfItem(atPath: url.resolvingSymlinksInPath().path),
              attributes[.type] as? FileAttributeType == .typeRegular else { return nil }
        return (attributes[.size] as? NSNumber)?.intValue
    }

    /// Whether `image` is a PS2 BIOS as LRPS2 tells one (`IsBIOS` in its BiosTools.c): its ROM
    /// directory starts with `RESET`, on a 16-byte boundary, and lists a `ROMVER` whose 14 bytes are
    /// in the file. Entries are 16 bytes: a name of ten, two of extra information, the file's size.
    static func isPs2Bios(_ image: [UInt8]) -> Bool {
        func name(_ at: Int) -> String { String(decoding: image[at..<(at + 10)].prefix { $0 != 0 }, as: UTF8.self) }
        for start in stride(from: 0, through: image.count - 16, by: 16) where image[start] == 0x52 && name(start) == "RESET" {
            var offset = 0
            for at in stride(from: start, through: image.count - 16, by: 16) {
                if image[at] == 0 { return false }
                if name(at) == "ROMVER" { return offset + 14 <= image.count }
                let size = (0..<4).reduce(0) { $0 | Int(image[at + 12 + $1]) << (8 * $1) }
                offset += (size + 15) & ~15
            }
            return false
        }
        return false
    }
}
