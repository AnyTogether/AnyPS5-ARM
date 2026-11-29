#include "prx/libc/include/general/ExportMacros.hpp"
#include "prx/libSceAgcDriver/include/AgcDriver.hpp"
#include "prx/libkernel/include/Api.hpp"
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

extern "C" {

int APS5_VABI sceAgcDriverCreateQueue(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverCwsrResumeAcq(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverCwsrSuspendAcq(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverDebugHardwareStatus(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverDestroyQueue(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverGetRegShadowInfo(void* info) {
    if (info == nullptr) return static_cast<int>(0x8A6D0003u);
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceAgcDriverGetRegShadowInfoAgr(void* info) {
    if (info == nullptr) return static_cast<int>(0x8A6D0003u);
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceAgcDriverGetReservedDmemForAgc(uint64_t* outAddress, uint32_t* outSize) {
    // libSceAgcDriver.sprx (PPSA03671 fakelib), read from disassembly, not measured on a console:
    // a null output returns 0x8A6D0003; otherwise mode 0 reports base 0xfe0000000 plus the reserved
    // table's offset 0x40000 and size 0x1b0000. libSceAgc rejects a zero address or size.
    // A console reports 0xfe0040000; on macOS a host region sits there in the guest arena, so the region is
    // mapped wherever flexible memory lands and that address is reported. libSceAgc only uses the reported
    // address and touches the region right after this call (PPSA03671 faults at +0x40 without it).
    constexpr uint32_t ReservedSize = 0x1b0000u;
    if (outAddress == nullptr || outSize == nullptr) return static_cast<int>(0x8A6D0003u);
    struct Mapping { int result; uint64_t address; };
    static const Mapping mapping = [] {
        void* address = nullptr;
        const int result = sceKernelMapFlexibleMemory(&address, ReservedSize, 0x33, 0);
        if (result != 0 || address == nullptr) {
            std::fprintf(stderr, "[agc] reserved dmem map of 0x%x bytes failed: 0x%x\n", ReservedSize, static_cast<unsigned>(result));
            return Mapping{result != 0 ? result : static_cast<int>(0x8A6D0001u), 0};
        }
        std::fprintf(stderr, "[agc] reserved dmem mapped at %p, 0x%x bytes\n", address, ReservedSize);
        return Mapping{0, reinterpret_cast<uint64_t>(address)};
    }();
    if (mapping.result != 0) return mapping.result;
    *outAddress = mapping.address;
    *outSize = ReservedSize;
    return 0;
}

int APS5_VABI sceAgcDriverGetWorkloadStreamInfo(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverIDHSSubmit(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverNotifyDefaultStates(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverPassInfoDownward(const void* entries, uint32_t count) {
    // libSceAgcDriver.sprx (PPSA03671 fakelib), read from disassembly, not measured on a console: copies the
    // value of each type-6 entry of 16-byte {type, value} pairs, the configured flexible memory size, page
    // table statistics and a 0x38-byte kernel query into the driver context for the kernel side, and returns 0.
    // The executor has no consumer for that block, so nothing is kept.
    (void)entries;
    (void)count;
    return 0;
}

int APS5_VABI sceAgcDriverPatchClearState(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSetFlip(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSetWorkloadComplete(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSetWorkloadsActive(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSetupAsyncGraphics(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSetupRegisterShadow(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSubmitToHDRScopesACQ(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSuspendPointSubmit(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSysEnableSubmitDone45Exception(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSysGetClientNumber(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverSysIsGameClosed(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcDriverTmpInitIdhs(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaClose(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaConstFill(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaCopyLinear(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaCopyTiledBC(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaCopyTiledGen2(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaCopyWindowBC(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaCopyWindowGen2(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaFlush(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaOpen(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceAgcSdmaSetTileModesBC(void) {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

}

extern "C" {

int APS5_VABI libSceAgcDriverUnknown_6WO4CscVnfM_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("6WO4CscVnfM", libSceAgcDriverUnknown_6WO4CscVnfM_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_6v_minus_D6CQHA4Y_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("6v-D6CQHA4Y", libSceAgcDriverUnknown_6v_minus_D6CQHA4Y_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_8CXPPlNmvIc_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("8CXPPlNmvIc", libSceAgcDriverUnknown_8CXPPlNmvIc_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_Cia3HgY0WiY_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("Cia3HgY0WiY", libSceAgcDriverUnknown_Cia3HgY0WiY_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_DGN_plus_IaHNR8o_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("DGN+IaHNR8o", libSceAgcDriverUnknown_DGN_plus_IaHNR8o_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_EqwPDQyh_plus_Ec_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("EqwPDQyh+Ec", libSceAgcDriverUnknown_EqwPDQyh_plus_Ec_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_IGYqP_plus_WKCgc_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("IGYqP+WKCgc", libSceAgcDriverUnknown_IGYqP_plus_WKCgc_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_LgctzJSGy7s_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("LgctzJSGy7s", libSceAgcDriverUnknown_LgctzJSGy7s_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_NmE3PfE211o_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("NmE3PfE211o", libSceAgcDriverUnknown_NmE3PfE211o_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_O144kUYDSBo_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("O144kUYDSBo", libSceAgcDriverUnknown_O144kUYDSBo_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_gpF0LZ3_plus_19c_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("gpF0LZ3+19c", libSceAgcDriverUnknown_gpF0LZ3_plus_19c_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_mxyUaQfPgb8_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("mxyUaQfPgb8", libSceAgcDriverUnknown_mxyUaQfPgb8_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_oFb2hMcoJa4_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("oFb2hMcoJa4", libSceAgcDriverUnknown_oFb2hMcoJa4_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_sW7yp7NVlrk_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("sW7yp7NVlrk", libSceAgcDriverUnknown_sW7yp7NVlrk_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_tD2ECNSuTQQ_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("tD2ECNSuTQQ", libSceAgcDriverUnknown_tD2ECNSuTQQ_nid_no_patch);

int APS5_VABI libSceAgcDriverUnknown_wxdcyVqXJEY_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("wxdcyVqXJEY", libSceAgcDriverUnknown_wxdcyVqXJEY_nid_no_patch);

int APS5_VABI sceAgcDriverUnknown_yuO_plus_lNrj_plus_Do(std::int32_t kind, std::int64_t arg) {
    if (kind != 1) return static_cast<int>(0x8A6D0003u);
    if (arg != 0) return static_cast<int>(0x8A6D0005u);
    sceKernelDebugRaiseException(0xA002030A, 0);
    return static_cast<int>(0x8A6D0003u);
}
APS5_EXPORT("yuO+lNrj+Do", sceAgcDriverUnknown_yuO_plus_lNrj_plus_Do);

}
