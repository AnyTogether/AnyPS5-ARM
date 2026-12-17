#ifndef CORE_SHADER_RECOMPILER_SPIRVPHIPACKING_HPP
#define CORE_SHADER_RECOMPILER_SPIRVPHIPACKING_HPP

#include <cstdint>
#include <span>
#include <vector>

namespace ShaderRecompiler {

[[nodiscard]] std::vector<std::uint32_t> PackScalarPhis(std::span<const std::uint32_t> words);

}

#endif
