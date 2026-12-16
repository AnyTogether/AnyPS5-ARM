#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PACKEDCOMPUTEMODULE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PACKEDCOMPUTEMODULE_HPP

#include "PipelineSpecialization.hpp"
#include "SpirvBackend/SpirvPhiPacking.hpp"
#include <cstdint>
#include <exception>
#include <span>
#include <vector>

namespace AgcDriver {

class PackedComputeModule {
public:
    PackedComputeModule(std::span<const std::uint32_t> original, bool moltenVk) : original(original) {
        if (moltenVk && original.size() >= ShaderRecompiler::PipelineSpecialization::LargeModuleWords) packed = ShaderRecompiler::PackScalarPhis(original);
    }

    std::span<const std::uint32_t> Words() const { return packed.empty() ? original : std::span<const std::uint32_t>(packed); }

    template<typename TCreatePipeline, typename TReplaceModule>
    void Build(const TCreatePipeline& createPipeline, const TReplaceModule& replaceModule) {
        try {
            createPipeline();
            return;
        } catch (const std::exception&) {
            if (packed.empty()) throw;
        }
        packed.clear();
        replaceModule();
        createPipeline();
    }

private:
    std::span<const std::uint32_t> original;
    std::vector<std::uint32_t> packed;
};

}

#endif
