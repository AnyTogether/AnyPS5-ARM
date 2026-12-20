# libc

## add Functional

- [RunOnLargeStack](../../../core/libs/prx/libc/include/HostThread.hpp) (libc) runs its work inline on the calling thread on Windows, so very large SPIR-V modules are built there without the requested stack. On a winpthreads thread created with that stack, an exception thrown inside the work was not caught by `RunLargeStackWork` (the libc unwinder's phase 1 found no handler), so `host_thread_mxcsr` leaves `TestRunOnLargeStack` out on Windows.
