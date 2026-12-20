#include "SpirvBackend/SpirvPhiPacking.hpp"
#include <algorithm>
#include <map>
#include <spirv/unified1/spirv.hpp>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ShaderRecompiler {
namespace {

using Instruction = std::span<const std::uint32_t>;

constexpr std::size_t HeaderWords = 5u;
constexpr std::size_t MaximumComponents = 4u;

struct Edits {
    std::vector<std::uint32_t> types;
    std::vector<std::uint32_t> constructs;
    std::unordered_map<std::uint32_t, std::vector<std::pair<std::size_t, std::size_t>>> constructsByBlock;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> phis;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> extracts;
    std::unordered_set<std::uint32_t> replaced;
};

spv::Op OpcodeOf(Instruction instruction) {
    return static_cast<spv::Op>(instruction[0] & spv::OpCodeMask);
}

void Append(std::vector<std::uint32_t>& out, Instruction instruction) {
    out.insert(out.end(), instruction.begin(), instruction.end());
}

void Emit(std::vector<std::uint32_t>& out, spv::Op opcode, std::span<const std::uint32_t> operands) {
    out.push_back(static_cast<std::uint32_t>((operands.size() + 1u) << spv::WordCountShift) | static_cast<std::uint32_t>(opcode));
    out.insert(out.end(), operands.begin(), operands.end());
}

bool EndsBlock(spv::Op opcode) {
    switch (opcode) {
    case spv::OpSelectionMerge:
    case spv::OpLoopMerge:
    case spv::OpBranch:
    case spv::OpBranchConditional:
    case spv::OpSwitch:
        return true;
    default:
        return false;
    }
}

std::vector<Instruction> Split(std::span<const std::uint32_t> words) {
    if (words.size() < HeaderWords || words[0] != spv::MagicNumber) throw std::invalid_argument("phi packing needs a native SPIR-V module");
    std::vector<Instruction> instructions;
    for (std::size_t cursor = HeaderWords; cursor < words.size();) {
        const std::size_t length = words[cursor] >> spv::WordCountShift;
        if (length == 0u || length > words.size() - cursor) throw std::invalid_argument("phi packing met a truncated SPIR-V instruction");
        instructions.push_back(words.subspan(cursor, length));
        cursor += length;
    }
    return instructions;
}

std::uint32_t IncomingValue(Instruction phi, std::uint32_t block) {
    for (std::size_t index = 3u; index + 1u < phi.size(); index += 2u) {
        if (phi[index + 1u] == block) return phi[index];
    }
    throw std::invalid_argument("phi packing met phis of one block with different predecessors");
}

}

std::vector<std::uint32_t> PackScalarPhis(std::span<const std::uint32_t> words) {
    const auto instructions = Split(words);
    std::uint32_t bound = words[3];
    std::unordered_set<std::uint32_t> scalars;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> vectors;
    std::vector<std::pair<std::uint32_t, std::map<std::uint32_t, std::vector<Instruction>>>> blocks;
    std::uint32_t block = 0u;
    for (const auto instruction : instructions) {
        switch (OpcodeOf(instruction)) {
        case spv::OpTypeBool:
        case spv::OpTypeInt:
        case spv::OpTypeFloat:
            scalars.insert(instruction[1]);
            break;
        case spv::OpTypeVector:
            vectors.emplace(std::pair{instruction[2], instruction[3]}, instruction[1]);
            break;
        case spv::OpLabel:
            block = instruction[1];
            break;
        case spv::OpPhi:
            if (!scalars.contains(instruction[1])) break;
            if (blocks.empty() || blocks.back().first != block) blocks.emplace_back(block, std::map<std::uint32_t, std::vector<Instruction>>{});
            blocks.back().second[instruction[1]].push_back(instruction);
            break;
        default:
            break;
        }
    }
    Edits edits;
    for (const auto& [label, types] : blocks) {
        for (const auto& [type, phis] : types) {
            for (std::size_t first = 0; first + 1u < phis.size(); first += MaximumComponents) {
                const auto group = std::span(phis).subspan(first, std::min(MaximumComponents, phis.size() - first));
                const auto count = static_cast<std::uint32_t>(group.size());
                const auto [vector, added] = vectors.try_emplace(std::pair{type, count}, bound);
                if (added) {
                    ++bound;
                    Emit(edits.types, spv::OpTypeVector, std::vector{vector->second, type, count});
                }
                const auto packed = bound++;
                std::vector<std::uint32_t> phi{vector->second, packed};
                for (std::size_t index = 4u; index < group.front().size(); index += 2u) {
                    const auto predecessor = group.front()[index];
                    const auto value = bound++;
                    std::vector<std::uint32_t> construct{vector->second, value};
                    for (const auto member : group) construct.push_back(IncomingValue(member, predecessor));
                    const auto start = edits.constructs.size();
                    Emit(edits.constructs, spv::OpCompositeConstruct, construct);
                    edits.constructsByBlock[predecessor].emplace_back(start, edits.constructs.size() - start);
                    phi.push_back(value);
                    phi.push_back(predecessor);
                }
                Emit(edits.phis[label], spv::OpPhi, phi);
                for (std::uint32_t component = 0; component < count; ++component) {
                    Emit(edits.extracts[label], spv::OpCompositeExtract, std::vector{type, group[component][2], packed, component});
                    edits.replaced.insert(group[component][2]);
                }
            }
        }
    }
    if (edits.replaced.empty()) return {words.begin(), words.end()};
    std::vector<std::uint32_t> result(words.begin(), words.begin() + HeaderWords);
    result.reserve(words.size() + words.size() / 8u);
    result[3] = bound;
    bool typesWritten = false;
    bool extractsPending = false;
    bool constructsPending = false;
    for (const auto instruction : instructions) {
        const auto opcode = OpcodeOf(instruction);
        if (opcode == spv::OpFunction && !typesWritten) {
            Append(result, edits.types);
            typesWritten = true;
        }
        if (opcode == spv::OpLabel) {
            Append(result, instruction);
            block = instruction[1];
            constructsPending = edits.constructsByBlock.contains(block);
            extractsPending = edits.phis.contains(block);
            if (extractsPending) Append(result, edits.phis.at(block));
            continue;
        }
        if (opcode == spv::OpPhi && edits.replaced.contains(instruction[2])) continue;
        if (extractsPending && opcode != spv::OpPhi && opcode != spv::OpLine && opcode != spv::OpNoLine) {
            Append(result, edits.extracts.at(block));
            extractsPending = false;
        }
        if (constructsPending && EndsBlock(opcode)) {
            for (const auto& [start, length] : edits.constructsByBlock.at(block)) Append(result, std::span<const std::uint32_t>(edits.constructs).subspan(start, length));
            constructsPending = false;
        }
        Append(result, instruction);
    }
    return result;
}

}
