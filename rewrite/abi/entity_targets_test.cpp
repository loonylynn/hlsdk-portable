#include "abi/entity_runtime.hpp"

#include <cstddef>
#include <cstring>
#include <iostream>
#include <initializer_list>

namespace abi = hlsdk_rewrite::abi;

namespace {
constexpr std::size_t kEdictCount = 8;
constexpr std::size_t kStringCapacity = 64;
constexpr std::size_t kStringLength = 64;

abi::EdictE4C85F3 g_edicts[kEdictCount]{};
char g_strings[kStringCapacity][kStringLength]{};
int g_string_count = 1;
int g_remove_calls = 0;
bool g_remove_from_callback = false;
int g_target_callbacks = 0;
int g_callback_errors = 0;

using Runtime = abi::EntityRuntimeE4C85F3<8, 4, 16, 8>;
Runtime* g_runtime = nullptr;

abi::EngineStringHandle fake_alloc_string(const char* value) {
    if (!value || value[0] == '\0' || g_string_count >=
            static_cast<int>(kStringCapacity))
        return 0;
    const std::size_t length = std::strlen(value);
    if (length >= kStringLength) return 0;
    const int index = g_string_count++;
    std::memcpy(g_strings[index], value, length + 1);
    return index;
}

const char* fake_string_from_index(abi::EngineStringHandle handle) {
    if (handle <= 0 || handle >= g_string_count) return nullptr;
    return g_strings[handle];
}

abi::EdictE4C85F3* fake_find_entity_by_string(
    abi::EdictE4C85F3* start_after, const char* field, const char* value) {
    if (!field || !value || std::strcmp(field, "targetname") != 0)
        return nullptr;
    std::size_t first = 0;
    if (start_after) {
        bool found_start = false;
        for (std::size_t i = 0; i < kEdictCount; ++i) {
            if (&g_edicts[i] == start_after) {
                first = i + 1;
                found_start = true;
                break;
            }
        }
        if (!found_start) return nullptr;
    }
    for (std::size_t i = first; i < kEdictCount; ++i) {
        const auto& edict = g_edicts[i];
        if (edict.free || edict.v.targetname == 0) continue;
        const char* targetname = fake_string_from_index(edict.v.targetname);
        if (targetname && std::strcmp(targetname, value) == 0)
            return &g_edicts[i];
    }
    return nullptr;
}

void fake_remove_entity(abi::EdictE4C85F3* edict) {
    if (!edict) return;
    ++g_remove_calls;
    edict->free = 1;
}

template <typename F>
abi::GenericFunction generic(F function) {
    return reinterpret_cast<abi::GenericFunction>(function);
}

bool construct_entity(abi::EntityHandleE4C85F3, void*) noexcept {
    return true;
}

bool spawn_entity(abi::EntityHandleE4C85F3, void*) noexcept {
    return true;
}

void receive_target_use(
    abi::EntityHandleE4C85F3 target,
    abi::EntityHandleE4C85F3 activator,
    abi::EntityHandleE4C85F3 caller,
    abi::EntityUseTypeE4C85F3 use_type,
    float value,
    void*) noexcept {
    ++g_target_callbacks;
    if (!target.edict || target.edict->free ||
        !activator.edict || activator.edict != &g_edicts[6] ||
        !caller.edict || caller.edict != &g_edicts[1] ||
        use_type != abi::EntityUseTypeE4C85F3::On || value != 0.75f) {
        ++g_callback_errors;
        return;
    }

    // Exercise the important lifetime case: one target callback removes both
    // itself and another target that remains in the original snapshot.
    if (g_remove_from_callback && target.edict == &g_edicts[2]) {
        auto other = g_runtime->lifecycle().capture(&g_edicts[3]);
        (void)g_runtime->lifecycle().remove_entity(other);
        auto self = target;
        (void)g_runtime->lifecycle().remove_entity(self);
    }
}

bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
} // namespace

