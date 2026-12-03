#include "abi/layout_contract.hpp"
#include "abi/new_dll_api.hpp"
#include "abi/xash_engine_slots_e4c85f3.hpp"

#include <type_traits>

namespace abi = hlsdk_rewrite::abi;

static_assert(sizeof(void*) == 4,
    "This first ABI probe is for the current Linux i386 target only.");

static_assert(sizeof(abi::GenericFunction) == 4,
    "The target ABI must use 32-bit function pointers.");

static_assert(std::is_standard_layout<abi::XashEngineFunctionsE4C85F3>::value,
    "The engine function table must remain standard-layout.");

static_assert(sizeof(abi::XashEngineFunctionsE4C85F3) ==
              abi::kXashEngineFunctionCount * sizeof(abi::GenericFunction),
    "Xash3D engine function table size does not match its 159 slots.");

static_assert(abi::kXashEngineSlotCountE4C85F3 ==
              abi::kXashEngineFunctionCount,
    "Named engine slot map and opaque storage count must agree.");

static_assert(static_cast<std::size_t>(abi::XashEngineSlotE4C85F3::CheckParm) ==
              abi::kCheckParmSlot,
    "Named pfnCheckParm index differs from the audited ABI contract.");

static_assert(static_cast<std::size_t>(
                  abi::XashEngineSlotE4C85F3::PEntityOfEntIndexAllEntities) ==
              abi::kPEntityOfEntIndexAllEntitiesSlot,
    "Named final engine callback index differs from the audited ABI contract.");

static_assert(sizeof(abi::GoldSrcServerCallbacksV140) ==
              abi::kGoldSrcServerCallbackCount * sizeof(abi::GenericFunction),
    "GoldSrc server callback table size does not match its 50 slots.");

static_assert(sizeof(abi::GoldSrcNewServerCallbacksV1) ==
              abi::kGoldSrcNewServerCallbackCount * sizeof(abi::GenericFunction),
    "GoldSrc new-server callback table size does not match its 5 slots.");

static_assert(offsetof(abi::XashEngineFunctionsE4C85F3, slots) +
              abi::kCheckParmSlot * sizeof(abi::GenericFunction) == 628,
    "pfnCheckParm slot offset changed; re-audit the pinned engine revision.");

static_assert(offsetof(abi::XashEngineFunctionsE4C85F3, slots) +
              abi::kPEntityOfEntIndexAllEntitiesSlot *
              sizeof(abi::GenericFunction) == 632,
    "pfnPEntityOfEntIndexAllEntities slot offset changed; re-audit the pinned engine revision.");

// This translation unit intentionally has no runtime entry point. Building
// the object target proves only that these selected i386 layout assumptions
// compile. It does not prove that an engine will accept or call this module.

static_assert(sizeof(abi::GoldSrcNewServerCallbacksV1) == 20,
    "NEW_DLL_FUNCTIONS v1 must occupy 20 bytes on Linux i386.");
static_assert(abi::kNewDllFunctionsVersionV1 == 1,
    "NEW_DLL_FUNCTIONS version changed; re-audit the pinned interface.");
