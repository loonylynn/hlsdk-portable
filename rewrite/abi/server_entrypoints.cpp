#include "abi/engine_api.hpp"
#include "abi/layout_contract.hpp"
#include "abi/new_dll_api.hpp"
#include "abi/entity_runtime.hpp"
#include "abi/server_api.hpp"

#include <cstddef>
#include <cstring>

namespace {

using ServerCallback = hlsdk_rewrite::abi::GenericFunction;
using EngineApi = hlsdk_rewrite::abi::EngineApiE4C85F3;

struct ServerCallbackTableV140 {
    ServerCallback slots[hlsdk_rewrite::abi::kGoldSrcServerCallbackCount];
};

static_assert(sizeof(ServerCallbackTableV140) == 50u * sizeof(ServerCallback),
    "The server callback table must occupy exactly 50 function-pointer slots.");

const hlsdk_rewrite::abi::XashEngineFunctionsE4C85F3* g_engine_functions = nullptr;
void* g_global_variables = nullptr;

// One module-owned composition root. Every capacity below is an ABI-probe
// fixture value, including 64 pending entities and 32 properties per entity.
// A production table must size these from the chosen engine/map requirements.
using EntityRuntime =
    hlsdk_rewrite::abi::EntityRuntimeE4C85F3<4096, 64, 64, 32, 64, 64, 256>;
EntityRuntime g_entity_runtime{};

using EntityClassDefinition =
    hlsdk_rewrite::abi::EntityClassDefinitionE4C85F3;

// The ABI probe owns a fixed class-definition table with module-duration
// callback context. The eventual game module will use the same initialization
// path with its actual entity classes; this synthetic class is test-only.
int g_probe_entity_context = 0xB12;
bool ProbeEntityConstruct(
    hlsdk_rewrite::abi::EntityHandleE4C85F3 handle, void* context) noexcept {
    return handle.edict != nullptr && handle.edict->free == 0 &&
        handle.edict->serialnumber == handle.serial &&
        context == &g_probe_entity_context &&
        *static_cast<int*>(context) == 0xB12;
}

bool ProbeEntitySpawn(
    hlsdk_rewrite::abi::EntityHandleE4C85F3 handle, void* context) noexcept {
    if (!handle.edict || context != &g_probe_entity_context ||
        *static_cast<int*>(context) != 0xB12)
        return false;
    const char* targetname = nullptr;
    const char* message = nullptr;
    return g_entity_runtime.key_values().get(handle, "targetname", targetname) &&
        targetname && std::strcmp(targetname, "door_final") == 0 &&
        g_entity_runtime.key_values().get(handle, "message", message) &&
        message && std::strcmp(message, "probe-map-property") == 0;
}

struct ProbeEventCounters {
    int think = 0;
    int use = 0;
    int touch = 0;
    int blocked = 0;
    int errors = 0;
};

ProbeEventCounters g_probe_event_counters{};

bool valid_probe_event_handle(
    hlsdk_rewrite::abi::EntityHandleE4C85F3 handle,
    void* context) noexcept {
    return handle.edict != nullptr && context == &g_probe_entity_context &&
        *static_cast<int*>(context) == 0xB12;
}

void ProbeEntityThink(
    hlsdk_rewrite::abi::EntityHandleE4C85F3 handle, void* context) noexcept {
    if (!valid_probe_event_handle(handle, context)) {
        ++g_probe_event_counters.errors;
        return;
    }
    ++g_probe_event_counters.think;
}

void ProbeEntityUse(
    hlsdk_rewrite::abi::EntityHandleE4C85F3 handle,
    hlsdk_rewrite::abi::EntityHandleE4C85F3 other, void* context) noexcept {
    if (!valid_probe_event_handle(handle, context) ||
        (other.edict && (other.edict->free != 0 ||
                         other.edict->serialnumber != other.serial))) {
        ++g_probe_event_counters.errors;
        return;
    }
    ++g_probe_event_counters.use;
}

void ProbeEntityTouch(
    hlsdk_rewrite::abi::EntityHandleE4C85F3 handle,
    hlsdk_rewrite::abi::EntityHandleE4C85F3 other, void* context) noexcept {
    if (!valid_probe_event_handle(handle, context) ||
        (other.edict && (other.edict->free != 0 ||
                         other.edict->serialnumber != other.serial))) {
        ++g_probe_event_counters.errors;
        return;
    }
    ++g_probe_event_counters.touch;
}

void ProbeEntityBlocked(
    hlsdk_rewrite::abi::EntityHandleE4C85F3 handle,
    hlsdk_rewrite::abi::EntityHandleE4C85F3 other, void* context) noexcept {
    if (!valid_probe_event_handle(handle, context) ||
        (other.edict && (other.edict->free != 0 ||
                         other.edict->serialnumber != other.serial))) {
        ++g_probe_event_counters.errors;
        return;
    }
    ++g_probe_event_counters.blocked;
}

const EntityClassDefinition g_probe_class_definitions[] = {
    {"test_spawn_entity", &ProbeEntityConstruct, &ProbeEntitySpawn,
     &g_probe_entity_context, &ProbeEntityThink, &ProbeEntityUse,
     &ProbeEntityTouch, &ProbeEntityBlocked}
};

// This callback exists only to test the module -> callback -> engine adapter
// path. It is not a gameplay implementation.
void ProbeGameInit() noexcept {
    const EngineApi engine(g_engine_functions);

    float current_time = 0.0f;
    int test_model_index = -1;

    const bool printed = engine.server_print(
        "Clean-room ABI probe: GameInit entered");
    const bool got_time = engine.engine_time(current_time);
    const bool precached = engine.precache_model(
        "models/test.mdl", test_model_index);

    const bool classes_initialized =
        g_entity_runtime.initialize_classes(
            g_probe_class_definitions,
            sizeof(g_probe_class_definitions) /
                sizeof(g_probe_class_definitions[0])) ==
        hlsdk_rewrite::abi::EntityRuntimeClassInitResultE4C85F3::Initialized;

    if (printed && got_time && precached && classes_initialized &&
        current_time == 123.5f && test_model_index == 37) {
        engine.server_print(
            "Clean-room ABI probe: engine bridge and static class initialization OK");
    } else {
        engine.server_print(
            "Clean-room ABI probe: engine bridge or static class initialization FAILED");
    }
}

int ProbeDispatchSpawn(
    hlsdk_rewrite::abi::EdictE4C85F3* edict) noexcept {
    using hlsdk_rewrite::abi::EntityDispatchResultE4C85F3;
    return g_entity_runtime.dispatch_spawn(edict) ==
        EntityDispatchResultE4C85F3::Dispatched ? 1 : 0;
}

void ProbeThink(hlsdk_rewrite::abi::EdictE4C85F3* edict) noexcept {
    (void)g_entity_runtime.dispatch_think(edict);
}

void ProbeUse(hlsdk_rewrite::abi::EdictE4C85F3* used,
              hlsdk_rewrite::abi::EdictE4C85F3* other) noexcept {
    (void)g_entity_runtime.dispatch_use(used, other);
}

void ProbeTouch(hlsdk_rewrite::abi::EdictE4C85F3* touched,
                hlsdk_rewrite::abi::EdictE4C85F3* other) noexcept {
    (void)g_entity_runtime.dispatch_touch(touched, other);
}

void ProbeBlocked(hlsdk_rewrite::abi::EdictE4C85F3* blocked,
                  hlsdk_rewrite::abi::EdictE4C85F3* other) noexcept {
    (void)g_entity_runtime.dispatch_blocked(blocked, other);
}

void ProbeKeyValue(
    hlsdk_rewrite::abi::EdictE4C85F3* edict,
    hlsdk_rewrite::abi::KeyValueDataE4C85F3* data) noexcept {
    (void)g_entity_runtime.capture_key_value(edict, data);
}

void ProbeOnFreeEntPrivateData(
    hlsdk_rewrite::abi::EdictE4C85F3* edict) noexcept {
    // This now exercises the same registry dispatch required by the future
    // module adapter. The registry never frees engine-owned private memory.
    (void)g_entity_runtime.on_free_private_data(edict);
}

void ProbeGameShutdown() noexcept {
    // The runtime refuses shutdown while any engine-owned object is still
    // registered. Xash must deliver OnFreeEntPrivateData before this callback.
    (void)g_entity_runtime.shutdown();
}

void initialize_callback_table(void* function_table) noexcept {
    if (!function_table) {
        return;
    }

    auto* table = static_cast<ServerCallbackTableV140*>(function_table);
    std::memset(table, 0, sizeof(*table));
    table->slots[hlsdk_rewrite::abi::kGameInitCallbackSlotV140] =
        reinterpret_cast<ServerCallback>(static_cast<hlsdk_rewrite::abi::GameInitCallbackV140>(&ProbeGameInit));
    table->slots[hlsdk_rewrite::abi::kDispatchSpawnCallbackSlotV140] =
        reinterpret_cast<ServerCallback>(static_cast<hlsdk_rewrite::abi::DispatchSpawnCallbackV140>(&ProbeDispatchSpawn));
    table->slots[hlsdk_rewrite::abi::kThinkCallbackSlotV140] =
        reinterpret_cast<ServerCallback>(static_cast<hlsdk_rewrite::abi::ThinkCallbackV140>(&ProbeThink));
    table->slots[hlsdk_rewrite::abi::kUseCallbackSlotV140] =
        reinterpret_cast<ServerCallback>(static_cast<hlsdk_rewrite::abi::UseCallbackV140>(&ProbeUse));
    table->slots[hlsdk_rewrite::abi::kTouchCallbackSlotV140] =
        reinterpret_cast<ServerCallback>(static_cast<hlsdk_rewrite::abi::TouchCallbackV140>(&ProbeTouch));
    table->slots[hlsdk_rewrite::abi::kBlockedCallbackSlotV140] =
        reinterpret_cast<ServerCallback>(static_cast<hlsdk_rewrite::abi::BlockedCallbackV140>(&ProbeBlocked));
    table->slots[hlsdk_rewrite::abi::kKeyValueCallbackSlotV140] =
        reinterpret_cast<ServerCallback>(static_cast<hlsdk_rewrite::abi::KeyValueCallbackV140>(&ProbeKeyValue));
}

} // namespace

