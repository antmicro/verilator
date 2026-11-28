// DESCRIPTION: Check the current and prior force-registration interfaces
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

#include "verilated.h"
#include "verilated_force.h"
#include "verilated_syms.h"

#include "vpi_user.h"

using PriorInsert
    = VerilatedVar* (VerilatedScope::*)(const char*, void*, bool, VerilatedVarType, int, void*,
                                        const char*, std::pair<VerilatedVar*, VerilatedVar*>, int,
                                        int, ...);

class Symbols final : public VerilatedSyms {
public:
    using VerilatedSyms::VerilatedSyms;
    const char* name() const override { return "registration"; }
};

extern "C" int check_registration() {
    Symbols syms{Verilated::threadContextp()};
    VerilatedScope scope{&syms, "", "registration_test",         "registration_test",
                         "",    0,  VerilatedScope::SCOPE_MODULE};
    CData data[12]{}, readback[12]{};
    const PriorInsert insert = &VerilatedScope::forceableVarInsert;
    const VerilatedVar* const prior
        = (scope.*insert)("prior_array", data, false, VLVT_UINT8, VLVF_FORCEABLE, readback,
                          "prior_read", {}, 2, 1, -1, 1, 1, -2, 7, 0);
    const auto* const controls = prior->forceControlSignals();
    if (!controls || controls->hdlForceVecp || prior->udims() != 2 || prior->pdims() != 1)
        return 1;
    const VerilatedVar* const vars[] = {prior, &controls->forceReadSignal};
    for (const VerilatedVar* varp : vars) {
        const auto& u = varp->unpackedRanges();
        const auto& p = varp->packedRanges();
        if (u.size() != 2 || p.size() != 1 || u[0].left() != -1 || u[0].right() != 1
            || u[1].left() != 1 || u[1].right() != -2 || p[0].left() != 7 || p[0].right() != 0)
            return 2;
    }
    const auto* const scalar = scope.forceableVarInsert(
        "scalar", data, false, VLVT_UINT8, VLVF_FORCEABLE, readback, "scalar_read", {}, 0, 0);
    const auto* const packed
        = scope.forceableVarInsert("packed", data, false, VLVT_UINT8, VLVF_FORCEABLE, readback,
                                   "packed_read", {}, 0, 1, 7, 0);
    if (scalar->dims() || packed->pdims() != 1 || packed->forceControlSignals()->hdlForceVecp)
        return 3;
    VlForceVec vec;
    const auto* const live
        = scope.forceableVarInsert("live", data, false, VLVT_UINT8, VLVF_FORCEABLE, readback,
                                   "live_read", {}, &vec, 0, 1, 7, 0);
    return live->forceControlSignals()->hdlForceVecp == &vec ? 0 : 4;
}

extern "C" int put_real(const char* path, double number, int mode) {
    vpiHandle const handle = vpi_handle_by_name(const_cast<char*>(path), nullptr);
    if (!handle) return 0;
    s_vpi_value value{};
    value.format = vpiRealVal;
    value.value.real = number;
    const int flag = mode == 2 ? vpiReleaseFlag : mode == 1 ? vpiForceFlag : vpiNoDelay;
    const bool success = vpi_put_value(handle, &value, nullptr, flag) != nullptr;
    vpi_release_handle(handle);
    return success;
}

extern "C" double get_real(const char* path) {
    vpiHandle const handle = vpi_handle_by_name(const_cast<char*>(path), nullptr);
    if (!handle) return -999.0;
    s_vpi_value value{};
    value.format = vpiRealVal;
    vpi_get_value(handle, &value);
    vpi_release_handle(handle);
    return value.value.real;
}
