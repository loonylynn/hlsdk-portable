#include "abi/entity_lifecycle.hpp"

#include <cstdint>
#include <iostream>
#include <limits>
#include <string>

namespace abi = hlsdk_rewrite::abi;

namespace {
abi::EdictE4C85F3 g_edict{};
abi::EdictE4C85F3* g_created = nullptr;
void* g_private = reinterpret_cast<void*>(0x1234);
int g_remove_calls = 0, g_alloc_calls = 0, g_get_calls = 0, g_free_calls = 0;
bool g_reject_removal = false;
int g_index_calls = 0, g_lookup_calls = 0, g_last_index = -1;
long g_last_size = 0;
abi::EngineStringHandle g_last_string_handle = 0;
std::string g_last_classname;

abi::EdictE4C85F3* fake_create() { return g_created; }
void fake_remove(abi::EdictE4C85F3* e) {
    if (e != &g_edict) return;
    ++g_remove_calls;
    if (g_reject_removal) return;
    e->free = 1;
    ++e->serialnumber;
}
abi::EngineStringHandle fake_alloc_string(const char* s) {
    g_last_classname = s ? s : ""; return 42;
}
abi::EdictE4C85F3* fake_create_named(abi::EngineStringHandle h) {
    g_last_string_handle = h; return g_created;
}
void* fake_private_alloc(abi::EdictE4C85F3* e, long n) {
    if (e != &g_edict) return nullptr; ++g_alloc_calls; g_last_size = n; return g_private;
}
void* fake_private_get(abi::EdictE4C85F3* e) {
    if (e != &g_edict) return nullptr; ++g_get_calls; return g_private;
}
void fake_private_free(abi::EdictE4C85F3* e) {
    if (e == &g_edict) ++g_free_calls;
}
const char* fake_string_from(abi::EngineStringHandle h) { return h == 42 ? "monster_test" : nullptr; }
int fake_index(const abi::EdictE4C85F3* e) {
    if (e != &g_edict) return -1; ++g_index_calls; return 7;
}
abi::EdictE4C85F3* fake_by_index(int i) {
    ++g_lookup_calls; g_last_index = i; return i == 7 ? &g_edict : nullptr;
}

template<class F> abi::GenericFunction generic(F fn) {
    return reinterpret_cast<abi::GenericFunction>(fn);
}
bool fail(const char* what) { std::cerr << "FAIL: " << what << '\n'; return false; }
}

