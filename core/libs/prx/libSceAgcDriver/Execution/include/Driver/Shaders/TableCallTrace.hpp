#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRIVER_SHADERS_TABLECALLTRACE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRIVER_SHADERS_TABLECALLTRACE_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace AgcDriver::DriverDetail {

// APS5_TRACE_TABLE_CALLS: one [table-call] line per call table a compute shader's s_swappc_b64 reads
// its target from, and one per distinct target found in it, printed before the target's code is read.

// A call table as ReadTableCallees (ShaderRegistry.cpp) found it.
struct TableCallTraceTable {
    std::uint64_t shader = 0;
    std::uint32_t programCounter = 0;
    const char* descriptorSource = "";  // "user-data", "pointer" or "constant-pointer"
    std::uint64_t descriptorAddress = 0;  // where the descriptor was read; 0 when it is in user data
    std::optional<std::uint32_t> nestedDescriptorOffset;
    std::uint64_t tableBase = 0;
    std::uint64_t tableBytes = 0;
    std::uint32_t recordStride = 0;
    std::uint32_t records = 0;
    std::uint32_t entryOffset = 0;
    std::uint32_t entryStride = 0;
    const char* tablePending = "";  // pending GPU writes over the table when it was read
    std::size_t entries = 0;
    std::size_t nonzeroEntries = 0;
    std::size_t targets = 0;
};

// One distinct nonzero entry value, the target the call is linked to.
struct TableCallTraceTarget {
    std::uint64_t shader = 0;
    std::uint32_t programCounter = 0;
    std::uint64_t tableBase = 0;
    std::uint64_t entryIndex = 0;   // of the first entry holding it, (offset - entryOffset) / entryStride
    std::uint64_t entryOffset = 0;  // its byte offset in the table
    std::size_t holders = 0;        // entries holding the same value
    std::uint64_t rawEntry = 0;
    std::uint64_t target = 0;
    bool readable = false;          // whether the target's first words were mapped and readable
    const char* targetPending = "";
    std::span<const std::uint32_t> firstWords;
};

std::string FormatTableCallTable(const TableCallTraceTable& table);
std::string FormatTableCallTarget(const TableCallTraceTarget& target);
bool TraceTableCalls();

}

#endif
