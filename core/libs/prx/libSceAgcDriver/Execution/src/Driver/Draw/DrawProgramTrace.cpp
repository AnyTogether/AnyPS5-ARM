#include "prx/libSceAgcDriver/Execution/include/Driver/Draw/DrawProgramTrace.hpp"
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string_view>

namespace AgcDriver::DriverDetail {
namespace {

const char* StageName(ShaderRecompiler::ShaderStage stage) {
    using ShaderRecompiler::ShaderStage;
    switch (stage) {
    case ShaderStage::Compute: return "compute";
    case ShaderStage::Vertex: return "vertex";
    case ShaderStage::TessellationControl: return "tess-control";
    case ShaderStage::TessellationEvaluation: return "tess-evaluation";
    case ShaderStage::Geometry: return "geometry";
    case ShaderStage::Fragment: return "fragment";
    case ShaderStage::Local: return "local";
    case ShaderStage::Mesh: return "mesh";
    }
    throw std::invalid_argument("unknown shader stage in draw trace");
}

const char* RoleName(ShaderRecompiler::ProgramRole role) {
    using ShaderRecompiler::ProgramRole;
    switch (role) {
    case ProgramRole::Main: return "main";
    case ProgramRole::GeometryBack: return "geometry-back";
    case ProgramRole::Local: return "local";
    case ProgramRole::Hull: return "hull";
    case ProgramRole::Domain: return "domain";
    case ProgramRole::Fragment: return "fragment";
    }
    throw std::invalid_argument("unknown program role in draw trace");
}

}

std::string FormatDrawProgramTrace(std::uint64_t submission, std::uint32_t queue, std::span<const DrawProgramTraceEntry> programs) {
    char prefix[128];
    const auto size = std::snprintf(prefix, sizeof(prefix), "[draw-programs] submission=%llu queue=0x%x count=%zu",
        static_cast<unsigned long long>(submission), queue, programs.size());
    if (size < 0 || static_cast<std::size_t>(size) >= sizeof(prefix)) throw std::runtime_error("draw program trace prefix overflow");
    std::string result(prefix, static_cast<std::size_t>(size));
    char item[160];
    for (const auto& program : programs) {
        const auto itemSize = std::snprintf(item, sizeof(item), " %s/%s=0x%llx(entry=0x%llx)",
            StageName(program.stage), RoleName(program.role),
            static_cast<unsigned long long>(program.codeAddress), static_cast<unsigned long long>(program.entryAddress));
        if (itemSize < 0 || static_cast<std::size_t>(itemSize) >= sizeof(item)) throw std::runtime_error("draw program trace entry overflow");
        result.append(item, static_cast<std::size_t>(itemSize));
    }
    return result;
}

const char* GeometryDrawSkipName(GeometryDrawSkip reason) {
    switch (reason) {
    case GeometryDrawSkip::NoMeshEmulation: return "no-mesh-emulation";
    case GeometryDrawSkip::Indirect: return "indirect";
    case GeometryDrawSkip::WorkgroupMemory: return "workgroup-memory";
    }
    throw std::invalid_argument("unknown geometry draw skip reason");
}

const char* GeometryDrawSkipDescription(GeometryDrawSkip reason) {
    switch (reason) {
    case GeometryDrawSkip::NoMeshEmulation: return "geometry-path draws";
    case GeometryDrawSkip::Indirect: return "indirect geometry-path draws";
    case GeometryDrawSkip::WorkgroupMemory: return "geometry-path draws whose workgroup memory exceeds the compute limit";
    }
    throw std::invalid_argument("unknown geometry draw skip reason");
}

std::string FormatSkippedDrawProgramTrace(std::uint64_t submission, std::uint32_t queue, GeometryDrawSkip reason, std::span<const DrawProgramTraceEntry> programs) {
    constexpr std::string_view tag = "[draw-programs]";
    auto line = FormatDrawProgramTrace(submission, queue, programs);
    line.insert(tag.size(), std::string(" SKIPPED reason=") + GeometryDrawSkipName(reason));
    return line;
}

std::string FormatSkippedGeometryDrawCounts(const std::array<std::uint64_t, GeometryDrawSkipReasons>& counts) {
    std::string line = "[draw-programs] skipped geometry-path draws this run:";
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < counts.size(); ++i) {
        line += ' ';
        line += GeometryDrawSkipName(static_cast<GeometryDrawSkip>(i));
        line += '=';
        line += std::to_string(counts[i]);
        total += counts[i];
    }
    return line + " total=" + std::to_string(total);
}

std::string SkippedGeometryDrawCounter::Count(GeometryDrawSkip reason, std::chrono::steady_clock::time_point now, bool report, std::chrono::steady_clock::duration interval) {
    const auto index = static_cast<std::size_t>(reason);
    if (index >= counts.size()) throw std::invalid_argument("unknown geometry draw skip reason");
    counts[index].fetch_add(1, std::memory_order_relaxed);
    if (!report) return {};
    const auto at = static_cast<std::int64_t>(now.time_since_epoch().count());
    if (!reported.exchange(true, std::memory_order_relaxed)) {
        lastReport.store(at, std::memory_order_relaxed);
        return FormatSkippedGeometryDrawCounts(Totals());
    }
    auto last = lastReport.load(std::memory_order_relaxed);
    if (at - last < static_cast<std::int64_t>(interval.count()) || !lastReport.compare_exchange_strong(last, at, std::memory_order_relaxed)) return {};
    return FormatSkippedGeometryDrawCounts(Totals());
}

std::array<std::uint64_t, GeometryDrawSkipReasons> SkippedGeometryDrawCounter::Totals() const {
    std::array<std::uint64_t, GeometryDrawSkipReasons> totals{};
    for (std::size_t i = 0; i < totals.size(); ++i) totals[i] = counts[i].load(std::memory_order_relaxed);
    return totals;
}

namespace {

SkippedGeometryDrawCounter& RunSkippedGeometryDraws() {
    static SkippedGeometryDrawCounter counter;
    return counter;
}

void ReportSkippedGeometryDrawsAtExit() {
    std::fprintf(stderr, "%s (at exit)\n", FormatSkippedGeometryDrawCounts(RunSkippedGeometryDraws().Totals()).c_str());
}

}

void CountSkippedGeometryDraw(GeometryDrawSkip reason, bool trace) {
    auto& counter = RunSkippedGeometryDraws();
    if (trace) {
        static std::once_flag registered;
        std::call_once(registered, [] { std::atexit(&ReportSkippedGeometryDrawsAtExit); });
    }
    const auto line = counter.Count(reason, std::chrono::steady_clock::now(), trace);
    if (!line.empty()) std::fprintf(stderr, "%s\n", line.c_str());
}

}
