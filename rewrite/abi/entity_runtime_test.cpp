#include "abi/entity_runtime.hpp"

#include <cstddef>
#include <cstring>
#include <iostream>
#include <new>

namespace abi = hlsdk_rewrite::abi;

namespace {
using Runtime = abi::EntityRuntimeE4C85F3<8, 2>;

abi::EdictE4C85F3 g_edict{};
alignas(std::max_align_t) unsigned char g_private_block[128]{};
Runtime* g_runtime = nullptr;
int g_allocations = 0;
int g_frees = 0;

void* fake_private_alloc(abi::EdictE4C85F3* edict, long size) {
    if (edict != &g_edict || size <= 0 ||
        static_cast<std::size_t>(size) > sizeof(g_private_block) ||
        edict->pvPrivateData != nullptr)
        return nullptr;
    ++g_allocations;
    edict->pvPrivateData = g_private_block;
    return g_private_block;
}

void fake_private_free(abi::EdictE4C85F3* edict) {
    if (edict != &g_edict) return;
    ++g_frees;
    if (g_runtime) (void)g_runtime->on_free_private_data(edict);
    edict->pvPrivateData = nullptr;
}

const char* fake_string_from_index(abi::EngineStringHandle handle) {
    return handle == 42 ? "runtime_test_entity" : nullptr;
}

template <typename F>
abi::GenericFunction generic(F function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

struct Counters {
    int constructed = 0;
    int destroyed = 0;
    int spawned = 0;
};

struct TestEntityRoot {
    TestEntityRoot(int value, Counters* counters) noexcept
        : value(value), counters(counters) {
        ++counters->constructed;
    }
    ~TestEntityRoot() noexcept { ++counters->destroyed; }
    int value;
    Counters* counters;
};

using EntityFactory = abi::EntityObjectFactoryE4C85F3<TestEntityRoot, 8>;

struct ClassContext {
    EntityFactory factory;
    Runtime* runtime;
    Counters* counters;

    ClassContext(Runtime& owner, Counters& counts) noexcept
        : factory(owner.factory<TestEntityRoot>()), runtime(&owner),
          counters(&counts) {}
};

bool construct_entity(abi::EntityHandleE4C85F3 handle, void* opaque) noexcept {
    auto* context = static_cast<ClassContext*>(opaque);
    if (!context || !context->counters) return false;
    return context->factory.construct(handle, 20261203, context->counters) != nullptr;
}

bool spawn_entity(abi::EntityHandleE4C85F3 handle, void* opaque) noexcept {
    auto* context = static_cast<ClassContext*>(opaque);
    if (!context || !context->counters) return false;
    TestEntityRoot* root = context->factory.get(handle);
    const char* map_value = nullptr;
    if (!context->runtime || !root || root->value != 20261203 ||
        root->counters != context->counters ||
        context->runtime->property_reader(handle).string("targetname", map_value) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed ||
        !map_value || std::strcmp(map_value, "door_runtime_updated") != 0)
        return false;
    ++context->counters->spawned;
    return true;
}

bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
} // namespace

int main() {
    Runtime runtime;
    g_runtime = &runtime;
    Counters counters{};
    // This context remains alive through runtime shutdown. The runtime copies
    // the descriptor metadata but deliberately does not own callback contexts.
    ClassContext context(runtime, counters);
    const Runtime::ClassDefinition definitions[] = {
        {"runtime_test_entity", &construct_entity, &spawn_entity, &context}
    };
    const Runtime::ClassDefinition duplicate_definitions[] = {
        {"duplicate_entity", &construct_entity, &spawn_entity, &context},
        {"duplicate_entity", &construct_entity, &spawn_entity, &context}
    };

    if (runtime.initialized() ||
        runtime.dispatch_spawn(&g_edict) !=
            abi::EntityDispatchResultE4C85F3::MissingClassnameService)
        return fail("runtime accepted dispatch before receiving the engine table") ? 0 : 1;

    if (runtime.initialize_classes(definitions, 1) !=
            abi::EntityRuntimeClassInitResultE4C85F3::EngineNotBound ||
        runtime.classes().size() != 0 || runtime.classes_initialized())
        return fail("runtime accepted class initialization before engine binding") ? 0 : 1;

    abi::XashEngineFunctionsE4C85F3 functions{};
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::PvAllocEntPrivateData)] =
        generic(&fake_private_alloc);
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::FreeEntPrivateData)] =
        generic(&fake_private_free);
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::SzFromIndex)] =
        generic(&fake_string_from_index);
    runtime.bind_engine(&functions);

    g_edict = {};
    g_edict.free = 0;
    g_edict.serialnumber = 512;
    g_edict.v.classname = 42;

    if (runtime.dispatch_spawn(&g_edict) !=
            abi::EntityDispatchResultE4C85F3::ClassesNotInitialized)
        return fail("runtime dispatched entities before class initialization") ? 0 : 1;

    abi::KeyValueDataE4C85F3 pre_init_property{
        const_cast<char*>("runtime_test_entity"),
        const_cast<char*>("targetname"),
        const_cast<char*>("too_early"),
        77
    };
    if (runtime.capture_key_value(&g_edict, &pre_init_property) !=
            abi::EntityKeyValueCaptureResultE4C85F3::ClassesNotInitialized ||
        pre_init_property.fHandled != 0)
        return fail("runtime accepted KeyValue data before GameInit class setup") ? 0 : 1;

    if (runtime.initialize_classes(duplicate_definitions, 2) !=
            abi::EntityRuntimeClassInitResultE4C85F3::DuplicateClassname ||
        runtime.classes().size() != 0 || runtime.classes().is_sealed())
        return fail("failed class initialization left a partial registry behind") ? 0 : 1;

    if (runtime.initialize_classes(definitions, 1) !=
            abi::EntityRuntimeClassInitResultE4C85F3::Initialized ||
        !runtime.classes_initialized() || !runtime.classes().is_sealed() ||
        runtime.classes().size() != 1)
        return fail("runtime failed to atomically initialize its class definition set") ? 0 : 1;

    if (runtime.initialize_classes(definitions, 1) !=
            abi::EntityRuntimeClassInitResultE4C85F3::AlreadyInitialized ||
        runtime.classes().size() != 1)
        return fail("runtime accepted a second class initialization pass") ? 0 : 1;

    abi::KeyValueDataE4C85F3 map_property{
        const_cast<char*>("runtime_test_entity"),
        const_cast<char*>("targetname"),
        const_cast<char*>("door_runtime"),
        0
    };
    if (runtime.capture_key_value(&g_edict, &map_property) !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        map_property.fHandled != 1)
        return fail("runtime did not capture a map property before Spawn") ? 0 : 1;

    map_property.szValue = const_cast<char*>("door_runtime_updated");
    if (runtime.capture_key_value(&g_edict, &map_property) !=
            abi::EntityKeyValueCaptureResultE4C85F3::DuplicateCaptured ||
        map_property.fHandled != 1)
        return fail("runtime did not preserve duplicate map properties") ? 0 : 1;

    if (runtime.dispatch_spawn(&g_edict) !=
        abi::EntityDispatchResultE4C85F3::Dispatched)
        return fail("runtime did not dispatch through its owned lifecycle/class/factory services") ? 0 : 1;

    const auto handle = runtime.lifecycle().capture(&g_edict);
    TestEntityRoot* root = context.factory.get(handle);
    if (!runtime.initialized() || !root || root->value != 20261203 ||
        counters.constructed != 1 || counters.spawned != 1 ||
        counters.destroyed != 0 || runtime.live_object_count() != 1 ||
        runtime.key_values().contains(handle) ||
        g_allocations != 1)
        return fail("runtime did not retain and expose the registered typed root") ? 0 : 1;

    // Shutdown must refuse to discard a live destructor registration.
    if (runtime.shutdown() || !runtime.initialized() ||
        runtime.classes().size() != 1 || !runtime.classes_initialized())
        return fail("runtime shut down while an engine-owned C++ object was still live") ? 0 : 1;

    // The engine callback routes through this exact runtime-owned registry.
    fake_private_free(&g_edict);
    if (counters.destroyed != 1 || runtime.live_object_count() != 0 ||
        g_edict.pvPrivateData != nullptr || g_frees != 1 ||
        context.factory.get(handle) != nullptr)
        return fail("runtime OnFree path did not destroy and retire the root exactly once") ? 0 : 1;

    if (!runtime.shutdown() || runtime.initialized() ||
        runtime.classes_initialized() || runtime.classes().is_sealed() ||
        runtime.classes().size() != 0 || runtime.live_object_count() != 0)
        return fail("runtime did not shut down cleanly after all engine objects were released") ? 0 : 1;

    fake_private_free(&g_edict);
    if (counters.destroyed != 1 || runtime.live_object_count() != 0)
        return fail("runtime repeated OnFree path invoked a second destructor") ? 0 : 1;

    g_runtime = nullptr;
    std::cout << "Entity runtime passed: startup-order guard, atomic one-shot class initialization, "
                 "sealed registration table, stable engine binding, typed factory, Spawn dispatch "
                 "and OnFree destruction.\n";
    return 0;
}
