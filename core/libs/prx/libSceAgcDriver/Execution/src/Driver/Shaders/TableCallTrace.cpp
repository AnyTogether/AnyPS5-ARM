#include "prx/libSceAgcDriver/Execution/include/Driver/Shaders/TableCallTrace.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace AgcDriver::DriverDetail {
namespace {

std::string hex(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
    return text;
}

std::string prefix(std::uint64_t shader, std::uint32_t programCounter, std::uint64_t tableBase) {
    return "[table-call] shader=" + hex(shader) + " pc=" + hex(programCounter) + " table=" + hex(tableBase);
}

}

std::string FormatTableCallTable(const TableCallTraceTable& table) {
    auto line = prefix(table.shader, table.programCounter, table.tableBase) + " bytes=" + hex(table.tableBytes) + " records=" + std::to_string(table.records) + " record-stride=" + std::to_string(table.recordStride);
    line += std::string(" descriptor=") + table.descriptorSource;
    if (table.descriptorAddress != 0u) line += "@" + hex(table.descriptorAddress);
    if (table.nestedDescriptorOffset) line += " nested=+" + hex(*table.nestedDescriptorOffset);
    line += " entry-offset=" + hex(table.entryOffset) + " entry-stride=" + hex(table.entryStride);
    line += std::string(" pending=") + table.tablePending;
    line += " entries=" + std::to_string(table.entries) + " nonzero=" + std::to_string(table.nonzeroEntries) + " targets=" + std::to_string(table.targets);
    return line;
}

std::string FormatTableCallTarget(const TableCallTraceTarget& target) {
    auto line = prefix(target.shader, target.programCounter, target.tableBase) + " entry=" + std::to_string(target.entryIndex) + " offset=" + hex(target.entryOffset) + " holders=" + std::to_string(target.holders);
    line += " raw=" + hex(target.rawEntry) + " target=" + hex(target.target);
    line += target.readable ? " memory=readable" : " memory=unreadable";
    line += std::string(" pending=") + target.targetPending;
    if (!target.readable || target.firstWords.empty()) return line + " words=none";
    line += " words=";
    for (std::size_t index = 0; index < target.firstWords.size(); ++index) {
        if (index != 0u) line += ',';
        char word[12];
        std::snprintf(word, sizeof(word), "%08x", target.firstWords[index]);
        line += word;
    }
    if (std::all_of(target.firstWords.begin(), target.firstWords.end(), [](std::uint32_t word) { return word == 0u; })) line += " (all zero: decodes as VOP2 opcode 0)";
    return line;
}

bool TraceTableCalls() {
    static const bool trace = std::getenv("APS5_TRACE_TABLE_CALLS") != nullptr;
    return trace;
}

}
