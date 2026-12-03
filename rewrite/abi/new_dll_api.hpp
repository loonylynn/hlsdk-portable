#pragma once

#include "abi/layout_contract.hpp"
#include "abi/shared_data_layout.hpp"

#include <cstdint>

namespace hlsdk_rewrite::abi {

// GoldSrc/Xash NEW_DLL_FUNCTIONS is an optional, versioned five-slot
// callback table. Raw table storage remains opaque in layout_contract.hpp;
// callable types are declared here only for the reviewed ABI surface.
inline constexpr int kNewDllFunctionsVersionV1 = 1;

using OnFreeEntPrivateDataCallback = void (*)(EdictE4C85F3*);
using GameShutdownCallback = void (*)(void);
using ShouldCollideCallback = int (*)(EdictE4C85F3*, EdictE4C85F3*);
using CvarValueCallback = void (*)(const EdictE4C85F3*, const char*);
using CvarValue2Callback = void (*)(
    const EdictE4C85F3*, int, const char*, const char*);

using GetNewDLLFunctionsFunction = int (*)(
    GoldSrcNewServerCallbacksV1*, int*);

static_assert(sizeof(void*) == 4,
    "This NEW_DLL_FUNCTIONS ABI declaration is pinned to Linux i386.");
static_assert(sizeof(OnFreeEntPrivateDataCallback) == sizeof(GenericFunction),
    "OnFreeEntPrivateData callback pointer width differs from table slots.");
static_assert(sizeof(GoldSrcNewServerCallbacksV1) ==
              kGoldSrcNewServerCallbackCount * sizeof(GenericFunction),
    "NEW_DLL_FUNCTIONS v1 must remain a five-pointer table.");
static_assert(kGoldSrcNewServerCallbackCount == 5,
    "NEW_DLL_FUNCTIONS v1 callback count changed; re-audit the ABI.");

} // namespace hlsdk_rewrite::abi
