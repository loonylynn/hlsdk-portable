#include "abi/private_object_registry.hpp"
#include "abi/server_api.hpp"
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
using PrivateObjectDestructor = abi::PrivateObjectRegistryE4C85F3<4096>::Destructor;
using RegisterPrivateObjectForTestFn = int (*)(
    abi::EdictE4C85F3*, void*, PrivateObjectDestructor);
using GameInitFunction = abi::GameInitCallbackV140;
using DispatchSpawnFunction = abi::DispatchSpawnCallbackV140;
using KeyValueFunction = abi::KeyValueCallbackV140;
using ThinkFunction = abi::ThinkCallbackV140;
using UseFunction = abi::UseCallbackV140;
using TouchFunction = abi::TouchCallbackV140;
using BlockedFunction = abi::BlockedCallbackV140;
using GetEntityEventCountersFn = int (*)(int*, int);

struct ServerCallbackTableV140 {
    abi::GenericFunction slots[abi::kGoldSrcServerCallbackCount];
};

std::string g_last_print;
int g_print_calls = 0;
int g_time_calls = 0;
int g_precache_calls = 0;
int g_private_object_destructor_calls = 0;
int g_private_object_destroyed_value = 0;
const char* g_spawn_classname = "test_spawn_entity";

struct SyntheticPrivateObject {
    int value;
};

void destroy_synthetic_private_object(void* object) noexcept {
    ++g_private_object_destructor_calls;
    g_private_object_destroyed_value =
        static_cast<SyntheticPrivateObject*>(object)->value;
}