int main() {
    Runtime runtime;
    g_runtime = &runtime;

    abi::XashEngineFunctionsE4C85F3 functions{};
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::AllocString)] =
        generic(&fake_alloc_string);
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::SzFromIndex)] =
        generic(&fake_string_from_index);
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::FindEntityByString)] =
        generic(&fake_find_entity_by_string);
    functions.slots[static_cast<std::size_t>(
        abi::XashEngineSlotE4C85F3::RemoveEntity)] =
        generic(&fake_remove_entity);
    runtime.bind_engine(&functions);

    const Runtime::ClassDefinition definitions[] = {
        {"target_source", &construct_entity, &spawn_entity, nullptr},
        {"target_receiver", &construct_entity, &spawn_entity, nullptr,
         nullptr, nullptr, nullptr, nullptr, &receive_target_use}
    };
    if (runtime.initialize_classes(definitions, 2) !=
        abi::EntityRuntimeClassInitResultE4C85F3::Initialized)
        return fail("class definitions did not initialize") ? 0 : 1;

    const auto source_class = fake_alloc_string("target_source");
    const auto receiver_class = fake_alloc_string("target_receiver");
    const auto activation_name = fake_alloc_string("activate_me");
    const auto removal_name = fake_alloc_string("remove_me");

    for (std::size_t i = 0; i < kEdictCount; ++i) {
        g_edicts[i] = {};
        g_edicts[i].free = 0;
        g_edicts[i].serialnumber = static_cast<int>(700 + i);
    }

    g_edicts[1].v.classname = source_class;
    g_edicts[1].v.target = activation_name;
    g_edicts[2].v.classname = receiver_class;
    g_edicts[2].v.targetname = activation_name;
    g_edicts[3].v.classname = receiver_class;
    g_edicts[3].v.targetname = activation_name;
    g_edicts[4].v.classname = receiver_class;
    g_edicts[4].v.targetname = removal_name;
    g_edicts[5].v.classname = receiver_class;
    g_edicts[5].v.targetname = removal_name;
    g_edicts[6].v.classname = receiver_class; // activator

    abi::KeyValueDataE4C85F3 killtarget_property{
        const_cast<char*>("target_source"),
        const_cast<char*>("killtarget"),
        const_cast<char*>("remove_me"),
        0
    };
    if (runtime.capture_key_value(&g_edicts[1], &killtarget_property) !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        killtarget_property.fHandled != 1)
        return fail("killtarget map text was not captured") ? 0 : 1;

    for (std::size_t i : {1u, 2u, 3u, 4u, 5u, 6u}) {
        if (runtime.dispatch_spawn(&g_edicts[i]) !=
            abi::EntityDispatchResultE4C85F3::Dispatched)
            return fail("synthetic entity Spawn dispatch failed") ? 0 : 1;
    }

    const auto source = runtime.lifecycle().capture(&g_edicts[1]);
    const auto activator = runtime.lifecycle().capture(&g_edicts[6]);
    const char* stale_killtarget_text = nullptr;
    if (runtime.key_values().get(source, "killtarget", stale_killtarget_text))
        return fail("temporary killtarget text survived Spawn cleanup") ? 0 : 1;

    const auto first = runtime.fire_targets(
        source, activator, abi::EntityUseTypeE4C85F3::On, 0.75f);
    if (first.status != abi::EntityTargetFireStatusE4C85F3::Completed ||
        first.kill_targets_removed != 2 ||
        first.kill_target_remove_failures != 0 ||
        first.target_matches != 2 ||
        first.target_callbacks_dispatched != 2 ||
        first.target_callbacks_skipped != 0 ||
        !g_edicts[4].free || !g_edicts[5].free ||
        g_target_callbacks != 2 || g_callback_errors != 0 ||
        g_remove_calls != 2)
        return fail("first fire did not kill all killtargets and activate both targets") ? 0 : 1;

    g_remove_from_callback = true;
    const auto second = runtime.fire_targets(
        source, activator, abi::EntityUseTypeE4C85F3::On, 0.75f);
    if (second.status != abi::EntityTargetFireStatusE4C85F3::Completed ||
        second.target_matches != 2 ||
        second.target_callbacks_dispatched != 1 ||
        second.target_callbacks_skipped != 1 ||
        !g_edicts[2].free || !g_edicts[3].free ||
        g_target_callbacks != 3 || g_callback_errors != 0 ||
        g_remove_calls != 4)
        return fail("target snapshot did not tolerate synchronous self/other removal") ? 0 : 1;

    auto stale_source = source;
    ++stale_source.serial;
    if (runtime.fire_targets(
            stale_source, activator, abi::EntityUseTypeE4C85F3::On, 0.75f).status !=
        abi::EntityTargetFireStatusE4C85F3::InvalidSource)
        return fail("stale source handle was accepted") ? 0 : 1;

    if (!runtime.shutdown())
        return fail("runtime did not shut down cleanly") ? 0 : 1;

    std::cout << "PASS: targetname lookup, killtarget removal, typed target dispatch, "
                 "and removal-safe snapshots\n";
    return 0;
}
