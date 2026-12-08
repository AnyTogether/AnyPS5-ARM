# libSceAgcDriver

## change [Buffer destruction on MoltenVK]

- [Buffer destruction on MoltenVK](../../../core/libs/prx/libSceAgcDriver/Graphics/src/DeferredDestruction.cpp) (libSceAgcDriver): on MoltenVK, buffers and device memory released through the graphics context are destroyed only while no submission is in flight. MoltenVK makes every live `SHADER_DEVICE_ADDRESS` buffer resident, unretained, in each command buffer that uses device addresses, and passes Metal a nil buffer once its memory is freed ([KhronosGroup/MoltenVK#2876](https://github.com/KhronosGroup/MoltenVK/issues/2876)). A recorder or command batch submission destroys them when every tracked queue's last fence has signaled and no submission is running; a fenceless or failed submission, a destroyed fence or a second device counts as busy. Otherwise it waits for an idle queue once 4,096 objects wait or the oldest has waited 1 s. `APS5_NO_DEFERRED_DESTRUCTION=1` turns this off; remove it once MoltenVK fixes #2876.
