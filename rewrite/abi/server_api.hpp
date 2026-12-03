#pragma once

#include "abi/layout_contract.hpp"
#include "abi/shared_data_layout.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace hlsdk_rewrite::abi {

// Independently declared i386-compatible KeyValueData record supplied by
// the engine during map entity parsing.
struct KeyValueDataE4C85F3 {
    char* szClassName;
    char* szKeyName;
    char* szValue;
    std::int32_t fHandled;
};

static_assert(sizeof(void*) == 4,
    "The current KeyValueData ABI declaration is pinned to i386.");
static_assert(sizeof(KeyValueDataE4C85F3) == 16,
    "KeyValueData must occupy four 32-bit fields on i386.");
static_assert(offsetof(KeyValueDataE4C85F3, szClassName) == 0);
static_assert(offsetof(KeyValueDataE4C85F3, szKeyName) == 4);
static_assert(offsetof(KeyValueDataE4C85F3, szValue) == 8);
static_assert(offsetof(KeyValueDataE4C85F3, fHandled) == 12);
static_assert(std::is_standard_layout<KeyValueDataE4C85F3>::value,
    "KeyValueData must remain a standard-layout ABI record.");

// The first seven DLL_FUNCTIONS v140 slots are GameInit, Spawn, Think, Use,
// Touch, Blocked and KeyValue.
inline constexpr std::size_t kGameInitCallbackSlotV140 = 0;
inline constexpr std::size_t kDispatchSpawnCallbackSlotV140 = 1;
inline constexpr std::size_t kThinkCallbackSlotV140 = 2;
inline constexpr std::size_t kUseCallbackSlotV140 = 3;
inline constexpr std::size_t kTouchCallbackSlotV140 = 4;
inline constexpr std::size_t kBlockedCallbackSlotV140 = 5;
inline constexpr std::size_t kKeyValueCallbackSlotV140 = 6;

using GameInitCallbackV140 = void (*)(void);
using DispatchSpawnCallbackV140 = int (*)(EdictE4C85F3*);
using ThinkCallbackV140 = void (*)(EdictE4C85F3*);
using UseCallbackV140 = void (*)(EdictE4C85F3*, EdictE4C85F3*);
using TouchCallbackV140 = void (*)(EdictE4C85F3*, EdictE4C85F3*);
using BlockedCallbackV140 = void (*)(EdictE4C85F3*, EdictE4C85F3*);
using KeyValueCallbackV140 = void (*)(EdictE4C85F3*, KeyValueDataE4C85F3*);

static_assert(sizeof(DispatchSpawnCallbackV140) == sizeof(GenericFunction),
    "DispatchSpawn callback pointer width differs from the server table slots.");
static_assert(sizeof(GameInitCallbackV140) == sizeof(GenericFunction),
    "GameInit callback pointer width differs from the server table slots.");
static_assert(sizeof(ThinkCallbackV140) == sizeof(GenericFunction),
    "Think callback pointer width differs from the server table slots.");
static_assert(sizeof(UseCallbackV140) == sizeof(GenericFunction),
    "Use callback pointer width differs from the server table slots.");
static_assert(sizeof(TouchCallbackV140) == sizeof(GenericFunction),
    "Touch callback pointer width differs from the server table slots.");
static_assert(sizeof(BlockedCallbackV140) == sizeof(GenericFunction),
    "Blocked callback pointer width differs from the server table slots.");
static_assert(sizeof(KeyValueCallbackV140) == sizeof(GenericFunction),
    "KeyValue callback pointer width differs from the server table slots.");

} // namespace hlsdk_rewrite::abi