int main() {
    abi::XashEngineFunctionsE4C85F3 table{};
#define SET_SLOT(name, fn) table.slots[static_cast<std::size_t>(abi::XashEngineSlotE4C85F3::name)] = generic(&fn)
    SET_SLOT(CreateEntity, fake_create);
    SET_SLOT(RemoveEntity, fake_remove);
    SET_SLOT(CreateNamedEntity, fake_create_named);
    SET_SLOT(PvAllocEntPrivateData, fake_private_alloc);
    SET_SLOT(PvEntPrivateData, fake_private_get);
    SET_SLOT(FreeEntPrivateData, fake_private_free);
    SET_SLOT(SzFromIndex, fake_string_from);
    SET_SLOT(AllocString, fake_alloc_string);
    SET_SLOT(IndexOfEdict, fake_index);
    SET_SLOT(PEntityOfEntIndex, fake_by_index);
#undef SET_SLOT

    g_edict = {};
    g_edict.free = 0;
    g_edict.serialnumber = 11;
    g_created = &g_edict;
    abi::EntityLifecycleE4C85F3 api(&table);

    auto created = api.create_entity();
    if (!api.resolve(created) || created.edict != &g_edict || created.serial != 11)
        return fail("CreateEntity did not capture the returned live engine slot") ? 0 : 1;

    auto named = api.create_named_entity("monster_test");
    if (!api.resolve(named) || g_last_classname != "monster_test" ||
        g_last_string_handle != 42)
        return fail("named creation did not allocate and pass the classname handle") ? 0 : 1;

    void* data = nullptr;
    if (!api.allocate_private_data(created, 64, data) || data != g_private ||
        g_alloc_calls != 1 || g_last_size != 64)
        return fail("private-data allocation dispatch/arguments failed") ? 0 : 1;
    data = nullptr;
    if (!api.private_data(created, data) || data != g_private || g_get_calls != 1)
        return fail("private-data retrieval failed") ? 0 : 1;
    if (!api.free_private_data(created) || g_free_calls != 1)
        return fail("private-data release failed") ? 0 : 1;

    const char* text = nullptr;
    if (!api.string_from_handle(42, text) || std::string(text) != "monster_test")
        return fail("string handle conversion failed") ? 0 : 1;

    int index = -1;
    if (!api.entity_index(created, index) || index != 7 || g_index_calls != 1)
        return fail("pointer-to-index conversion failed") ? 0 : 1;
    auto looked_up = api.entity_by_index(7);
    if (!api.resolve(looked_up) || looked_up.edict != created.edict ||
        g_lookup_calls != 1 || g_last_index != 7)
        return fail("index-to-pointer conversion failed") ? 0 : 1;

    auto stale = created;
    g_edict.serialnumber = 12;
    if (api.resolve(stale))
        return fail("stale handle survived slot serial-number change") ? 0 : 1;
    auto current = api.capture(&g_edict);
    if (!api.resolve(current))
        return fail("current handle for reused slot did not resolve") ? 0 : 1;

    g_edict.free = 1;
    if (api.resolve(current))
        return fail("freed entity handle resolved") ? 0 : 1;
    g_edict.free = 0;

    auto removal_handle = api.capture(&g_edict);
    g_reject_removal = true;
    if (api.remove_entity(removal_handle) || removal_handle.edict != &g_edict ||
        !api.resolve(removal_handle))
        return fail("rejected engine removal incorrectly discarded a live handle") ? 0 : 1;

    g_reject_removal = false;
    if (!api.remove_entity(removal_handle) || removal_handle.edict != nullptr ||
        g_remove_calls != 2 || api.resolve(current))
        return fail("successful entity removal did not invalidate the slot and local handle") ? 0 : 1;

    if (api.create_named_entity(nullptr) || api.create_named_entity("") ||
        api.entity_by_index(-1))
        return fail("invalid classname/index was accepted") ? 0 : 1;

    g_edict.free = 0;
    abi::XashEngineFunctionsE4C85F3 empty{};
    abi::EntityLifecycleE4C85F3 no_services(&empty);
    auto empty_handle = no_services.capture(&g_edict);
    data = reinterpret_cast<void*>(1);
    if (no_services.create_entity() || no_services.create_named_entity("x") ||
        no_services.remove_entity(empty_handle) ||
        no_services.allocate_private_data(empty_handle, 1, data) || data != nullptr ||
        no_services.private_data(empty_handle, data) ||
        no_services.free_private_data(empty_handle) ||
        no_services.string_from_handle(42, text) ||
        no_services.entity_index(empty_handle, index) ||
        no_services.entity_by_index(0))
        return fail("missing service table entries were not rejected safely") ? 0 : 1;

    abi::EntityLifecycleE4C85F3 null_api(nullptr);
    if (null_api.valid() || null_api.create_entity() ||
        null_api.entity_by_index(0) || null_api.remove_entity(empty_handle))
        return fail("null engine table was not handled") ? 0 : 1;

    g_edict.free = 0;
    g_edict.serialnumber = 13;
    const auto size_handle = api.capture(&g_edict);
    data = reinterpret_cast<void*>(1);
    if (api.allocate_private_data(size_handle, 0, data) || data != nullptr ||
        api.allocate_private_data(size_handle, std::numeric_limits<std::size_t>::max(), data))
        return fail("invalid private-data allocation size was accepted") ? 0 : 1;

    std::cout << "Entity lifecycle bridge passed: create, named create, removal, private data, "
                 "strings, indices, null services, invalid sizes, freed and stale handles.\n";
    return 0;
}
