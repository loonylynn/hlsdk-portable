#include "abi/entity_class_registry.hpp"
#include "abi/entity_object_factory.hpp"

#include <cstddef>
#include <iostream>
#include <new>

namespace abi = hlsdk_rewrite::abi;

namespace {
using Registry = abi::PrivateObjectRegistryE4C85F3<8>;
abi::EdictE4C85F3 g_edict{};
alignas(std::max_align_t) unsigned char g_private_block[128]{};
Registry* g_registry = nullptr;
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
    if (g_registry) (void)g_registry->on_free_ent_private_data(edict);
    edict->pvPrivateData = nullptr;
}

const char* fake_string_from_index(abi::EngineStringHandle handle) {
    return handle == 42 ? "test_factory_entity" : nullptr;
}

template <typename F>
abi::GenericFunction generic(F function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

struct Counters {
    int constructed = 0;
    int destroyed = 0;
    int spawned = 0;
    int expected_value = 0;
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

using Factory = abi::EntityObjectFactoryE4C85F3<TestEntityRoot, 8>;

struct ClassContext {
    Factory* factory = nullptr;
    Counters* counters = nullptr;
};

bool construct_entity(abi::EntityHandleE4C85F3 handle, void* opaque) noexcept {
    auto* context = static_cast<ClassContext*>(opaque);
    if (!context || !context->factory || !context->counters) return false;
    return context->factory->construct(
        handle, context->counters->expected_value, context->counters) != nullptr;
}

bool spawn_entity(abi::EntityHandleE4C85F3 handle, void* opaque) noexcept {
    auto* context = static_cast<ClassContext*>(opaque);
    if (!context || !context->factory || !context->counters) return false;
    TestEntityRoot* root = context->factory->get(handle);
    if (!root || root->value != context->counters->expected_value ||
        root->counters != context->counters)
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

    g_edict = {};
    g_edict.free = 0;
    g_edict.serialnumber = 123;
    g_edict.v.classname = 42;

    abi::EntityLifecycleE4C85F3 lifecycle(&functions);
    Registry private_objects;
    g_registry = &private_objects;
    Factory factory(lifecycle, private_objects);
    Counters counters{};
    counters.expected_value = 8675309;
    ClassContext context{&factory, &counters};

    abi::EntityClassRegistryE4C85F3<8> classes;
    if (!classes.register_class("test_factory_entity",
                                &construct_entity, &spawn_entity, &context))
        return fail("could not register factory-backed entity class") ? 0 : 1;

    const auto handle = lifecycle.capture(&g_edict);
    if (classes.dispatch_spawn(handle, lifecycle) !=
        abi::EntityDispatchResultE4C85F3::Dispatched)
        return fail("classname dispatch did not complete factory construction and spawn") ? 0 : 1;

    TestEntityRoot* root = factory.get(handle);
    if (!root || root->value != counters.expected_value ||
        counters.constructed != 1 || counters.destroyed != 0 ||
        counters.spawned != 1 || g_allocations != 1 ||
        private_objects.active_count() != 1)
        return fail("factory-backed spawn did not construct/register the expected C++ root") ? 0 : 1;

    // Simulate Xash calling OnFreeEntPrivateData before releasing the block.
    fake_private_free(&g_edict);
    if (counters.destroyed != 1 || g_frees != 1 ||
        g_edict.pvPrivateData != nullptr || private_objects.active_count() != 0 ||
        factory.get(handle) != nullptr)
        return fail("engine-driven release did not destroy the root exactly once") ? 0 : 1;

    fake_private_free(&g_edict);
    if (counters.destroyed != 1)
        return fail("repeated engine release caused a second destructor call") ? 0 : 1;

    g_registry = nullptr;
    std::cout << "Factory-backed entity dispatch passed: classname -> engine allocation -> "
                 "placement construction -> typed Spawn -> OnFree destruction.\n";
    return 0;
}
