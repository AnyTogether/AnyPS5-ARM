# libSceAgcDriver

## change [Frame capture]

- [Frame capture](../../../core/libs/prx/libSceAgcDriver/Execution/src/FrameRecorder.cpp) (libSceAgcDriver) Section views, aliases of one direct memory block and file views replay as separate private memory, so a store through one alias is not seen through another. CPU stores during the frames are recorded only in private memory on Windows (at the alias written) and in registered ranges and private anonymous memory on Linux and macOS (at every alias of direct memory mapped more than once). Pages outside the write watch are compared with their last recorded bytes at each memory delta, so GPU writes there are recorded too and replay over the replay's own. Title image pages are recorded only when changed and holding a shader header or its arrays. Linux and macOS omit untrapped no-access pages (Windows records them unreadable) and record file mapping pages past the file's end as unreadable. A capture starts only at a frame boundary where the driver idles within 10 s (up to 600 tries).

## add Functional

- [Frame replay tests](../../../core/libs/prx/libSceAgcDriver/tests/FrameReplay.cpp) (libSceAgcDriver) `multisample_depth` and `multisample_depth_faults` fail on macOS (MoltenVK) before any capture: the 4-sample depth draw and its DB depth copies cover 0 texels. They are listed in `.github/anytogether-ci/ctest-known-failures.txt` for macOS.
