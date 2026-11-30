#include "prx/libSceAgcDriver/Execution/include/Driver/Draw/DrawProgramTrace.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void EmptyTrace() {
    const auto trace = AgcDriver::DriverDetail::FormatDrawProgramTrace(12, 3, {});
    Check(trace == "[draw-programs] submission=12 queue=0x3 count=0", "empty draw trace changed shape");
}

void ProgramAddresses() {
    using namespace AgcDriver::DriverDetail;
    using ShaderRecompiler::ProgramRole;
    using ShaderRecompiler::ShaderStage;
    const DrawProgramTraceEntry entries[]{
        {ShaderStage::Vertex, ProgramRole::Main, 0x100000, 0x100040},
        {ShaderStage::Fragment, ProgramRole::Fragment, 0x200000, 0x200020},
    };
    const auto trace = FormatDrawProgramTrace(42, 0x9, entries);
    Check(trace == "[draw-programs] submission=42 queue=0x9 count=2 vertex/main=0x100000(entry=0x100040) fragment/fragment=0x200000(entry=0x200020)",
        "draw trace omitted the selected shader code or entry address");
}

void SkippedTrace() {
    using namespace AgcDriver::DriverDetail;
    using ShaderRecompiler::ProgramRole;
    using ShaderRecompiler::ShaderStage;
    const DrawProgramTraceEntry entries[]{
        {ShaderStage::Mesh, ProgramRole::Main, 0x80087e0000, 0x80087e0100},
        {ShaderStage::Fragment, ProgramRole::Fragment, 0x80091e0000, 0x80091e0000},
    };
    Check(FormatSkippedDrawProgramTrace(7, 0x20, GeometryDrawSkip::Indirect, entries) == "[draw-programs] SKIPPED reason=indirect submission=7 queue=0x20 count=2 mesh/main=0x80087e0000(entry=0x80087e0100) fragment/fragment=0x80091e0000(entry=0x80091e0000)",
        "a skipped draw's trace lost its mark, its reason or its program addresses");
    Check(FormatSkippedDrawProgramTrace(1, 0, GeometryDrawSkip::NoMeshEmulation, {}) == "[draw-programs] SKIPPED reason=no-mesh-emulation submission=1 queue=0x0 count=0", "a skipped draw without programs changed shape");
    Check(FormatSkippedDrawProgramTrace(1, 0, GeometryDrawSkip::WorkgroupMemory, {}).find(" reason=workgroup-memory ") != std::string::npos, "the workgroup memory reason lost its name");
    Check(std::string(GeometryDrawSkipDescription(GeometryDrawSkip::Indirect)) == "indirect geometry-path draws", "the one-time skip notice changed its wording");
}

void SkippedCounts() {
    using namespace AgcDriver::DriverDetail;
    using Clock = std::chrono::steady_clock;
    Check(FormatSkippedGeometryDrawCounts({}) == "[draw-programs] skipped geometry-path draws this run: no-mesh-emulation=0 indirect=0 workgroup-memory=0 total=0", "the skipped draw counts changed shape");
    SkippedGeometryDrawCounter counter;
    const auto start = Clock::time_point{} + std::chrono::hours(1);
    Check(counter.Count(GeometryDrawSkip::Indirect, start, false).empty(), "a count without tracing printed its counts");
    Check(counter.Count(GeometryDrawSkip::Indirect, start, true) == "[draw-programs] skipped geometry-path draws this run: no-mesh-emulation=0 indirect=2 workgroup-memory=0 total=2", "the first traced count did not report the run's counts");
    Check(counter.Count(GeometryDrawSkip::WorkgroupMemory, start + std::chrono::seconds(9), true).empty(), "counts were reported again within ten seconds");
    Check(counter.Count(GeometryDrawSkip::Indirect, start + std::chrono::seconds(10), true) == "[draw-programs] skipped geometry-path draws this run: no-mesh-emulation=0 indirect=3 workgroup-memory=1 total=4", "counts ten seconds later were not reported, or lost a reason's count");
    Check(counter.Count(GeometryDrawSkip::NoMeshEmulation, start + std::chrono::seconds(15), true).empty(), "the ten seconds did not restart at the last report");
    const auto totals = counter.Totals();
    Check(totals[0] == 1 && totals[1] == 3 && totals[2] == 1, "the run's totals per reason are wrong");
}

}

int main() {
    try {
        EmptyTrace();
        ProgramAddresses();
        SkippedTrace();
        SkippedCounts();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