#if defined(_WIN32)
#define HLSDK_ABI_EXPORT __declspec(dllexport)
#else
#define HLSDK_ABI_EXPORT __attribute__((visibility("default")))
#endif

// This module remains an ABI test fixture. It retains the received engine
// table and exposes synthetic GameInit and OnFreeEntPrivateData callbacks.
extern "C" HLSDK_ABI_EXPORT
void GiveFnptrsToDll(const void* engine_functions, void* global_variables) noexcept {
    g_engine_functions =
        static_cast<const hlsdk_rewrite::abi::XashEngineFunctionsE4C85F3*>(
            engine_functions);
    g_entity_runtime.bind_engine(g_engine_functions);
    g_global_variables = global_variables;
}

extern "C" HLSDK_ABI_EXPORT
int GetEntityAPI(void* function_table, int interface_version) noexcept {
    if (!function_table || interface_version != 140) {
        return 0;
    }

    initialize_callback_table(function_table);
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

    initialize_callback_table(function_table);
    return 1;
}

extern "C" HLSDK_ABI_EXPORT
int GetNewDLLFunctions(
    hlsdk_rewrite::abi::GoldSrcNewServerCallbacksV1* function_table,
    int* interface_version) noexcept {
    using namespace hlsdk_rewrite::abi;
    if (!function_table || !interface_version) {
        return 0;
    }

    std::memset(function_table, 0, sizeof(*function_table));
    if (*interface_version != kNewDllFunctionsVersionV1) {
        *interface_version = kNewDllFunctionsVersionV1;
        return 0;
    }

    function_table->slots[0] =
        reinterpret_cast<GenericFunction>(
            static_cast<OnFreeEntPrivateDataCallback>(
                &ProbeOnFreeEntPrivateData));
    function_table->slots[1] =
        reinterpret_cast<GenericFunction>(
            static_cast<GameShutdownCallback>(&ProbeGameShutdown));
    return 1;
}


