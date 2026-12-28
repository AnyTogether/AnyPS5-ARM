import Foundation

/// The texts of the emulator games (Settings › Library › Emulator games, Settings › Emulators and
/// the home screen's console folders), from the language files (l10n); the same keys and wording
/// as AnyPS5 Desktop, kept apart from `T` like `TPrep`.
enum TRetro {
    static func text(_ key: Key) -> String { T.string(key.rawValue) }

    static func format(_ key: Key, _ arguments: CVarArg...) -> String {
        String(format: text(key), arguments: arguments)
    }

    enum Key: String, CaseIterable {
        case retroLibrary, retroLibraryDetail
        case retroEmulators, retroSelectExecutable, retroChooseExecutable, retroEmulatorPickerFailed, retroShowFolders
        case retroGames, retroChooseEmulator, retroEmulatorNeeded
        case retroDiscMoved, retroEmulatorStartFailed, retroEmulatorExited
        // Settings › Emulators and each console's page (EmulatorPages.swift).
        case emulatorNotSetUp, emulatorNeedsBios, emulatorReady, emulatorPlaysIn, emulatorBios
        case emulatorBiosMissing, emulatorBiosAdded, emulatorBiosReady, emulatorBiosWrong, emulatorBiosFailed
        case emulatorPlayGamesIn, emulatorThisWindow, emulatorUseInstead
        // The PS1 emulator host (RetroHostDownload.swift), Settings › Emulators › PS1.
        case retroHostUnchecked, retroHostUncheckedDetail, retroHostDownload, retroHostDownloadDetail, retroHostInstalled
        case retroHostInstalledDetail, retroHostBrokenDetail, retroHostDownloading, retroHostProgress, retroHostLooking
        case retroHostChecking, retroHostNotYet, retroHostDownloadFailed, retroHostReady, retroHostUpToDate
        case retroHostDownloadCloseGame, retroHostRemove, retroHostRemoveDetail, retroHostRemoved, retroHostRemoveFailed
        // A PS1 game in the emulator host (RetroHostPlay.swift): its screens and menu.
        case retroHostUpdating, retroHostCheckFailed, retroHostControlsDetail, retroHostLoading
        case retroHostStopped, retroHostBack, retroHostBiosDetail, retroHostDiscDetail
        case retroHostCoreDetail, retroHostStalledDetail, retroHostDidNotStartDetail, retroHostFrameTooLargeDetail
        case retroHostExitedDetail, retroHostHungDetail, retroHostOtherDetail, retroHostOutdatedDetail
        case retroHostNotStartedDetail, retroHostCardUnreadable, retroHostNoCapture, retroMenuVolume
        case retroMenuMute, retroMenuDiscInsertedDetail, retroMenuDiscChangingDetail, retroMenuDiscFailedDetail
        case retroMenuOptionPendingDetail, retroMenuOptionRestartDetail, retroMenuOptionRestartOnlyDetail, retroMenuAudio
        case retroMenuAudioDetail, retroMenuController, retroMenuControllerDetail, retroMenuConsole
        case retroMenuConsoleDetail, retroMenuAdvanced, retroMenuAdvancedDetail
        // PS2 games in the emulator host, where it has LRPS2 beside it.
        case retroHostPs2BiosDetail, retroHostNoPs2Detail, retroHostPs2CheckFailed
        // The PS2 emulator as a download of its own beside the host (RetroHostCoreDownload.swift).
        case retroHostPs2Download, retroHostPs2DownloadDetail, retroHostPs2Installed, retroHostPs2UpToDate
        case retroHostPs2Downloading, retroHostPs2NotYet, retroHostPs2DownloadFailed, retroHostPs2Ready
        case retroHostPs2Remove, retroHostPs2RemoveDetail, retroHostPs2Removed, retroHostPs2Dropped
        case retroHostPs2RemoveFailed, retroHostPs2CloseGame
        // Save states in the game's menu, where the host lists `saveStates` (RetroHostPlay.swift).
        case retroMenuSaveState, retroMenuSaveStateDetail, retroMenuLoadState, retroMenuLoadStateDetail
        case retroMenuLoadStatePs1Detail, retroMenuNoStatesDetail, retroStateSlot, retroStateEmpty
        case retroStateSaving, retroStateLoading, retroStateCardAfterEnd, retroStateOverwriteTitle
        case retroStateOverwrite, retroStateOverwriteDetail, retroStateSaved, retroStateLoaded
        case retroStateOtherCore, retroStateOtherGame, retroStateBad, retroStateLoadFailed, retroStateSaveFailed
        // The PS menu's Graphics page: the internal resolution and the curated graphics settings.
        case retroResolution, retroResolutionDetail, retroResolutionNative, retroResolutionScale, retroResolutionAuto, retroResolutionRefusedDetail
        case retroMenuGraphics, retroMenuGraphicsDetail, retroGraphicsValueOff, retroGraphicsValueOn, retroGraphicsValueSmooth
        case retroGraphicsValueExtraSmooth, retroSmoothTextures, retroSmoothTexturesDetail, retroFixWobbly3d, retroFixWobbly3dDetail
        case retroWidescreen, retroWidescreenPs1Detail, retroWidescreenPs2Detail, retroSharperTextures, retroSharperTexturesDetail
    }
}