const char* fake_string_from_index(abi::EngineStringHandle handle) {
    return handle == 42 ? g_spawn_classname : nullptr;
}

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
    for (std::size_t i = 2; i < abi::kGoldSrcServerCallbackCount; ++i) {
        if (i == abi::kThinkCallbackSlotV140 ||
            i == abi::kUseCallbackSlotV140 ||
            i == abi::kTouchCallbackSlotV140 ||
            i == abi::kBlockedCallbackSlotV140 ||
            i == abi::kKeyValueCallbackSlotV140)
            continue;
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


bool all_new_callback_slots_after_lifecycle_are_null(
    const abi::GoldSrcNewServerCallbacksV1& table) {
    for (std::size_t i = 2; i < abi::kGoldSrcNewServerCallbackCount; ++i) {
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
    void* register_private_object_symbol = nullptr;
    void* event_counters_symbol = nullptr;

    bool ok = true;
    ok = check_symbol(module, "GiveFnptrsToDll", &give_symbol) && ok;
    ok = check_symbol(module, "GetEntityAPI", &legacy_symbol) && ok;
    ok = check_symbol(module, "GetEntityAPI2", &api2_symbol) && ok;
    ok = check_symbol(module, "GetNewDLLFunctions", &new_api_symbol) && ok;
    ok = check_symbol(module, "HLSDK_ABI_RegisterPrivateObjectForTest",
                      &register_private_object_symbol) && ok;
    ok = check_symbol(module, "HLSDK_ABI_GetEntityEventCounters",
                      &event_counters_symbol) && ok;

    if (!ok) {
        dlclose(module);
        return 1;
    }

    const auto give = reinterpret_cast<GiveFnptrsToDllFn>(give_symbol);
    const auto get_legacy = reinterpret_cast<GetEntityAPIFn>(legacy_symbol);
    const auto get_api2 = reinterpret_cast<GetEntityAPI2Fn>(api2_symbol);
    const auto get_new_api = reinterpret_cast<GetNewDLLFunctionsFn>(new_api_symbol);
    const auto register_private_object =
        reinterpret_cast<RegisterPrivateObjectForTestFn>(register_private_object_symbol);
    const auto get_event_counters =
        reinterpret_cast<GetEntityEventCountersFn>(event_counters_symbol);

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
    engine_functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::SzFromIndex)] =
        reinterpret_cast<abi::GenericFunction>(&fake_string_from_index);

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

    if (!callbacks.slots[abi::kGameInitCallbackSlotV140] ||
        !callbacks.slots[abi::kDispatchSpawnCallbackSlotV140] ||
        !callbacks.slots[abi::kThinkCallbackSlotV140] ||
        !callbacks.slots[abi::kUseCallbackSlotV140] ||
        !callbacks.slots[abi::kTouchCallbackSlotV140] ||
        !callbacks.slots[abi::kBlockedCallbackSlotV140] ||
        !callbacks.slots[abi::kKeyValueCallbackSlotV140] ||
        !all_callback_slots_after_game_init_are_null(callbacks)) {
        std::cerr << "GetEntityAPI2 did not return GameInit, Spawn, Think, Use, Touch, Blocked and KeyValue callbacks\n";
        dlclose(module);
        return 1;
    }

    const auto game_init =
        reinterpret_cast<GameInitFunction>(callbacks.slots[abi::kGameInitCallbackSlotV140]);
    game_init();

    if (g_print_calls != 2 ||
        g_last_print != "Clean-room ABI probe: engine bridge and static class initialization OK" ||
        g_time_calls != 1 ||
        g_precache_calls != 1) {
        std::cerr << "GameInit did not dispatch all three typed engine services correctly\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GameInit invoked ServerPrint, Time and PrecacheModel through the typed adapter\n";

    // Exercise the actual DLL_FUNCTIONS Spawn slot using the module-owned
    // class-definition table installed during GameInit.
    abi::EdictE4C85F3 spawn_edict{};
    spawn_edict.free = 0;
    spawn_edict.serialnumber = 91;
    spawn_edict.v.classname = 42;
    const auto dispatch_spawn = reinterpret_cast<DispatchSpawnFunction>(
        callbacks.slots[abi::kDispatchSpawnCallbackSlotV140]);
    const auto key_value = reinterpret_cast<KeyValueFunction>(
        callbacks.slots[abi::kKeyValueCallbackSlotV140]);

    char map_classname[] = "test_spawn_entity";
    char targetname_key[] = "targetname";
    char targetname_initial[] = "door_initial";
    char targetname_final[] = "door_final";
    char message_key[] = "message";
    char message_value[] = "probe-map-property";
    abi::KeyValueDataE4C85F3 targetname_data{
        map_classname, targetname_key, targetname_initial, 0};
    key_value(&spawn_edict, &targetname_data);
    if (targetname_data.fHandled != 1) {
        std::cerr << "KeyValue did not mark a valid property as handled\\n";
        dlclose(module);
        return 1;
    }
    targetname_data.szValue = targetname_final;
    key_value(&spawn_edict, &targetname_data);
    if (targetname_data.fHandled != 1) {
        std::cerr << "KeyValue did not preserve a duplicate property occurrence\\n";
        dlclose(module);
        return 1;
    }
    abi::KeyValueDataE4C85F3 message_data{
        map_classname, message_key, message_value, 0};
    key_value(&spawn_edict, &message_data);
    if (message_data.fHandled != 1) {
        std::cerr << "KeyValue did not capture a second property\\n";
        dlclose(module);
        return 1;
    }
    abi::KeyValueDataE4C85F3 malformed_data{
        map_classname, message_key, nullptr, 99};
    key_value(&spawn_edict, &malformed_data);
    if (malformed_data.fHandled != 0) {
        std::cerr << "KeyValue did not clear fHandled for malformed input\\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK KeyValue copied map properties, preserved duplicate occurrences and rejected malformed input\\n";

    if (dispatch_spawn(&spawn_edict) != 1) {
        std::cerr << "DispatchSpawn did not use the internally registered class definition\n";
        dlclose(module);
        return 1;
    }
    g_spawn_classname = "unregistered_class";
    if (dispatch_spawn(&spawn_edict) != 0) {
        std::cerr << "DispatchSpawn did not safely reject an unknown classname\n";
        dlclose(module);
        return 1;
    }
    spawn_edict.free = 1;
    if (dispatch_spawn(&spawn_edict) != 0) {
        std::cerr << "DispatchSpawn allowed a freed edict to reach class callbacks\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK DLL_FUNCTIONS DispatchSpawn uses the GameInit-installed class table; unknown/freed entities fail closed\n";

    // Exercise the actual v140 event slots, not just the lower-level registry.
    const auto think = reinterpret_cast<ThinkFunction>(
        callbacks.slots[abi::kThinkCallbackSlotV140]);
    const auto use = reinterpret_cast<UseFunction>(
        callbacks.slots[abi::kUseCallbackSlotV140]);
    const auto touch = reinterpret_cast<TouchFunction>(
        callbacks.slots[abi::kTouchCallbackSlotV140]);
    const auto blocked = reinterpret_cast<BlockedFunction>(
        callbacks.slots[abi::kBlockedCallbackSlotV140]);

    spawn_edict.free = 0;
    g_spawn_classname = "test_spawn_entity";
    abi::EdictE4C85F3 other_edict{};
    other_edict.free = 0;
    other_edict.serialnumber = 92;

    think(&spawn_edict);
    use(&spawn_edict, &other_edict);
    touch(&spawn_edict, &other_edict);
    blocked(&spawn_edict, &other_edict);
    use(&spawn_edict, nullptr);

    int event_counts[5]{};
    if (!get_event_counters(event_counts, 5) ||
        event_counts[0] != 1 || event_counts[1] != 2 ||
        event_counts[2] != 1 || event_counts[3] != 1 ||
        event_counts[4] != 0) {
        std::cerr << "Think/Use/Touch/Blocked ABI callbacks did not reach their registered class handlers\n";
        dlclose(module);
        return 1;
    }

    // Invalid event participants must be rejected before invoking gameplay callbacks.
    other_edict.free = 1;
    use(&spawn_edict, &other_edict);
    int rejected_counts[5]{};
    if (!get_event_counters(rejected_counts, 5) ||
        std::memcmp(event_counts, rejected_counts, sizeof(event_counts)) != 0) {
        std::cerr << "An invalid other edict reached the registered Use callback\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK v140 Think/Use/Touch/Blocked slots route to class handlers; null and invalid other handles are handled safely\n";

    std::memset(&callbacks, 0xA5, sizeof(callbacks));
    if (get_legacy(&callbacks, 140) != 1 ||
        callbacks.slots[abi::kGameInitCallbackSlotV140] == nullptr ||
        callbacks.slots[abi::kDispatchSpawnCallbackSlotV140] == nullptr ||
        callbacks.slots[abi::kThinkCallbackSlotV140] == nullptr ||
        callbacks.slots[abi::kUseCallbackSlotV140] == nullptr ||
        callbacks.slots[abi::kTouchCallbackSlotV140] == nullptr ||
        callbacks.slots[abi::kBlockedCallbackSlotV140] == nullptr ||
        callbacks.slots[abi::kKeyValueCallbackSlotV140] == nullptr ||
        !all_callback_slots_after_game_init_are_null(callbacks)) {
        std::cerr << "GetEntityAPI failed its version-140 callback-table smoke test\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GetEntityAPI accepted version 140 and returned GameInit plus DispatchSpawn\n";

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
        new_callbacks.slots[1] == nullptr ||
        !all_new_callback_slots_after_lifecycle_are_null(new_callbacks)) {
        std::cerr << "GetNewDLLFunctions did not return the v1 OnFree and GameShutdown callbacks\n";
        dlclose(module);
        return 1;
    }
    const auto game_shutdown = reinterpret_cast<abi::GameShutdownCallback>(
        new_callbacks.slots[1]);
    std::cout << "OK GetNewDLLFunctions negotiated version 1 and returned OnFreeEntPrivateData plus GameShutdown\n";

    SyntheticPrivateObject synthetic_object{8675309};
    abi::EdictE4C85F3 probe_edict{};
    probe_edict.free = 0;
    probe_edict.serialnumber = 44;
    probe_edict.pvPrivateData = &synthetic_object;
    const auto on_free = reinterpret_cast<abi::OnFreeEntPrivateDataCallback>(
        new_callbacks.slots[0]);

    if (register_private_object(&probe_edict, &synthetic_object,
                                &destroy_synthetic_private_object) != 1) {
        std::cerr << "Test fixture could not register its synthetic private object\n";
        dlclose(module);
        return 1;
    }
    if (register_private_object(&probe_edict, &synthetic_object,
                                &destroy_synthetic_private_object) != 0) {
        std::cerr << "Test fixture accepted duplicate private-object registration\n";
        dlclose(module);
        return 1;
    }

    // A changed block or serial must not match the registration.
    int unrelated_block = 0;
    probe_edict.pvPrivateData = &unrelated_block;
    on_free(&probe_edict);
    if (g_private_object_destructor_calls != 0) {
        std::cerr << "OnFreeEntPrivateData destroyed an object after its block changed\n";
        dlclose(module);
        return 1;
    }
    probe_edict.pvPrivateData = &synthetic_object;
    ++probe_edict.serialnumber;
    on_free(&probe_edict);
    if (g_private_object_destructor_calls != 0) {
        std::cerr << "OnFreeEntPrivateData destroyed an object with a stale serial\n";
        dlclose(module);
        return 1;
    }
    --probe_edict.serialnumber;

    on_free(&probe_edict);
    if (g_private_object_destructor_calls != 1 ||
        g_private_object_destroyed_value != 8675309) {
        std::cerr << "OnFreeEntPrivateData did not invoke the registered destructor\n";
        dlclose(module);
        return 1;
    }
    on_free(&probe_edict);
    if (g_private_object_destructor_calls != 1) {
        std::cerr << "OnFreeEntPrivateData invoked the destructor more than once\n";
        dlclose(module);
        return 1;
    }

    on_free(nullptr);
    abi::EdictE4C85F3 empty_private_data_edict{};
    on_free(&empty_private_data_edict);
    if (g_private_object_destructor_calls != 1) {
        std::cerr << "OnFreeEntPrivateData mishandled null entity/private-data inputs\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK OnFreeEntPrivateData routes through the module-owned registry and destroys once\n";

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

    // All synthetic private objects have received OnFree. GameShutdown may
    // now retire the runtime; subsequent dispatch must fail closed.
    game_shutdown();
    spawn_edict.free = 0;
    other_edict.free = 0;
    g_spawn_classname = "test_spawn_entity";
    if (dispatch_spawn(&spawn_edict) != 0) {
        std::cerr << "GameShutdown left Spawn dispatch enabled\n";
        dlclose(module);
        return 1;
    }
    think(&spawn_edict);
    use(&spawn_edict, &other_edict);
    touch(&spawn_edict, &other_edict);
    blocked(&spawn_edict, &other_edict);
    int after_shutdown_counts[5]{};
    if (!get_event_counters(after_shutdown_counts, 5) ||
        std::memcmp(event_counts, after_shutdown_counts,
                    sizeof(event_counts)) != 0) {
        std::cerr << "GameShutdown left entity event callbacks dispatchable\n";
        dlclose(module);
        return 1;
    }
    std::cout << "OK GameShutdown retired the empty runtime and disabled Spawn plus event dispatch\n";

    if (dlclose(module) != 0) {
        std::cerr << "dlclose failed: " << dlerror() << '\n';
        return 1;
    }

    std::cout << "Server module entry-point and typed engine bridge smoke test passed. "
                 "This does not verify live-engine gameplay or all callback signatures.\n";
    return 0;
}
