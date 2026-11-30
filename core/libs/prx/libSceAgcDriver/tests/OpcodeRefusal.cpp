#include "RdnaDecoder/RdnaInstructionDecoder.hpp"
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

using namespace ShaderRecompiler;

namespace {

struct Refused {
    std::vector<std::uint32_t> words;
    const char* reason;
    const char* name;
};

}

// Every decoder refusal for an opcode names it, so a refused shader's log says what the decoder read.
int main() {
    int failures = 0;
    if (RdnaOpcodeRefusal("SMEM opcode is not supported", 0x2au) != "SMEM opcode is not supported: opcode 0x2a") {
        std::fprintf(stderr, "a decoder refusal does not name its opcode: %s\n", RdnaOpcodeRefusal("SMEM opcode is not supported", 0x2au).c_str());
        ++failures;
    }
    const std::vector<Refused> refused{
        {{0x00000000u}, "VOP2 opcode is not implemented: opcode 0x0", "an all-zero word, which decodes as VOP2 opcode 0"},
        {{0x2a040300u}, "VOP2 opcode is not implemented: opcode 0x15", "VOP2 opcode 0x15"},
        {{0xd5150002u, 0x00020300u}, "VOP3 opcode is not implemented: opcode 0x115", "VOP3 opcode 0x115, an unsupported VOP2 alias"},
        {{0xd53c0002u, 0x00020300u}, "VOP3 opcode is not implemented: opcode 0x13c", "VOP3 opcode 0x13c"},
    };
    for (const auto& test : refused) {
        auto code = test.words;
        code.push_back(0xbf810000u);
        std::string refusal;
        try {
            static_cast<void>(RdnaInstructionDecoder{}.Decode(code));
        } catch (const std::exception& error) {
            refusal = error.what();
        }
        if (refusal.find(test.reason) == std::string::npos) {
            std::fprintf(stderr, "%s was not refused with \"%s\": %s\n", test.name, test.reason, refusal.c_str());
            ++failures;
        }
        if (refusal.find("opcode is not implemented") == std::string::npos) {
            std::fprintf(stderr, "%s lost the \"opcode is not implemented\" text the driver matches: %s\n", test.name, refusal.c_str());
            ++failures;
        }
    }
    return failures == 0 ? 0 : 1;
}
