#include "SpirvBackend/SpirvValueSpilling.hpp"
#include "SpirvInstructionOperands.hpp"
#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace ShaderRecompiler {
namespace {

using namespace SpirvInstructions;

constexpr std::size_t HeaderWords = 5u;

struct Instruction {
    std::span<const std::uint32_t> words;

    bool empty() const { return words.empty(); }
    std::size_t size() const { return words.size(); }
    std::uint32_t operator[](std::size_t index) const { return words[index]; }
    std::uint32_t at(std::size_t index) const {
        if (index >= words.size()) throw std::invalid_argument("value spilling met a short SPIR-V instruction");
        return words[index];
    }
};

struct Value {
    std::uint32_t id = 0u;
    std::uint32_t type = 0u;
    std::uint32_t function = 0u;
    std::size_t first = 0u;
    std::size_t last = 0u;
    std::uint32_t slot = 0u;
};

struct Input {
    std::uint32_t variable = 0u;
    std::uint32_t type = 0u;
    std::uint32_t integer = 0u;
};

struct BlockEnd {
    std::size_t first = 0u;
    std::size_t last = 0u;
};

void Emit(std::vector<std::uint32_t>& out, spv::Op opcode, std::initializer_list<std::uint32_t> operands) {
    out.push_back(static_cast<std::uint32_t>((operands.size() + 1u) << spv::WordCountShift) | static_cast<std::uint32_t>(opcode));
    out.insert(out.end(), operands.begin(), operands.end());
}

std::vector<Instruction> Split(std::span<const std::uint32_t> words) {
    if (words.size() < HeaderWords || words[0] != spv::MagicNumber) throw std::invalid_argument("value spilling needs a native SPIR-V module");
    std::vector<Instruction> instructions;
    for (std::size_t cursor = HeaderWords; cursor < words.size();) {
        const std::size_t length = words[cursor] >> spv::WordCountShift;
        if (length == 0u || length > words.size() - cursor) throw std::invalid_argument("value spilling met a truncated SPIR-V instruction");
        instructions.push_back({words.subspan(cursor, length)});
        cursor += length;
    }
    return instructions;
}

bool IsTerminator(spv::Op opcode) {
    switch (opcode) {
    case spv::OpBranch:
    case spv::OpBranchConditional:
    case spv::OpSwitch:
    case spv::OpReturn:
    case spv::OpReturnValue:
    case spv::OpKill:
    case spv::OpUnreachable:
    case spv::OpTerminateInvocation:
        return true;
    default:
        return false;
    }
}

bool IsMerge(spv::Op opcode) {
    return opcode == spv::OpSelectionMerge || opcode == spv::OpLoopMerge;
}

}

