#ifndef CORE_SHADER_RECOMPILER_SPIRVVALUESPILLING_HPP
#define CORE_SHADER_RECOMPILER_SPIRVVALUESPILLING_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ShaderRecompiler {

[[nodiscard]] std::vector<std::uint32_t> SpillLongLivedValues(std::span<const std::uint32_t> words, std::size_t maximumLive);

}

#endif