// Test-only registration seam. Production gameplay code will use an internal
// typed construction/registration path; this export exists solely so the
// dlopen smoke test can register a synthetic object and exercise the real
// NEW_DLL_FUNCTIONS callback through the module boundary.
extern "C" HLSDK_ABI_EXPORT
int HLSDK_ABI_GetEntityEventCounters(int* output, int count) noexcept {
    if (!output || count < 5) return 0;
    output[0] = g_probe_event_counters.think;
    output[1] = g_probe_event_counters.use;
    output[2] = g_probe_event_counters.touch;
    output[3] = g_probe_event_counters.blocked;
    output[4] = g_probe_event_counters.errors;
    return 1;
}

// Test-only registration seam. Production gameplay code will use an internal
// typed construction/registration path; this export exists solely so the
// dlopen smoke test can register a synthetic object and exercise the real
// NEW_DLL_FUNCTIONS callback through the module boundary.
extern "C" HLSDK_ABI_EXPORT
int HLSDK_ABI_RegisterPrivateObjectForTest(
    hlsdk_rewrite::abi::EdictE4C85F3* edict,
    void* object,
    hlsdk_rewrite::abi::PrivateObjectRegistryE4C85F3<4096>::Destructor destructor) noexcept {
    using namespace hlsdk_rewrite::abi;
    if (!edict || edict->free != 0 || !edict->pvPrivateData ||
        edict->pvPrivateData != object || !destructor)
        return 0;

    const EntityHandleE4C85F3 handle{edict, edict->serialnumber};
    return g_entity_runtime.private_objects().register_object(
        handle, edict->pvPrivateData, object, destructor) ? 1 : 0;
}