std::vector<std::uint32_t> SpillLongLivedValues(std::span<const std::uint32_t> words, std::size_t maximumLive) {
    const auto instructions = Split(words);
    const auto extInstImports = ExtInstImportsOf(words.subspan(HeaderWords));
    std::unordered_map<std::uint32_t, std::uint32_t> pointers;
    std::unordered_set<std::uint32_t> types;
    std::unordered_set<std::uint32_t> wideIntegers;
    std::unordered_map<std::uint32_t, std::uint32_t> integerOf;
    std::unordered_map<std::uint32_t, std::uint32_t> inputPointees;
    Input input;
    std::unordered_set<std::uint32_t> nonUniform;
    std::unordered_map<std::uint32_t, Value> values;
    std::unordered_map<std::uint32_t, std::uint32_t> valueTypes;
    std::unordered_map<std::uint32_t, BlockEnd> ends;
    std::uint32_t function = 0u;
    std::uint32_t block = 0u;
    for (std::size_t index = 0; index < instructions.size(); ++index) {
        const auto& instruction = instructions[index];
        const auto opcode = Opcode(instruction);
        if (opcode == spv::OpTypeInt || opcode == spv::OpTypeFloat) {
            if (instruction.at(2u) == 32u) types.insert(instruction.at(1u));
            if (opcode == spv::OpTypeInt && instruction.at(2u) > 32u) wideIntegers.insert(instruction.at(1u));
            if (opcode == spv::OpTypeInt && instruction.at(2u) == 32u && instruction.at(3u) == 0u) integerOf.emplace(instruction.at(1u), instruction.at(1u));
        } else if (opcode == spv::OpTypeVector) {
            if (const auto integer = integerOf.find(instruction.at(2u)); integer != integerOf.end()) integerOf.emplace(instruction.at(1u), integer->second);
        } else if (opcode == spv::OpTypePointer && instruction.at(2u) == spv::StorageClassFunction) {
            pointers.emplace(instruction.at(3u), instruction.at(1u));
        } else if (opcode == spv::OpTypePointer && instruction.at(2u) == spv::StorageClassInput) {
            inputPointees.emplace(instruction.at(1u), instruction.at(3u));
        } else if (opcode == spv::OpVariable && instruction.at(3u) == spv::StorageClassInput && input.variable == 0u) {
            const auto pointee = inputPointees.find(instruction.at(1u));
            const auto integer = pointee == inputPointees.end() ? integerOf.end() : integerOf.find(pointee->second);
            if (integer != integerOf.end()) input = {instruction.at(2u), pointee->second, integer->second};
        } else if (opcode == spv::OpDecorate && instruction.at(2u) == spv::DecorationNonUniform) {
            nonUniform.insert(instruction.at(1u));
        } else if (opcode == spv::OpFunction) {
            function = instruction.at(2u);
        } else if (opcode == spv::OpFunctionEnd) {
            function = 0u;
        } else if (opcode == spv::OpLabel) {
            block = instruction.at(1u);
        } else if (IsTerminator(opcode)) {
            ends[block] = {IsMerge(Opcode(instructions[index - 1u])) ? index - 1u : index, index};
        }
        if (function == 0u) continue;
        bool result = false;
        bool typed = false;
        spv::HasResultAndType(opcode, &result, &typed);
        if (!result || !typed) continue;
        valueTypes.emplace(instruction.at(2u), instruction.at(1u));
        if (opcode == spv::OpFunction || opcode == spv::OpFunctionParameter || opcode == spv::OpVariable || opcode == spv::OpUndef) continue;
        if (types.contains(instruction.at(1u)) && !nonUniform.contains(instruction.at(2u))) values.emplace(instruction.at(2u), Value{instruction.at(2u), instruction.at(1u), function, index, index});
    }
    const auto switchLiteralWords = [&](const Instruction& instruction) {
        if (Opcode(instruction) != spv::OpSwitch) return 1u;
        const auto type = valueTypes.find(instruction.at(1u));
        return type != valueTypes.end() && wideIntegers.contains(type->second) ? 2u : 1u;
    };
    const auto extend = [&](std::uint32_t id, std::size_t position) {
        if (const auto value = values.find(id); value != values.end()) value->second.last = std::max(value->second.last, position);
    };
    const auto isPhi = [&](std::size_t index) { return Opcode(instructions[index]) == spv::OpPhi; };
    for (std::size_t index = 0; index < instructions.size(); ++index) {
        const auto& instruction = instructions[index];
        if (Opcode(instruction) == spv::OpFunction) function = instruction.at(2u);
        if (Opcode(instruction) == spv::OpFunctionEnd) function = 0u;
        if (function == 0u) continue;
        if (isPhi(index)) {
            for (std::size_t operand = 3u; operand + 1u < instruction.size(); operand += 2u) extend(instruction[operand], ends.at(instruction[operand + 1u]).last);
            continue;
        }
        VisitIdOperands(instruction, switchLiteralWords(instruction), extInstImports, [&](std::size_t operand) { extend(instruction[operand], index); });
    }
    std::vector<Value> order;
    for (const auto& [id, value] : values) {
        if (value.last > value.first) order.push_back(value);
    }
    std::sort(order.begin(), order.end(), [](const Value& left, const Value& right) { return left.first < right.first; });
    std::set<std::pair<std::size_t, std::uint32_t>> live;
    std::unordered_set<std::uint32_t> chosen;
    for (const auto& value : order) {
        while (!live.empty() && live.begin()->first <= value.first) live.erase(live.begin());
        live.emplace(value.last, value.id);
        if (live.size() <= maximumLive) continue;
        const auto longest = std::prev(live.end());
        chosen.insert(longest->second);
        live.erase(longest);
    }
    std::erase_if(order, [&](const Value& value) { return !chosen.contains(value.id); });
    if (order.empty() || input.variable == 0u) return {words.begin(), words.end()};
    std::uint32_t bound = words[3];
    std::vector<std::uint32_t> globals;
    const auto constant = [&](std::uint32_t value) {
        const auto id = bound++;
        Emit(globals, spv::OpConstant, {input.integer, id, value});
        return id;
    };
    const auto pointerTo = [&](std::uint32_t type) {
        const auto [pointer, added] = pointers.try_emplace(type, bound);
        if (added) {
            ++bound;
            Emit(globals, spv::OpTypePointer, {pointer->second, static_cast<std::uint32_t>(spv::StorageClassFunction), type});
        }
        return pointer->second;
    };
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<Value>> groups;
    for (const auto& value : order) groups[{value.function, value.type}].push_back(value);
    const auto one = constant(1u);
    std::unordered_map<std::uint32_t, Value> spilled;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> variables;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> addresses;
    std::unordered_map<std::uint32_t, std::uint32_t> offsets;
    for (auto& [key, members] : groups) {
        const auto [owner, type] = key;
        auto& code = addresses[owner];
        const auto [offset, added] = offsets.try_emplace(owner, 0u);
        if (added) {
            const auto loaded = bound++;
            auto scalar = loaded;
            Emit(code, spv::OpLoad, {input.type, loaded, input.variable});
            if (input.type != input.integer) {
                scalar = bound++;
                Emit(code, spv::OpCompositeExtract, {input.integer, scalar, loaded, 0u});
            }
            offset->second = bound++;
            Emit(code, spv::OpBitwiseAnd, {input.integer, offset->second, scalar, one});
        }
        const auto length = constant(static_cast<std::uint32_t>(members.size()) + 1u);
        const auto array = bound++;
        Emit(globals, spv::OpTypeArray, {array, type, length});
        const auto arrayPointer = pointerTo(array);
        const auto elementPointer = pointerTo(type);
        const auto variable = bound++;
        Emit(variables[owner], spv::OpVariable, {arrayPointer, variable, static_cast<std::uint32_t>(spv::StorageClassFunction)});
        for (std::size_t element = 0; element < members.size(); ++element) {
            const auto position = constant(static_cast<std::uint32_t>(element));
            const auto index = bound++;
            members[element].slot = bound++;
            Emit(code, spv::OpIAdd, {input.integer, index, offset->second, position});
            Emit(code, spv::OpAccessChain, {elementPointer, members[element].slot, variable, index});
            spilled.emplace(members[element].id, members[element]);
        }
    }
    std::vector<std::uint32_t> result(words.begin(), words.begin() + HeaderWords);
    result.reserve(words.size() + words.size() / 8u);
    const auto load = [&](const Value& value) {
        const auto id = bound++;
        Emit(result, spv::OpLoad, {value.type, id, value.slot});
        return id;
    };
    std::unordered_map<std::uint32_t, std::vector<std::pair<std::uint32_t, std::uint32_t>>> edges;
    for (std::size_t index = 0; index < instructions.size(); ++index) {
        if (!isPhi(index)) continue;
        const auto& phi = instructions[index];
        for (std::size_t operand = 3u; operand + 1u < phi.size(); operand += 2u) {
            if (!spilled.contains(phi[operand])) continue;
            auto& loads = edges[phi[operand + 1u]];
            if (std::none_of(loads.begin(), loads.end(), [&](const auto& entry) { return entry.first == phi[operand]; })) loads.emplace_back(phi[operand], bound++);
        }
    }
    const auto edgeValue = [&](std::uint32_t predecessor, std::uint32_t value) {
        for (const auto& [original, replacement] : edges.at(predecessor)) {
            if (original == value) return replacement;
        }
        throw std::logic_error("value spilling lost a phi input");
    };
    std::vector<const Value*> pendingStores;
    std::vector<std::uint32_t> copy;
    bool typesWritten = false;
    bool variablesPending = false;
    bool addressesPending = false;
    for (std::size_t index = 0; index < instructions.size(); ++index) {
        const auto& instruction = instructions[index];
        const auto opcode = Opcode(instruction);
        if (opcode == spv::OpFunction) {
            if (!typesWritten) result.insert(result.end(), globals.begin(), globals.end());
            typesWritten = true;
            function = instruction.at(2u);
            variablesPending = variables.contains(function);
            addressesPending = variablesPending;
        }
        if (opcode == spv::OpLabel) block = instruction.at(1u);
        if (opcode == spv::OpFunctionEnd) function = 0u;
        if (function == 0u || opcode == spv::OpFunction) {
            result.insert(result.end(), instruction.words.begin(), instruction.words.end());
            continue;
        }
        copy.assign(instruction.words.begin(), instruction.words.end());
        if (opcode == spv::OpPhi) {
            for (std::size_t operand = 3u; operand + 1u < copy.size(); operand += 2u) {
                if (spilled.contains(copy[operand])) copy[operand] = edgeValue(copy[operand + 1u], copy[operand]);
            }
            result.insert(result.end(), copy.begin(), copy.end());
            if (const auto value = spilled.find(copy[2]); value != spilled.end()) pendingStores.push_back(&value->second);
            continue;
        }
        if (addressesPending && !variablesPending && opcode != spv::OpVariable && opcode != spv::OpLine && opcode != spv::OpNoLine) {
            const auto& code = addresses.at(function);
            result.insert(result.end(), code.begin(), code.end());
            addressesPending = false;
        }
        if (opcode != spv::OpLine && opcode != spv::OpNoLine) {
            for (const auto* value : pendingStores) Emit(result, spv::OpStore, {value->slot, value->id});
            pendingStores.clear();
        }
        const auto end = ends.find(block);
        if (end != ends.end() && end->second.first == index) {
            if (const auto loads = edges.find(block); loads != edges.end()) {
                for (const auto& [original, replacement] : loads->second) {
                    const auto& value = spilled.at(original);
                    Emit(result, spv::OpLoad, {value.type, replacement, value.slot});
                }
            }
        }
        const bool merges = IsTerminator(opcode) && IsMerge(Opcode(instructions[index - 1u]));
        if (merges) {
            result.resize(result.size() - instructions[index - 1u].size());
        }
        const auto id = Result(instruction);
        std::unordered_map<std::uint32_t, std::uint32_t> loaded;
        VisitIdOperands(instruction, switchLiteralWords(instruction), extInstImports, [&](std::size_t operand) {
            const auto value = spilled.find(instruction[operand]);
            if (value == spilled.end() || value->first == id) return;
            const auto [replacement, added] = loaded.try_emplace(value->first, 0u);
            if (added) replacement->second = load(value->second);
            copy[operand] = replacement->second;
        });
        if (merges) {
            const auto& merge = instructions[index - 1u].words;
            result.insert(result.end(), merge.begin(), merge.end());
        }
        result.insert(result.end(), copy.begin(), copy.end());
        if (opcode == spv::OpLabel && variablesPending) {
            const auto& declared = variables.at(function);
            result.insert(result.end(), declared.begin(), declared.end());
            variablesPending = false;
        }
        if (opcode == spv::OpLabel || opcode == spv::OpVariable) continue;
        if (const auto value = spilled.find(id); id != 0u && value != spilled.end()) Emit(result, spv::OpStore, {value->second.slot, id});
    }
    result[3] = bound;
    return result;
}

}
