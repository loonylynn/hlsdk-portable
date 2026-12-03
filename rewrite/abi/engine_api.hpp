#pragma once

#include "abi/layout_contract.hpp"
#include "abi/xash_engine_slots_e4c85f3.hpp"

#include <cstddef>

namespace hlsdk_rewrite::abi {

// Minimal function-pointer types for the first independently specified
// engine-service slice. These declarations intentionally avoid importing
// engine/eiface.h or any legacy SDK header.
using ServerPrintFunction = void (*)(const char* message);
using EngineTimeFunction = float (*)(void);
using PrecacheModelFunction = int (*)(const char* model_path);

static_assert(sizeof(ServerPrintFunction) == sizeof(GenericFunction),
    "ServerPrint function pointers must match the engine table slot width.");
static_assert(sizeof(EngineTimeFunction) == sizeof(GenericFunction),
    "Time function pointers must match the engine table slot width.");
static_assert(sizeof(PrecacheModelFunction) == sizeof(GenericFunction),
    "PrecacheModel function pointers must match the engine table slot width.");

class EngineApiE4C85F3 final {
public:
    explicit EngineApiE4C85F3(
        const XashEngineFunctionsE4C85F3* functions) noexcept
        : functions_(functions) {}

    bool server_print(const char* message) const noexcept {
        if (!message) {
            return false;
        }

        const auto function = get<ServerPrintFunction>(
            XashEngineSlotE4C85F3::ServerPrint);
        if (!function) {
            return false;
        }

        function(message);
        return true;
    }

    bool engine_time(float& output) const noexcept {
        const auto function = get<EngineTimeFunction>(
            XashEngineSlotE4C85F3::Time);
        if (!function) {
            return false;
        }

        output = function();
        return true;
    }

    bool precache_model(const char* model_path, int& output) const noexcept {
        if (!model_path) {
            return false;
        }

        const auto function = get<PrecacheModelFunction>(
            XashEngineSlotE4C85F3::PrecacheModel);
        if (!function) {
            return false;
        }

        output = function(model_path);
        return true;
    }

    bool valid() const noexcept {
        return functions_ != nullptr;
    }

private:
    template <typename Function>
    Function get(XashEngineSlotE4C85F3 slot) const noexcept {
        static_assert(sizeof(Function) == sizeof(GenericFunction),
            "Typed engine function pointer must match generic slot width.");

        if (!functions_) {
            return nullptr;
        }

        const auto index = static_cast<std::size_t>(slot);
        if (index >= kXashEngineFunctionCount) {
            return nullptr;
        }

        const GenericFunction raw = functions_->slots[index];
        if (!raw) {
            return nullptr;
        }

        // Function-pointer reinterpretation is an explicit platform ABI
        // operation. It is only used for the pinned Xash3D i386 interface
        // after the exact signature for this slot has been reviewed.
        return reinterpret_cast<Function>(raw);
    }

    const XashEngineFunctionsE4C85F3* functions_;
};

} // namespace hlsdk_rewrite::abi
