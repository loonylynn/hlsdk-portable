#include "abi/private_object_registry.hpp"

#include <cstdint>
#include <iostream>

namespace abi = hlsdk_rewrite::abi;

namespace {
abi::EdictE4C85F3 g_edict{};
abi::PrivateObjectRegistryE4C85F3<2>* g_reentrant_registry = nullptr;
int g_destroy_a = 0;
int g_destroy_b = 0;
int g_reentrant_destroy = 0;
int g_destroyed_value = 0;

struct TestObject { int value; };

void destroy_a(void* object) noexcept {
    ++g_destroy_a;
    g_destroyed_value = static_cast<TestObject*>(object)->value;
}
void destroy_b(void*) noexcept { ++g_destroy_b; }
void destroy_reentrant(void*) noexcept {
    ++g_reentrant_destroy;
    if (g_reentrant_registry)
        (void)g_reentrant_registry->on_free_ent_private_data(&g_edict);
}
bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
}

int main() {
    using Registry = abi::PrivateObjectRegistryE4C85F3<2>;
    Registry registry;
    abi::EntityHandleE4C85F3 handle{};

    TestObject object_a{101};
    void* private_block_a = &object_a;
    g_edict = {};
    g_edict.free = 0;
    g_edict.serialnumber = 31;
    g_edict.pvPrivateData = private_block_a;
    handle = {&g_edict, 31};

    if (!registry.register_object(handle, private_block_a, &object_a, &destroy_a) ||
        registry.active_count() != 1 ||
        !registry.contains(handle, private_block_a))
        return fail("valid object registration failed") ? 0 : 1;

    if (registry.register_object(handle, private_block_a, &object_a, nullptr))
        return fail("null destructor was accepted") ? 0 : 1;
    if (registry.register_object(handle, private_block_a, &object_a, &destroy_a))
        return fail("duplicate entity/object registration was accepted") ? 0 : 1;

    int wrong_block = 0;
    if (registry.register_object(handle, &wrong_block, &object_a, &destroy_a))
        return fail("private-data pointer mismatch was accepted") ? 0 : 1;

    auto stale = handle;
    int detached_block = 0;
    g_edict.pvPrivateData = &detached_block;
    if (registry.on_free_ent_private_data(&g_edict) || g_destroy_a != 0)
        return fail("callback matched an entity whose private-data block changed") ? 0 : 1;
    g_edict.pvPrivateData = private_block_a;

    ++g_edict.serialnumber;
    if (registry.on_free_ent_private_data(&g_edict) || g_destroy_a != 0)
        return fail("callback matched a reused entity serial number") ? 0 : 1;
    if (registry.register_object(stale, private_block_a, &object_a, &destroy_a))
        return fail("stale serial number was accepted during registration") ? 0 : 1;
    --g_edict.serialnumber;

    // The engine invokes the callback while the original block is still
    // attached. The destructor runs once, then the engine may free the block.
    if (!registry.on_free_ent_private_data(&g_edict) ||
        g_destroy_a != 1 || g_destroyed_value != 101 ||
        registry.active_count() != 0)
        return fail("engine on-free callback did not destroy and retire the object") ? 0 : 1;
    if (registry.on_free_ent_private_data(&g_edict) || g_destroy_a != 1)
        return fail("repeated on-free callback double-destroyed the object") ? 0 : 1;

    // Explicit destruction retires the registration before the engine callback.
    TestObject object_b{202};
    void* private_block_b = &object_b;
    g_edict.pvPrivateData = private_block_b;
    handle = {&g_edict, g_edict.serialnumber};
    if (!registry.register_object(handle, private_block_b, &object_b, &destroy_a) ||
        !registry.destroy_now(handle, private_block_b) ||
        g_destroy_a != 2 || registry.active_count() != 0)
        return fail("explicit destruction failed") ? 0 : 1;
    if (registry.on_free_ent_private_data(&g_edict) || g_destroy_a != 2)
        return fail("engine callback repeated an explicitly completed destructor") ? 0 : 1;

    // Replacement semantics: the old block is still visible during callback.
    TestObject object_c{303};
    void* old_block = &object_c;
    g_edict.pvPrivateData = old_block;
    handle = {&g_edict, g_edict.serialnumber};
    if (!registry.register_object(handle, old_block, &object_c, &destroy_a))
        return fail("replacement scenario registration failed") ? 0 : 1;
    if (!registry.on_free_ent_private_data(&g_edict) || g_destroy_a != 3)
        return fail("old object was not destroyed before private-data replacement") ? 0 : 1;
    TestObject object_d{404};
    void* replacement_block = &object_d;
    g_edict.pvPrivateData = replacement_block;
    if (!registry.register_object(handle, replacement_block, &object_d, &destroy_b))
        return fail("new object could not register after old block was retired") ? 0 : 1;
    if (!registry.on_free_ent_private_data(&g_edict) || g_destroy_b != 1)
        return fail("replacement object's destructor did not run") ? 0 : 1;

    // A callback can arrive while the slot is marked free during engine
    // reinitialization; matching serial and block, not the free flag, governs it.
    TestObject object_e{505};
    void* reinit_block = &object_e;
    g_edict.free = 0;
    g_edict.pvPrivateData = reinit_block;
    handle = {&g_edict, g_edict.serialnumber};
    if (!registry.register_object(handle, reinit_block, &object_e, &destroy_reentrant))
        return fail("reinitialization scenario registration failed") ? 0 : 1;
    g_reentrant_registry = &registry;
    g_edict.free = 1;
    if (!registry.on_free_ent_private_data(&g_edict) ||
        g_reentrant_destroy != 1 || registry.active_count() != 0)
        return fail("free-slot reinitialization callback did not retire its object") ? 0 : 1;
    g_reentrant_registry = nullptr;
    if (registry.on_free_ent_private_data(&g_edict) || g_reentrant_destroy != 1)
        return fail("re-entrant or repeated callback double-destroyed the object") ? 0 : 1;

    // Null and unmatched callbacks are harmless.
    if (registry.on_free_ent_private_data(nullptr))
        return fail("null edict callback unexpectedly matched an object") ? 0 : 1;
    g_edict.pvPrivateData = nullptr;
    if (registry.on_free_ent_private_data(&g_edict))
        return fail("null private-data callback unexpectedly matched an object") ? 0 : 1;

    // Capacity is fixed and exhaustion fails without taking ownership.
    Registry small;
    TestObject a{1}, b{2}, c{3};
    void* block1 = &a;
    void* block2 = &b;
    void* block3 = &c;
    g_edict.free = 0;
    g_edict.serialnumber = 70;
    g_edict.pvPrivateData = block1;
    abi::EntityHandleE4C85F3 h1{&g_edict, 70};
    if (!small.register_object(h1, block1, &a, &destroy_a))
        return fail("first fixed-capacity registration failed") ? 0 : 1;
    abi::EdictE4C85F3 second{};
    second.free = 0; second.serialnumber = 71; second.pvPrivateData = block2;
    abi::EntityHandleE4C85F3 h2{&second, 71};
    if (!small.register_object(h2, block2, &b, &destroy_b))
        return fail("second fixed-capacity registration failed") ? 0 : 1;
    abi::EdictE4C85F3 third{};
    third.free = 0; third.serialnumber = 72; third.pvPrivateData = block3;
    abi::EntityHandleE4C85F3 h3{&third, 72};
    if (small.register_object(h3, block3, &c, &destroy_b) ||
        small.active_count() != 2)
        return fail("registry capacity exhaustion was not rejected") ? 0 : 1;

    std::cout << "Private object registry passed: identity, replacement, explicit/engine destruction, "
                 "re-entrancy, free-slot callback, null inputs and fixed capacity.\n";
    return 0;
}
