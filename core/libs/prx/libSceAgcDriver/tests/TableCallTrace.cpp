#include "prx/libSceAgcDriver/Execution/include/Driver/Shaders/TableCallTrace.hpp"
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void Check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void TableLine() {
    using namespace AgcDriver::DriverDetail;
    TableCallTraceTable table{0x71d0488a00u, 0x2a1cu, "pointer"};
    table.descriptorAddress = 0x7000001040u;
    table.tableBase = 0x7100002000u;
    table.tableBytes = 0x100u;
    table.recordStride = 0u;
    table.records = 0x100u;
    table.entryOffset = 0x8u;
    table.entryStride = 0x10u;
    table.tablePending = "none";
    table.entries = 16u;
    table.nonzeroEntries = 3u;
    table.targets = 2u;
    const auto line = FormatTableCallTable(table);
    Check(line == "[table-call] shader=0x71d0488a00 pc=0x2a1c table=0x7100002000 bytes=0x100 records=256 record-stride=0 descriptor=pointer@0x7000001040 entry-offset=0x8 entry-stride=0x10 pending=none entries=16 nonzero=3 targets=2", "table line: " + line);
    table.descriptorSource = "user-data";
    table.descriptorAddress = 0u;
    table.nestedDescriptorOffset = 0x20u;
    Check(FormatTableCallTable(table).find(" descriptor=user-data nested=+0x20 entry-offset=") != std::string::npos, "a nested descriptor in user data lost its offset or source");
}

void TargetLine() {
    using namespace AgcDriver::DriverDetail;
    const std::array<std::uint32_t, 4> code{0xbf8c0070u, 0x7e000280u, 0x0u, 0xbe80201eu};
    TableCallTraceTarget target{0x71d04bb900u, 0x2190u, 0x7100002000u, 3u, 0x38u, 2u, 0x7200004000u, 0x7200004000u, true, "none", code};
    const auto line = FormatTableCallTarget(target);
    Check(line == "[table-call] shader=0x71d04bb900 pc=0x2190 table=0x7100002000 entry=3 offset=0x38 holders=2 raw=0x7200004000 target=0x7200004000 memory=readable pending=none words=bf8c0070,7e000280,00000000,be80201e", "target line: " + line);
    const std::array<std::uint32_t, 4> zeros{};
    target.firstWords = zeros;
    Check(FormatTableCallTarget(target).ends_with(" words=00000000,00000000,00000000,00000000 (all zero: decodes as VOP2 opcode 0)"), "a target of zeros was not marked");
    target.readable = false;
    target.targetPending = "none";
    Check(FormatTableCallTarget(target).ends_with(" memory=unreadable pending=none words=none"), "an unreadable target printed words");
}

}

int main() {
    try {
        TableLine();
        TargetLine();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
