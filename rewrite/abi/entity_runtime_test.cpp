#include "abi/entity_runtime.hpp"

#include <cstddef>
#include <iostream>
#include <new>

namespace abi = hlsdk_rewrite::abi;

namespace {
using Runtime = abi::EntityRuntimeE4C85F3<8, 8>;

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
    Counters* counters;

    ClassContext(Runtime& runtime, Counters& counts) noexcept
        : factory(runtime.factory<TestEntityRoot>()), counters(&counts) {}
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
    if (!root || root->value != 20261203 || root->counters != context->counters)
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
    // Create the typed factory before the engine table is bound. Its references
    // must remain valid when GiveFnptrsToDll-style binding happens afterward.
    ClassContext context(runtime, counters);

    if (runtime.initialized() ||
        runtime.dispatch_spawn(&g_edict) !=
            abi::EntityDispatchResultE4C85F3::MissingClassnameService)
        return fail("runtime accepted dispatch before receiving the engine table") ? 0 : 1;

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

    if (!runtime.register_class("runtime_test_entity",
                                &construct_entity, &spawn_entity, &context))
        return fail("runtime failed to register the typed entity callbacks") ? 0 : 1;

    if (runtime.dispatch_spawn(&g_edict) !=
        abi::EntityDispatchResultE4C85F3::Dispatched)
        return fail("runtime did not dispatch through its owned lifecycle/class/factory services") ? 0 : 1;

    const auto handle = runtime.lifecycle().capture(&g_edict);
    TestEntityRoot* root = context.factory.get(handle);
    if (!runtime.initialized() || !root || root->value != 20261203 ||
        counters.constructed != 1 || counters.spawned != 1 ||
        counters.destroyed != 0 || runtime.live_object_count() != 1 ||
        g_allocations != 1)
        return fail("runtime did not retain and expose the registered typed root") ? 0 : 1;

    // Shutdown must refuse to discard a live destructor registration.
    if (runtime.shutdown() || !runtime.initialized() ||
        runtime.classes().size() != 1)
        return fail("runtime shut down while an engine-owned C++ object was still live") ? 0 : 1;

    // The engine callback routes through this exact runtime-owned registry.
    fake_private_free(&g_edict);
    if (counters.destroyed != 1 || runtime.live_object_count() != 0 ||
        g_edict.pvPrivateData != nullptr || g_frees != 1 ||
        context.factory.get(handle) != nullptr)
        return fail("runtime OnFree path did not destroy and retire the root exactly once") ? 0 : 1;

    if (!runtime.shutdown() || runtime.initialized() ||
        runtime.classes().size() != 0 || runtime.live_object_count() != 0)
        return fail("runtime did not shut down cleanly after all engine objects were released") ? 0 : 1;

    fake_private_free(&g_edict);
    if (counters.destroyed != 1 || runtime.live_object_count() != 0)
        return fail("runtime repeated OnFree path invoked a second destructor") ? 0 : 1;

    g_runtime = nullptr;
    std::cout << "Entity runtime passed: stable engine binding, guarded shutdown, owned registries, "
                 "typed factory, Spawn dispatch and OnFree destruction.\n";
    return 0;
}
