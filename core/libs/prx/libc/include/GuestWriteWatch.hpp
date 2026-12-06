#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GUESTWRITEWATCH_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GUESTWRITEWATCH_HPP

#include <cstddef>
#include <cstdint>

namespace GuestWriteWatch {

extern "C" {

bool GuestWriteWatchAvailable_nid_postfix();
const char* GuestWriteWatchUnavailableReason_nid_postfix();
void GuestWriteWatchRegister_nid_postfix(const void* pointer, std::size_t bytes);
bool GuestWriteWatchUnregister_nid_postfix(const void* pointer, std::size_t bytes);
bool GuestWriteWatchAlias_nid_postfix(const void* first, const void* second, std::size_t bytes);
bool GuestWriteWatchCovers_nid_postfix(std::uintptr_t address, std::size_t bytes);
bool GuestWriteWatchOverlaps_nid_postfix(std::uintptr_t address, std::size_t bytes);
bool GuestWriteWatchHandleFault_nid_postfix(std::uintptr_t address);
// macOS: a SIGSEGV or SIGBUS (its siginfo_t and ucontext_t) the watch's own handler would take, taken.
bool GuestWriteWatchClaimFault_nid_postfix(void* info, void* context);
// macOS x86-64: copies bytes with a fault-recovering rep movsb that the watch's own SIGSEGV/SIGBUS
// handler resumes past (as libc's GuestFaultCopy does on Linux): 1 copied, 0 a fault stopped it, -1
// unavailable (no watch handler, or APS5_GUEST_COPY_SYSCALL set), so the caller asks the kernel.
int GuestWriteWatchFaultCopy_nid_no_patch(void* destination, const void* source, std::size_t bytes);
bool GuestWriteWatchCollect_nid_postfix(std::uintptr_t address, std::size_t bytes, void (*written)(void* context, std::uintptr_t begin, std::uintptr_t end), void* context);
void GuestWriteWatchBeginHostWrite_nid_postfix(const void* pointer, std::size_t bytes);
bool GuestWriteWatchTryBeginHostWrite_nid_postfix(const void* pointer, std::size_t bytes);
void GuestWriteWatchEndHostWrite_nid_postfix(const void* pointer, std::size_t bytes);
// macOS: lifts the watch's protection for a host import without recording a write, then re-arms the clean pages.
void GuestWriteWatchOpenImport_nid_postfix(const void* pointer, std::size_t bytes);
void GuestWriteWatchCloseImport_nid_postfix(const void* pointer, std::size_t bytes);
// macOS: the host is about to store into the range without a guest store (see Watch::HostWrites).
void GuestWriteWatchHostWrites_nid_postfix(const void* pointer, std::size_t bytes);
// macOS: the watch owns SIGSEGV and SIGBUS; a guest disposition for them is chained behind it (true) instead
// of replacing its handler.
bool GuestWriteWatchChainSignal_nid_postfix(int signal, void (*handler)(int));
void GuestWriteWatchBeginOwnStore_nid_postfix(std::uintptr_t address, std::size_t bytes);
void GuestWriteWatchEndOwnStore_nid_postfix(std::uintptr_t address, std::size_t bytes);
void GuestWriteWatchProtectionChanged_nid_postfix(const void* pointer, std::size_t bytes, int protection);
int GuestWriteWatchProtect_nid_postfix(void* pointer, std::size_t bytes, int protection);
int GuestWriteWatchProtection_nid_postfix(std::uintptr_t address, std::uintptr_t limit, std::uintptr_t* runEnd);
bool GuestWriteWatchCollectArmed_nid_postfix(std::uintptr_t address, std::size_t bytes, void (*written)(void* context, std::uintptr_t begin, std::uintptr_t end), void* context);
bool GuestWriteWatchCollectFresh_nid_postfix(std::uintptr_t address, std::size_t bytes, void (*written)(void* context, std::uintptr_t begin, std::uintptr_t end), void* context);
bool GuestWriteWatchSetReadTrapResolver_nid_postfix(void (*resolve)(std::uintptr_t begin, std::uintptr_t end));
void GuestWriteWatchSetReadTrapBypass_nid_postfix(bool (*bypass)());
bool GuestWriteWatchTrapReads_nid_postfix(std::uintptr_t address, std::size_t bytes);
void GuestWriteWatchReadTraps_nid_postfix(std::uintptr_t address, std::size_t bytes, void (*trapped)(void* context, std::uintptr_t begin, std::uintptr_t end), void* context);
void GuestWriteWatchReleaseReads_nid_postfix(std::uintptr_t address, std::size_t bytes);
std::uint64_t GuestWriteWatchReadTrapGeneration_nid_postfix();
bool GuestWriteWatchAwaitsReadTrap_nid_postfix(std::uint64_t thread);
bool GuestWriteWatchBeginUntrappedAccess_nid_postfix(const void* pointer, std::size_t bytes);
void GuestWriteWatchEndUntrappedAccess_nid_postfix(const void* pointer, std::size_t bytes);

}

}

#endif
