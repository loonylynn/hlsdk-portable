#include "abi/layout_contract.hpp"

#include <cstddef>
#include <cstring>

namespace {

using ServerCallback = hlsdk_rewrite::abi::GenericFunction;

struct ServerCallbackTableV140 {
    ServerCallback slots[hlsdk_rewrite::abi::kGoldSrcServerCallbackCount];
};

static_assert(sizeof(ServerCallbackTableV140) == 50u * sizeof(ServerCallback),
    "The server callback table must occupy exactly 50 function-pointer slots.");

const void* g_engine_functions = nullptr;
void* g_global_variables = nullptr;

} // namespace

#if defined(_WIN32)
#define HLSDK_ABI_EXPORT __declspec(dllexport)
#else
#define HLSDK_ABI_EXPORT __attribute__((visibility("default")))
#endif

// This is an ABI-only probe. It deliberately does not invoke engine functions
// or implement gameplay callbacks.
extern "C" HLSDK_ABI_EXPORT
void GiveFnptrsToDll(const void* engine_functions, void* global_variables) noexcept {
    g_engine_functions = engine_functions;
    g_global_variables = global_variables;
}

extern "C" HLSDK_ABI_EXPORT
int GetEntityAPI(void* function_table, int interface_version) noexcept {
    if (!function_table || interface_version != 140) {
        return 0;
    }

    std::memset(function_table, 0, sizeof(ServerCallbackTableV140));
    return 1;
}

extern "C" HLSDK_ABI_EXPORT
int GetEntityAPI2(void* function_table, int* interface_version) noexcept {
    if (!function_table || !interface_version) {
        return 0;
    }

    if (*interface_version != 140) {
        *interface_version = 140;
        return 0;
    }

    std::memset(function_table, 0, sizeof(ServerCallbackTableV140));
    return 1;
}
