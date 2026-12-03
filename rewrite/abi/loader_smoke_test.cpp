#include "abi/engine_api.hpp"
#include "abi/layout_contract.hpp"
#include "abi/new_dll_api.hpp"
#include "abi/xash_engine_slots_e4c85f3.hpp"

#include <array>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <string>

#include <dlfcn.h>

namespace abi = hlsdk_rewrite::abi;

namespace {

using GiveFnptrsToDllFn = void (*)(const void*, void*);
using GetEntityAPIFn = int (*)(void*, int);
using GetEntityAPI2Fn = int (*)(void*, int*);
using GetNewDLLFunctionsFn = abi::GetNewDLLFunctionsFunction;
using GameInitFunction = void (*)();

struct ServerCallbackTableV140 {
    abi::GenericFunction slots[abi::kGoldSrcServerCallbackCount];
};

std::string g_last_print;
int g_print_calls = 0;
int g_time_calls = 0;
int g_precache_calls = 0;

void fake_server_print(const char* message) {
    ++g_print_calls;
    g_last_print = message ? message : "";
}

float fake_engine_time(void) {
    ++g_time_calls;
    return 123.5f;
}

int fake_precache_model(const char* model_path) {
    ++g_precache_calls;
    return (model_path && std::string(model_path) == "models/test.mdl") ? 37 : -1;
}

abi::GenericFunction as_generic(abi::ServerPrintFunction function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

abi::GenericFunction as_generic(abi::EngineTimeFunction function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

abi::GenericFunction as_generic(abi::PrecacheModelFunction function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

bool check_symbol(void* handle, const char* name, void** output) {
    dlerror();
    void* symbol = dlsym(handle, name);
    const char* error = dlerror();
    if (error || !symbol) {
        std::cerr << "MISSING export: " << name;
        if (error) {
            std::cerr << " (" << error << ")";
        }
        std::cerr << '\n';
        return false;
    }

    std::cout << "OK export: " << name << '\n';
    *output = symbol;
    return true;
}

bool all_callback_slots_after_game_init_are_null(
    const ServerCallbackTableV140& table) {
    for (std::size_t i = 1; i < abi::kGoldSrcServerCallbackCount; ++i) {
        if (table.slots[i] != nullptr) {
            std::cerr << "Unexpected non-null callback slot " << i << '\n';
            return false;
        }
    }
    return true;
}

bool all_callback_slots_null(const ServerCallbackTableV140& table) {
    for (std::size_t i = 0; i < abi::kGoldSrcServerCallbackCount; ++i) {
        if (table.slots[i] != nullptr) {
            std::cerr << "Callback slot " << i << " was not cleared\n";
            return false;
        }
    }
    return true;
}


bool all_new_callback_slots_after_on_free_are_null(
    const abi::GoldSrcNewServerCallbacksV1& table) {
    for (std::size_t i = 1; i < abi::kGoldSrcNewServerCallbackCount; ++i) {
        if (table.slots[i] != nullptr) {
            std::cerr << "Unexpected NEW_DLL_FUNCTIONS callback slot " << i << '\n';
            return false;
        }
    }
    return true;
}

bool all_new_callback_slots_null(
    const abi::GoldSrcNewServerCallbacksV1& table) {
    for (std::size_t i = 0; i < abi::kGoldSrcNewServerCallbackCount; ++i) {
        if (table.slots[i] != nullptr) {
            std::cerr << "NEW_DLL_FUNCTIONS callback slot " << i << " was not cleared\n";
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: " << argv[0] << " /path/to/hlsdk_server_abi_probe.so\n";
        return 2;
    }

    void* module = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!module) {
        std::cerr << "dlopen failed: " << dlerror() << '\n';
        return 1;
    }

    void* give_symbol = nullptr;
    void* legacy_symbol = nullptr;
    void* api2_symbol = nullptr;
    void* new_api_symbol = nullptr;

    bool ok = true;
    ok = check_symbol(module, "GiveFnptrsToDll", &give_symbol) && ok;
    ok = check_symbol(module, "GetEntityAPI", &legacy_symbol) && ok;
    ok = check_symbol(module, "GetEntityAPI2", &api2_symbol) && ok;
    ok = check_symbol(module, "GetNewDLLFunctions", &new_api_symbol) && ok;

    if (!ok) {
        dlclose(module);
        return 1;
    }

    const auto give = reinterpret_cast<GiveFnptrsToDllFn>(give_symbol);
    const auto get_legacy = reinterpret_cast<GetEntityAPIFn>(legacy_symbol);
    const auto get_api2 = reinterpret_cast<GetEntityAPI2Fn>(api2_symbol);
    const auto get_new_api = reinterpret_cast<GetNewDLLFunctionsFn>(new_api_symbol);

    abi::XashEngineFunctionsE4C85F3 engine_functions{};
    engine_functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::ServerPrint)] =
        as_generic(&fake_server_print);
    engine_functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::Time)] =
        as_generic(&fake_engine_time);
    engine_functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::PrecacheModel)] =
        as_generic(&fake_precache_model);

    int dummy_global_variables = 0;
    give(&engine_functions, &dummy_global_variables);
    std::cout << "OK GiveFnptrsToDll retained the synthetic engine/global pointers\n";

    ServerCallbackTableV140 callbacks{};
    std::memset(&callbacks, 0xA5, sizeof(callbacks));

    int version = 140;
    if (get_api2(&callbacks, &version) != 1 || version != 140) {
        std::cerr << "GetEntityAPI2 rejected supported interface version 140\n";
        dlclose(module);
        return 1;
    }

    if (!callbacks.slots[0] ||
        !all_callback_slots_after_game_init_are_null(callbacks)) {
        std::cerr << "GetEntityAPI2 did not return only the GameInit probe callback\n";
        dlclose(module);
        return 1;
    }

    const auto game_init =
        reinterpret_cast<GameInitFunction>(callbacks.slots[0]);
    game_init();

    if (g_print_calls != 2 ||
        g_last_print != "Clean-room ABI probe: engine bridge OK" ||
        g_time_calls != 1 ||
        g_precache_calls != 1) {
        std::cerr << "GameInit did not dispatch all three typed engine services correctly\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GameInit invoked ServerPrint, Time and PrecacheModel through the typed adapter\n";

    std::memset(&callbacks, 0xA5, sizeof(callbacks));
    if (get_legacy(&callbacks, 140) != 1 ||
        callbacks.slots[0] == nullptr ||
        !all_callback_slots_after_game_init_are_null(callbacks)) {
        std::cerr << "GetEntityAPI failed its version-140 callback-table smoke test\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI accepted version 140 and returned the GameInit probe callback\n";

    version = 999;
    if (get_api2(&callbacks, &version) != 0 || version != 140) {
        std::cerr << "GetEntityAPI2 did not report supported version 140 on mismatch\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI2 reports supported version 140 on mismatch\n";

    if (get_api2(&callbacks, nullptr) != 0 ||
        get_api2(nullptr, &version) != 0) {
        std::cerr << "GetEntityAPI2 did not reject null arguments\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI2 rejects null arguments\n";

    std::memset(&callbacks, 0, sizeof(callbacks));
    if (get_legacy(&callbacks, 139) != 0 ||
        !all_callback_slots_null(callbacks)) {
        std::cerr << "GetEntityAPI did not reject an unsupported version safely\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI rejects unsupported versions\n";


    abi::GoldSrcNewServerCallbacksV1 new_callbacks{};
    std::memset(&new_callbacks, 0xA5, sizeof(new_callbacks));
    int new_version = abi::kNewDllFunctionsVersionV1;
    if (get_new_api(&new_callbacks, &new_version) != 1 ||
        new_version != abi::kNewDllFunctionsVersionV1 ||
        new_callbacks.slots[0] == nullptr ||
        !all_new_callback_slots_after_on_free_are_null(new_callbacks)) {
        std::cerr << "GetNewDLLFunctions did not return the v1 OnFree callback table\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetNewDLLFunctions negotiated version 1 and returned only OnFreeEntPrivateData\n";

    int private_payload = 0;
    abi::EdictE4C85F3 probe_edict{};
    probe_edict.free = 0;
    probe_edict.pvPrivateData = &private_payload;
    const auto on_free = reinterpret_cast<abi::OnFreeEntPrivateDataCallback>(
        new_callbacks.slots[0]);
    const int print_calls_before_on_free = g_print_calls;
    on_free(&probe_edict);
    if (g_print_calls != print_calls_before_on_free + 1 ||
        g_last_print != "Clean-room ABI probe: OnFreeEntPrivateData called") {
        std::cerr << "OnFreeEntPrivateData did not receive the synthetic private-data record\n";
        dlclose(module);
        return 1;
    }
    const int print_calls_before_null = g_print_calls;
    on_free(nullptr);
    abi::EdictE4C85F3 empty_private_data_edict{};
    on_free(&empty_private_data_edict);
    if (g_print_calls != print_calls_before_null) {
        std::cerr << "OnFreeEntPrivateData did not ignore null entity/private-data inputs\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK OnFreeEntPrivateData callback dispatches only for a non-null private-data record\n";

    std::memset(&new_callbacks, 0xA5, sizeof(new_callbacks));
    new_version = 999;
    if (get_new_api(&new_callbacks, &new_version) != 0 ||
        new_version != abi::kNewDllFunctionsVersionV1 ||
        !all_new_callback_slots_null(new_callbacks)) {
        std::cerr << "GetNewDLLFunctions did not report supported version 1 safely on mismatch\n";
        dlclose(module);
        return 1;
    }
    if (get_new_api(&new_callbacks, nullptr) != 0 ||
        get_new_api(nullptr, &new_version) != 0) {
        std::cerr << "GetNewDLLFunctions did not reject null arguments\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetNewDLLFunctions reports version mismatch and rejects null arguments\n";

    if (dlclose(module) != 0) {
        std::cerr << "dlclose failed: " << dlerror() << '\n';
        return 1;
    }

    std::cout << "Server module entry-point and typed engine bridge smoke test passed. "
                 "This does not verify live-engine gameplay or all callback signatures.\n";
    return 0;
}
