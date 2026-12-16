#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PACKEDCOMPUTEMODULE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PACKEDCOMPUTEMODULE_HPP

#include "PipelineSpecialization.hpp"
#include "SpirvBackend/SpirvPhiPacking.hpp"
#include "SpirvBackend/SpirvValueSpilling.hpp"
#include <cstddef>
#include <cstdint>
#include <exception>
#include <span>
#include <vector>

namespace AgcDriver {

class PackedComputeModule {
public:
    static constexpr std::size_t SpilledLiveValues = 192u;

    PackedComputeModule(std::span<const std::uint32_t> original, bool moltenVk) : original(original) {
        if (moltenVk && original.size() >= ShaderRecompiler::PipelineSpecialization::LargeModuleWords) packed = ShaderRecompiler::PackScalarPhis(original);
    }

    std::span<const std::uint32_t> Words() const { return packed.empty() ? original : std::span<const std::uint32_t>(packed); }

    template<typename TCreatePipeline, typename TReplaceModule>
    void Build(const TCreatePipeline& createPipeline, const TReplaceModule& replaceModule) {
        for (;;) {
            try {
                createPipeline();
                return;
            } catch (const std::exception&) {
                if (packed.empty()) throw;
            }
            if (spilled) {
                packed.clear();
            } else {
                packed = ShaderRecompiler::SpillLongLivedValues(packed, SpilledLiveValues);
                spilled = true;
            }
            replaceModule();
        }
    }

private:
    std::span<const std::uint32_t> original;
    std::vector<std::uint32_t> packed;
    bool spilled = false;
};

}

#endif
