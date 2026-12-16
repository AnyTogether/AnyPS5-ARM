#include "IntermediateRepresentation/IrProgram.hpp"
#include "IntermediateRepresentation/IrBuilder.hpp"
#include "Optimization/ResourceTracker.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>

using namespace ShaderRecompiler;

namespace {

constexpr std::uint32_t DescriptorDwords = 8u;
constexpr std::uint32_t StrideShift = 5u;

struct Planned {
    std::optional<TableColumn> column;
    std::string sources;
};

Planned PlanImage(bool innerAddend) {
    IrProgram program;
    auto& block = program.CreateBlock();
    program.BlockOrder().push_back(&block);
    program.SetEntryBlock(block);
    program.Resources().stage = IrShaderStage::Compute;
    program.Resources().srtPlanComplete = true;
    program.Resources().userDataCount = 8u;
    const auto constant = [&](std::uint32_t word) -> IrValue& {
        auto& value = program.CreateValue(IrOpcode::Void, IrType::U32);
        value.SetImmediateU32(word);
        return value;
    };
    const auto emit = [&](IrOpcode opcode, IrType type, std::initializer_list<IrValue*> arguments) -> IrValue& {
        auto& value = program.CreateValue(opcode, type);
        for (auto* argument : arguments) value.AddArgument(argument);
        block.AppendInstruction(&value);
        return value;
    };
    IrBuilder builder(program);
    builder.SetInsertionPoint(block);
    std::array<IrValue*, 8> user{};
    for (std::uint32_t reg = 0; reg < user.size(); ++reg) user[reg] = &builder.GetUserData(static_cast<ScalarReg>(reg));
    auto& heap = emit(IrOpcode::GetBufferResource, IrType::BufferResource, {user[0], user[1], user[2], user[3]});
    auto& mask = emit(IrOpcode::IEqual32, IrType::Bool, {user[4], &constant(0u)});
    auto& lane = emit(IrOpcode::ShiftLeftLogical32, IrType::U32, {user[5], &constant(StrideShift)});
    auto& other = emit(IrOpcode::ShiftLeftLogical32, IrType::U32, {user[6], &constant(StrideShift)});
    auto& choice = emit(IrOpcode::SelectU32, IrType::U32, {&mask, &lane, &other});
    IrValue* choiceAfterFirst = innerAddend ? &emit(IrOpcode::SelectU32, IrType::U32, {&mask, &emit(IrOpcode::IAdd32, IrType::U32, {&lane, &constant(4u)}), &other}) : nullptr;
    std::array<IrValue*, DescriptorDwords> reads{};
    for (std::uint32_t dword = 0; dword < DescriptorDwords; ++dword) {
        IrValue* index = &choice;
        if (dword != 0u && innerAddend) {
            index = dword == 1u ? choiceAfterFirst : &emit(IrOpcode::IAdd32, IrType::U32, {choiceAfterFirst, &constant((dword - 1u) * 4u)});
        } else if (dword != 0u) {
            index = &emit(IrOpcode::IAdd32, IrType::U32, {&choice, &constant(dword * 4u)});
        }
        auto& offset = emit(IrOpcode::ReadFirstLane, IrType::U32, {index, &mask});
        MemoryInfo memory;
        memory.kind = ResourceKind::ScalarBuffer;
        memory.dataBits = 32u;
        memory.dataDwords = 1u;
        program.Resources().memoryInfo.push_back(memory);
        auto& read = emit(IrOpcode::ReadConstBuffer, IrType::U32, {&heap, &offset});
        read.SetFlags(MemoryFlags{dword, 0u});
        reads[dword] = &read;
    }
    auto& image = emit(IrOpcode::GetImageResource, IrType::ImageResource, {reads[0], reads[1], reads[2], reads[3], reads[4], reads[5], reads[6], reads[7]});
    auto& address = program.CreateValue(IrOpcode::MakeImageAddress, IrType::ImageAddress);
    for (std::uint32_t argument = 0; argument < 13u; ++argument) address.AddArgument(&constant(0u));
    block.AppendInstruction(&address);
    auto& enabled = program.CreateValue(IrOpcode::Void, IrType::Bool);
    enabled.SetImmediateBool(true);
    MemoryInfo texel;
    texel.kind = ResourceKind::Image;
    texel.imageDimension = RdnaImageDimension::Dim2D;
    texel.imageAddressComponents = 2u;
    texel.dmask = 0xfu;
    texel.dataBits = 32u;
    texel.dataDwords = 4u;
    texel.componentCount = 4u;
    program.Resources().memoryInfo.push_back(texel);
    auto& sample = emit(IrOpcode::ImageRead, IrType::U32x4, {&image, &address, &enabled});
    sample.SetFlags(MemoryFlags{DescriptorDwords, 0u});
    emit(IrOpcode::ReferenceU32, IrType::Void, {&emit(IrOpcode::CompositeExtractU32x4, IrType::U32, {&sample, &constant(0u)})});
    ResourceTracker{}.Track(program);
    Planned planned;
    for (const auto& source : program.Resources().descriptorSources) {
        planned.sources += " [" + std::to_string(source.dwordCount) + (source.tableColumn ? " column stride " + std::to_string(source.tableColumn->stride) + " dwords " + std::to_string(source.tableColumn->dwordCount) + " carry " + std::to_string(source.tableColumn->foldedCarry) : std::string(" direct")) + "]";
        if (source.tableColumn && !source.tableColumn->sampler && !source.tableColumn->buffer && source.tableColumn->dwordCount == DescriptorDwords) planned.column = source.tableColumn;
    }
    return planned;
}

std::optional<TableColumn> PlanAdjustedSampler(bool adjusting) {
    IrProgram program;
    auto& block = program.CreateBlock();
    program.BlockOrder().push_back(&block);
    program.SetEntryBlock(block);
    program.Resources().stage = IrShaderStage::Compute;
    program.Resources().srtPlanComplete = true;
    program.Resources().userDataCount = 16u;
    const auto constant = [&](std::uint32_t word) -> IrValue& {
        auto& value = program.CreateValue(IrOpcode::Void, IrType::U32);
        value.SetImmediateU32(word);
        return value;
    };
    const auto emit = [&](IrOpcode opcode, IrType type, std::initializer_list<IrValue*> arguments) -> IrValue& {
        auto& value = program.CreateValue(opcode, type);
        for (auto* argument : arguments) value.AddArgument(argument);
        block.AppendInstruction(&value);
        return value;
    };
    IrBuilder builder(program);
    builder.SetInsertionPoint(block);
    std::array<IrValue*, 16> user{};
    for (std::uint32_t reg = 0; reg < user.size(); ++reg) user[reg] = &builder.GetUserData(static_cast<ScalarReg>(reg));
    auto& image = emit(IrOpcode::GetImageResource, IrType::ImageResource, {user[8], user[9], user[10], user[11], user[12], user[13], user[14], user[15]});
    auto& heap = emit(IrOpcode::GetBufferResource, IrType::BufferResource, {user[0], user[1], user[2], user[3]});
    auto& mask = emit(IrOpcode::IEqual32, IrType::Bool, {user[4], &constant(0u)});
    auto& key = emit(IrOpcode::ReadFirstLane, IrType::U32, {&emit(IrOpcode::LaneId, IrType::U32, {}), &mask});
    auto& offset = emit(IrOpcode::ShiftLeftLogical32, IrType::U32, {&key, &constant(4u)});
    std::array<IrValue*, 4> words{};
    for (std::uint32_t dword = 0; dword < words.size(); ++dword) {
        MemoryInfo memory;
        memory.kind = ResourceKind::ScalarBuffer;
        memory.dataBits = 32u;
        memory.dataDwords = 1u;
        memory.offset = dword * 4u;
        program.Resources().memoryInfo.push_back(memory);
        auto& read = emit(IrOpcode::ReadConstBuffer, IrType::U32, {&heap, &offset});
        read.SetFlags(MemoryFlags{dword, 0u});
        words[dword] = &read;
    }
    auto& adjustment = emit(IrOpcode::ShiftLeftLogical32, IrType::U32, {&emit(IrOpcode::BitwiseAnd32, IrType::U32, {user[6], &constant(0xffffu)}), &constant(12u)});
    words[3] = &emit(IrOpcode::BitwiseOr32, IrType::U32, {words[3], &adjustment});
    auto& sampler = emit(IrOpcode::GetSamplerResource, IrType::SamplerResource, {words[0], words[1], words[2], words[3]});
    auto& address = program.CreateValue(IrOpcode::MakeImageAddress, IrType::ImageAddress);
    for (std::uint32_t argument = 0; argument < 13u; ++argument) address.AddArgument(&constant(0u));
    block.AppendInstruction(&address);
    auto& enabled = program.CreateValue(IrOpcode::Void, IrType::Bool);
    enabled.SetImmediateBool(true);
    MemoryInfo texel;
    texel.kind = ResourceKind::Image;
    texel.imageDimension = RdnaImageDimension::Dim2D;
    texel.imageAddressComponents = 2u;
    texel.imageSampleFlags = adjusting ? RdnaImageSampleFlagAdjust : 0u;
    texel.dmask = 0xfu;
    texel.dataBits = 32u;
    texel.dataDwords = 4u;
    texel.componentCount = 4u;
    program.Resources().memoryInfo.push_back(texel);
    auto& sample = emit(IrOpcode::ImageSampleRaw, IrType::U32x4, {&image, &sampler, &address, &enabled});
    sample.SetFlags(MemoryFlags{static_cast<std::uint32_t>(words.size()), 0u});
    emit(IrOpcode::ReferenceU32, IrType::Void, {&emit(IrOpcode::CompositeExtractU32x4, IrType::U32, {&sample, &constant(0u)})});
    ResourceTracker{}.Track(program);
    for (const auto& source : program.Resources().descriptorSources) {
        if (source.tableColumn && source.tableColumn->sampler) return source.tableColumn;
    }
    return std::nullopt;
}

void RequireAdjustedSampler() {
    const auto column = PlanAdjustedSampler(true);
    if (!column || column->stride != 16u || column->offset != 0u || column->dwordCount != 4u) {
        throw std::runtime_error("a table sampler whose dword 3 takes the gradient adjustment of image_sample_a is not a column of 16-byte records");
    }
    bool refused = false;
    try {
        refused = !PlanAdjustedSampler(false).has_value();
    } catch (const std::exception&) {
        refused = true;
    }
    if (!refused) throw std::runtime_error("a table sampler whose dword 3 is changed for an image_sample without adjustment was read from its record unchanged");
}

void RequireColumn(bool innerAddend, const char* what) {
    const auto planned = PlanImage(innerAddend);
    if (!planned.column) throw std::runtime_error(std::string(what) + ": no eight-dword image table column was planned; sources:" + planned.sources);
    const auto& column = *planned.column;
    if (column.stride != 1u << StrideShift || column.offset != 0u || column.foldedAddend != 0u || column.foldedCarry != (DescriptorDwords - 1u) * 4u) {
        throw std::runtime_error(std::string(what) + ": the column is not 32-byte records whose dwords follow at 4-byte addends; sources:" + planned.sources);
    }
}

}

int main() {
    try {
        RequireColumn(false, "first-lane reads of (C ? lane : y) + 4 * dword");
        RequireColumn(true, "first-lane reads of (C ? lane + 4 : y) + 4 * (dword - 1)");
        RequireAdjustedSampler();
        std::puts("first-lane table column tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
