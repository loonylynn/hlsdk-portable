#pragma once

#include "abi/layout_contract.hpp"
#include "abi/shared_data_layout.hpp"

namespace hlsdk_rewrite::abi {

// The first two DLL_FUNCTIONS v140 positions are GameInit and Spawn.
// The callback signature is independently declared for the pinned i386 ABI.
inline constexpr std::size_t kGameInitCallbackSlotV140 = 0;
inline constexpr std::size_t kDispatchSpawnCallbackSlotV140 = 1;

using GameInitCallbackV140 = void (*)(void);
using DispatchSpawnCallbackV140 = int (*)(EdictE4C85F3*);

static_assert(sizeof(DispatchSpawnCallbackV140) == sizeof(GenericFunction),
    "DispatchSpawn callback pointer width differs from the server table slots.");
static_assert(sizeof(GameInitCallbackV140) == sizeof(GenericFunction),
    "GameInit callback pointer width differs from the server table slots.");

} // namespace hlsdk_rewrite::abi
