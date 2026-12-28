# Windows and Linux engine for AnyPS5 Desktop

AnyPS5 Desktop (AnyTogether/AnyPS5-Desktop) can run games with AnyPS5-ARM's engine instead of
upstream's. It looks for it on AnyPS5-ARM's releases, by name:

    AnyPS5-toolkit-windows-<commit>.zip
    AnyPS5-toolkit-linux-<commit>.tar.gz   (first choice on Linux)
    AnyPS5-toolkit-linux-<commit>.zip

and checks the archive against the release's signed `SHA256SUMS` ([SIGNED_UPDATES.md](SIGNED_UPDATES.md)).
Of the releases GitHub lists (newest first), the first one that carries an archive for the system
wins; inside a release, the newest upload (GitHub's `updated_at`) wins, so an older engine can stay
on a release for the launchers that already have it.

Each archive is a whole toolkit folder:

    relinker[.exe]
    libs/            every patched .prx; on Windows also libgcc_s_seh-1.dll, libstdc++-6.dll,
                     libwinpthread-1.dll, mimalloc.dll, mimalloc-redirect.dll; licenses/
    version.txt      arm-<commit>

`tools/package_arm_toolkit.py` writes it from a build folder. It lets upstream's release packaging
(`tools/package_release.py`, the one the Release workflow uses) collect and check the files, so a
missing library stops it.

Every AnyPS5-ARM release should carry both archives, built from the release's commit. The Mac
nightly script (`tools/macos/publish_nightly.sh`) cannot build them. The **Engine toolkits**
workflow (`.github/workflows/engine-toolkits.yml`) builds both when a `v*-arm` tag is pushed (or
by hand, `gh workflow run engine-toolkits.yml --ref <tag> -R AnyTogether/AnyPS5-ARM`), with the
same toolchains as below, runs the online, remote pad, AppContent, UserService and power control
tests, checks the Linux glibc floor and keeps the archives as the run's artifacts
(`gh run download <run> -R AnyTogether/AnyPS5-ARM`). A Windows machine with WSL, as below, does
the same by hand. Either way the archives are added to the release afterwards, then the whole
release is signed again on the release Mac.

Nightlies of main get them from the **Engine nightly** workflow
(`.github/workflows/engine-nightly.yml`). It runs once a day and builds only when `core/`,
`tools/macos/` or `mobile/` changed since the last nightly that has these archives (or since the
last release). It calls the Engine toolkits workflow with the nightly's tag, so
`relinker --version` names the nightly, and builds the macOS app and engine on a GitHub Mac (see
[SIGNED_UPDATES.md](SIGNED_UPDATES.md)). Then it publishes an unsigned pre-release,
`v<next>-arm-nightly.<YYYYMMDD>.<n>`, with `AnyPS5-toolkit-windows-<commit>.zip`,
`AnyPS5-toolkit-linux-<commit>.zip`, `AnyPS5-toolkit-linux-<commit>.tar.gz`, `AnyPS5-macOS.zip` and
`AnyPS5-toolkit-macos-<version>.zip`. The release Mac signs it (`tools/release/nightly_mac.sh`, or
`tools/release/sign_nightly.sh <tag>` by hand, see [SIGNED_UPDATES.md](SIGNED_UPDATES.md)). A run by hand
can force a build (`gh workflow run engine-nightly.yml -f force=true -R AnyTogether/AnyPS5-ARM`) or
build without publishing (`-f dry_run=true`).

The same workflow also builds an **upstream nightly**: upstream AnyPS5's main
(`boykopovar/AnyPS5`) as it is, for AnyPS5 Desktop users who want upstream's newest engine. It has
a schedule of its own and builds only when upstream's main moved since the last upstream nightly
(by hand: `gh workflow run engine-nightly.yml -f upstream=true -R AnyTogether/AnyPS5-ARM`, with
`force` and `dry_run` as above). The Engine toolkits workflow builds it with `repository`: the
same toolchains, the smoke tests upstream has of the set above (the log names the ones it lacks)
and upstream's own release packaging, named after upstream's `git describe`. The pre-release,
`upstream-nightly.<YYYYMMDD>.<9-digit upstream commit>`, carries `relinker-<describe>.exe`,
`prx-windows-<describe>.zip`, `relinker-<describe>` and `prx-linux-<describe>.tar.gz`. Its tag
names a commit of its own with no parents, so `git describe` on main never finds it, and it is no
version the launchers read: neither launcher offers it as an update, and the Mac's engine picker
does not list it. AnyPS5 Desktop offers it in its engine settings on the Nightly update channel,
once it is signed (`tools/release/sign_nightly.sh <tag>`, or `nightly_mac.sh`, which signs the
newest upstream nightly of the last 7 days).

A release tag still builds its own archives. They cannot be taken from a nightly of the same
commit: the relinker carries `git describe` (`relinker --version`), which is the nightly's tag
there and the release's tag here.

## Windows (WinLibs GCC 15.2, the Release workflow's toolchain)

WinLibs `15.2.0posix-14.0.0-ucrt-r7` unpacked so that `C:\dev\winlibs\mingw64\bin\g++.exe`
exists, Git for Windows, Python 3 and CMake/Ninja (WinLibs has both). In PowerShell:

```powershell
$env:PATH = "C:\dev\winlibs\mingw64\bin;" + $env:PATH
git clone --recurse-submodules https://github.com/AnyTogether/AnyPS5-ARM.git C:\dev\AnyPS5-ARM
Set-Location C:\dev\AnyPS5-ARM
git checkout <release commit>; git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build build --target relinker libs
python tools\package_arm_toolkit.py --platform windows --build build --output C:\dev\dist
```

`ctest --test-dir build -R "online|remote_pad|guest_net_ctl"` checks the online bridge and the
phone pad's Winsock code (build those test targets first, or `cmake --build build` for all).

## Linux (WSL Ubuntu 22.04, GCC 12)

Built on Ubuntu 22.04 so the engine asks for glibc 2.35 at most (AnyPS5 Desktop warns when a
Linux engine needs a newer glibc than the system has) and for no newer libstdc++ than 22.04's
(GCC 12's). Ubuntu 22.04's own `g++-12` builds the tree.

```sh
sudo apt-get install -y g++-12 cmake ninja-build pkg-config python3 git zip \
    libpipewire-0.3-dev libdecor-0-dev libvulkan-dev libx11-dev libxext-dev libxrandr-dev \
    libwayland-dev libxkbcommon-dev libegl-dev libpulse-dev libasound2-dev libudev-dev
git clone --recurse-submodules https://github.com/AnyTogether/AnyPS5-ARM.git ~/AnyPS5-ARM && cd ~/AnyPS5-ARM
git checkout <release commit> && git submodule update --init --recursive
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DCMAKE_C_COMPILER=gcc-12 -DCMAKE_CXX_COMPILER=g++-12
cmake --build build --target relinker libs
python3 tools/package_arm_toolkit.py --platform linux --build build --output ~/dist
```

Check the glibc floor of the result before publishing it (CI's `Engine (Linux build, Ubuntu 22.04,
GCC 12)` job runs the same check on every pull request that touches the engine):

```sh
objdump -T build/core/libs/libs/*.prx build/core/relinker/relinker | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1
objdump -T build/core/libs/libs/*.prx | grep -o 'GLIBCXX_[0-9.]*' | sort -uV | tail -1
```

## Headless check

With AnyPS5 Desktop's command line (`dart run tool/anyps5_tool.dart`, from its repository), the
new toolkit must install a game without starting it:

```sh
ANYPS5_TOOLKIT=<unpacked toolkit folder> dart run tool/anyps5_tool.dart install <game folder> <games folder>
```

## Publishing

1. Download every file of the release into one folder (`gh release download <tag> -R AnyTogether/AnyPS5-ARM`),
   drop the old `SHA256SUMS` and `SHA256SUMS.sig`, add the new archives.
2. `tools/release/sign.sh <every file>` (the release key is on the release Mac), then
   `tools/release/verify.sh <folder>`.
3. `gh release upload <tag> <archives> -R AnyTogether/AnyPS5-ARM`, compare the sizes GitHub lists
   with the local ones, then `gh release upload <tag> SHA256SUMS SHA256SUMS.sig --clobber`.

Keep an engine archive that launchers already downloaded on the release: its sum stays in the
signed list, and the newer upload beside it is the one new checks offer.
