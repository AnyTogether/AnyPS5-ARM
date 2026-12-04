# libSceAgcDriver

## add Functional

- [Host imports over label read traps](../../../core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp) (libSceAgcDriver, macOS): no host import is made over a page a read trap covers or one being resolved, so an access that needs one copies until the trap is gone; the refused import has the traps resolved in the background. The import is not resolved first because it runs under the write tracker lock and the imports mutex the store takes; resolving it there re-entered the driver and deadlocked on those locks. While an import is made, no read trap is set over its range, so those images are stored at the label instead.

# libc

## add Functional

- On macOS the [write watch](../../../core/libs/prx/libc/src/GuestWriteWatch.cpp) refuses an untrapped access (`GuestWriteWatchBeginUntrappedAccess`) over a range a read trap covers or one being resolved, and sets no read trap over a granted range until `GuestWriteWatchEndUntrappedAccess`. A refusal does not wait: it queues traps over the range on the resolver thread, at most 16 at a time, so a later access is granted once they are resolved. A host write over a granted range does not run the resolver.
