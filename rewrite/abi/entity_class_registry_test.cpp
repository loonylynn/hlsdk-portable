#include "abi/entity_class_registry.hpp"

#include <iostream>

namespace abi = hlsdk_rewrite::abi;

namespace {
abi::EdictE4C85F3 g_edict{};
const char* g_classname = "test_cleanroom_entity";
int g_construct_calls = 0;
int g_spawn_calls = 0;
int g_context_value = 0;
bool g_construct_result = true;
bool g_spawn_result = true;

const char* fake_string_from_index(abi::EngineStringHandle handle) {
    return handle == 42 ? g_classname : nullptr;
}

template <typename F>
abi::GenericFunction generic(F function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

bool construct_entity(abi::EntityHandleE4C85F3 handle, void* context) noexcept {
    if (handle.edict != &g_edict || !context) return false;
    ++g_construct_calls;
    g_context_value = *static_cast<int*>(context);
    return g_construct_result;
}

bool spawn_entity(abi::EntityHandleE4C85F3 handle, void* context) noexcept {
    if (handle.edict != &g_edict || !context ||
        *static_cast<int*>(context) != g_context_value) return false;
    ++g_spawn_calls;
    return g_spawn_result;
}

bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
} // namespace

int main() {
    abi::XashEngineFunctionsE4C85F3 functions{};
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::SzFromIndex)] = generic(&fake_string_from_index);
    abi::EntityLifecycleE4C85F3 lifecycle(&functions);

    g_edict = {};
    g_edict.free = 0;
    g_edict.serialnumber = 19;
    g_edict.v.classname = 42;
    const abi::EntityHandleE4C85F3 handle{&g_edict, 19};

    abi::EntityClassRegistryE4C85F3<2> registry;
    int context = 73;
    if (!registry.register_class(g_classname, &construct_entity, &spawn_entity, &context) ||
        registry.size() != 1 || !registry.contains(g_classname))
        return fail("class registration failed") ? 0 : 1;

    if (registry.register_class(g_classname, &construct_entity, &spawn_entity, &context) ||
        registry.register_class("", &construct_entity, &spawn_entity, &context) ||
        registry.register_class("missing_callback", nullptr, &spawn_entity, &context) ||
        registry.register_class("too_long_classname_for_this_registry_because_it_exceeds_sixty_four_characters_total", &construct_entity,
                                &spawn_entity, &context))
        return fail("registry accepted duplicate or invalid class metadata") ? 0 : 1;

    if (registry.dispatch_spawn(handle, lifecycle) !=
            abi::EntityDispatchResultE4C85F3::Dispatched ||
        g_construct_calls != 1 || g_spawn_calls != 1 || g_context_value != 73)
        return fail("known classname did not construct then spawn") ? 0 : 1;

    g_classname = "unknown_entity";
    if (registry.dispatch_spawn(handle, lifecycle) !=
            abi::EntityDispatchResultE4C85F3::UnknownClass ||
        g_construct_calls != 1 || g_spawn_calls != 1)
        return fail("unknown classname was not safely rejected") ? 0 : 1;

    g_classname = "test_cleanroom_entity";
    g_construct_result = false;
    if (registry.dispatch_spawn(handle, lifecycle) !=
            abi::EntityDispatchResultE4C85F3::ConstructionFailed ||
        g_spawn_calls != 1)
        return fail("spawn ran after construction failed") ? 0 : 1;
    g_construct_result = true;
    g_spawn_result = false;
    if (registry.dispatch_spawn(handle, lifecycle) !=
            abi::EntityDispatchResultE4C85F3::SpawnFailed)
        return fail("spawn callback failure was not reported") ? 0 : 1;

    g_spawn_result = true;
    auto stale = handle;
    ++g_edict.serialnumber;
    if (registry.dispatch_spawn(stale, lifecycle) !=
        abi::EntityDispatchResultE4C85F3::InvalidEntity)
        return fail("stale entity handle reached class callbacks") ? 0 : 1;
    --g_edict.serialnumber;

    abi::XashEngineFunctionsE4C85F3 no_string_functions{};
    abi::EntityLifecycleE4C85F3 no_string_lifecycle(&no_string_functions);
    if (registry.dispatch_spawn(handle, no_string_lifecycle) !=
        abi::EntityDispatchResultE4C85F3::MissingClassnameService)
        return fail("missing classname service was not rejected") ? 0 : 1;

    if (!registry.register_class("second_entity", &construct_entity, &spawn_entity, &context) ||
        registry.register_class("third_entity", &construct_entity, &spawn_entity, &context) ||
        registry.size() != 2)
        return fail("fixed registry capacity was not enforced") ? 0 : 1;

    std::cout << "Entity class registry passed: copied classnames, bounded registration, "
                 "construct-before-spawn dispatch, failure isolation, unknown classes and stale handles.\n";
    return 0;
}
