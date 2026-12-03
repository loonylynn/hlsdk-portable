#pragma once

#include <cstddef>
#include <cstdint>

namespace hlsdk_rewrite::abi {

// Opaque function-pointer storage is deliberate. The rewrite does not import
// the legacy SDK's Valve-restricted engine interface declarations.
//
// This initial contract is pinned to Xash3D FWGS
// feature/shallow-water-ripples-step1 at e4c85f3 (2026-12-02).

using GenericFunction = void (*)();

struct XashEngineFunctionsE4C85F3 {
    GenericFunction slots[159];
};

struct GoldSrcServerCallbacksV140 {
    GenericFunction slots[50];
};

struct GoldSrcNewServerCallbacksV1 {
    GenericFunction slots[5];
};

// Zero-based indices in the selected Xash3D engine function table.
inline constexpr std::size_t kCheckParmSlot = 157;
inline constexpr std::size_t kPEntityOfEntIndexAllEntitiesSlot = 158;

inline constexpr std::size_t kXashEngineFunctionCount = 159;
inline constexpr std::size_t kGoldSrcServerCallbackCount = 50;
inline constexpr std::size_t kGoldSrcNewServerCallbackCount = 5;

} // namespace hlsdk_rewrite::abi
