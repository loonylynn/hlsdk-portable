#include "abi/entity_object_factory.hpp"

#include <cstddef>
#include <iostream>

namespace abi = hlsdk_rewrite::abi;

namespace {
using Registry = abi::PrivateObjectRegistryE4C85F3<4>;
Registry* g_registry = nullptr;
abi::EdictE4C85F3 g_edict{};
alignas(std::max_align_t) unsigned char g_private_block[128]{};
int g_alloc_calls = 0;
int g_free_calls = 0;
int g_constructed = 0;
int g_destroyed = 0;
long g_allocated_size = 0;

void* fake_private_alloc(abi::EdictE4C85F3* edict, long size) {
    if (edict != &g_edict || size <= 0 ||
        static_cast<std::size_t>(size) > sizeof(g_private_block) ||
        edict->pvPrivateData != nullptr)
        return nullptr;
    ++g_alloc_calls;
    g_allocated_size = size;
    edict->pvPrivateData = g_private_block;
    return g_private_block;
}

void fake_private_free(abi::EdictE4C85F3* edict) {
    if (edict != &g_edict) return;
    ++g_free_calls;
    if (g_registry)
        (void)g_registry->on_free_ent_private_data(edict);
    edict->pvPrivateData = nullptr;
}

template <typename F>
abi::GenericFunction generic(F function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

struct TestEntityRoot {
    explicit TestEntityRoot(int value_in) noexcept : value(value_in) {
        ++g_constructed;
    }
    ~TestEntityRoot() noexcept { ++g_destroyed; }
    int value;
};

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

    g_edict = {};
    g_edict.free = 0;
    g_edict.serialnumber = 77;

    abi::EntityLifecycleE4C85F3 lifecycle(&functions);
    Registry registry;
    g_registry = &registry;
    abi::EntityObjectFactoryE4C85F3<TestEntityRoot, 4> factory(lifecycle, registry);
    const abi::EntityHandleE4C85F3 handle{&g_edict, 77};

    TestEntityRoot* object = factory.construct(handle, 314);
    if (!object || object->value != 314 || factory.get(handle) != object ||
        g_constructed != 1 || g_destroyed != 0 ||
        g_alloc_calls != 1 || g_allocated_size != static_cast<long>(sizeof(TestEntityRoot)) ||
        registry.active_count() != 1)
        return fail("factory did not allocate, construct and register the typed root") ? 0 : 1;

    if (factory.construct(handle, 999) != nullptr || g_alloc_calls != 1 ||
        g_constructed != 1)
        return fail("factory overwrote an existing private-data object") ? 0 : 1;

    auto stale = handle;
    ++g_edict.serialnumber;
    if (factory.get(stale) != nullptr)
        return fail("factory returned an object through a stale entity handle") ? 0 : 1;
    --g_edict.serialnumber;

    if (!factory.release(handle) || g_destroyed != 1 ||
        g_free_calls != 1 || g_edict.pvPrivateData != nullptr ||
        registry.active_count() != 0 || factory.get(handle) != nullptr)
        return fail("explicit factory release did not destroy once and free engine storage") ? 0 : 1;

    // Also verify the engine-driven path: the OnFree adapter owns destruction
    // when an entity is removed or its private data is replaced externally.
    object = factory.construct(handle, 628);
    if (!object || g_constructed != 2 || registry.active_count() != 1)
        return fail("factory could not construct after a completed release") ? 0 : 1;
    fake_private_free(&g_edict);
    if (g_destroyed != 2 || g_edict.pvPrivateData != nullptr ||
        registry.active_count() != 0)
        return fail("engine-driven private-data release did not invoke the root destructor") ? 0 : 1;

    // An existing engine block must never be silently overwritten.
    int foreign_private_data = 0;
    g_edict.pvPrivateData = &foreign_private_data;
    const int allocations_before = g_alloc_calls;
    if (factory.construct(handle, 1) != nullptr || g_alloc_calls != allocations_before)
        return fail("factory accepted an entity with foreign private data") ? 0 : 1;
    g_edict.pvPrivateData = nullptr;

    // Construction is refused if the matching engine release service is absent.
    abi::XashEngineFunctionsE4C85F3 no_free_functions{};
    no_free_functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::PvAllocEntPrivateData)] =
        generic(&fake_private_alloc);
    abi::EntityLifecycleE4C85F3 no_free_lifecycle(&no_free_functions);
    abi::EntityObjectFactoryE4C85F3<TestEntityRoot, 4> no_free_factory(
        no_free_lifecycle, registry);
    if (no_free_factory.construct(handle, 2) != nullptr ||
        g_alloc_calls != allocations_before)
        return fail("factory allocated private data without a release service") ? 0 : 1;

    g_registry = nullptr;
    std::cout << "Entity object factory passed: typed construction, identity, stale handles, "
                 "explicit and engine-driven destruction, foreign data and missing services.\n";
    return 0;
}
