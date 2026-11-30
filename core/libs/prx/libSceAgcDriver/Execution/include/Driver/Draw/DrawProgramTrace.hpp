#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRIVER_DRAW_DRAWPROGRAMTRACE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_DRIVER_DRAW_DRAWPROGRAMTRACE_HPP

#include "Recompiler.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace AgcDriver::DriverDetail {

struct DrawProgramTraceEntry {
    ShaderRecompiler::ShaderStage stage;
    ShaderRecompiler::ProgramRole role;
    std::uint64_t codeAddress;
    std::uint64_t entryAddress;
};

std::string FormatDrawProgramTrace(std::uint64_t submission, std::uint32_t queue, std::span<const DrawProgramTraceEntry> programs);

// Why a device without mesh shaders skips a geometry-path (mesh) draw.
enum class GeometryDrawSkip : std::uint8_t {
    NoMeshEmulation,  // mesh programs cannot run as compute on this device
    Indirect,         // an indirect draw, with APS5_NO_INDIRECT_MESH_EMULATION set
    WorkgroupMemory,  // the mesh program's workgroup memory exceeds the compute limit
};
inline constexpr std::size_t GeometryDrawSkipReasons = 3;

// The short reason name of the skipped-draw trace and counts ("no-mesh-emulation", "indirect", "workgroup-memory").
const char* GeometryDrawSkipName(GeometryDrawSkip reason);
// The phrase of the one-time "[gpu] the device has no mesh shaders; ... are skipped" notice.
const char* GeometryDrawSkipDescription(GeometryDrawSkip reason);

// The [draw-programs] line of a skipped draw: "[draw-programs] SKIPPED reason=<name> submission=..."
// followed by the same fields as FormatDrawProgramTrace.
std::string FormatSkippedDrawProgramTrace(std::uint64_t submission, std::uint32_t queue, GeometryDrawSkip reason, std::span<const DrawProgramTraceEntry> programs);
std::string FormatSkippedGeometryDrawCounts(const std::array<std::uint64_t, GeometryDrawSkipReasons>& counts);

// Skipped geometry-path draws per reason over the run.
class SkippedGeometryDrawCounter {
public:
    // Counts one draw. Returns the counts line when `report` is set and the last one was printed at
    // least `interval` before `now` (the first count reports at once), else an empty string.
    std::string Count(GeometryDrawSkip reason, std::chrono::steady_clock::time_point now, bool report, std::chrono::steady_clock::duration interval = std::chrono::seconds(10));
    std::array<std::uint64_t, GeometryDrawSkipReasons> Totals() const;

private:
    std::array<std::atomic<std::uint64_t>, GeometryDrawSkipReasons> counts{};
    std::atomic<std::int64_t> lastReport{0};
    std::atomic<bool> reported{false};
};

// Counts a skipped draw for the run. With `trace` (APS5_TRACE_DRAW_PROGRAMS) it prints the counts
// to stderr every 10 s while draws are skipped and once more at exit.
void CountSkippedGeometryDraw(GeometryDrawSkip reason, bool trace);

}

#endif
