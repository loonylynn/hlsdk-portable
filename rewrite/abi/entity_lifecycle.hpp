#pragma once

#include "abi/layout_contract.hpp"
#include "abi/shared_data_layout.hpp"
#include "abi/xash_engine_slots_e4c85f3.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>

namespace hlsdk_rewrite::abi {

using CreateEntityFunction = EdictE4C85F3* (*)(void);
using RemoveEntityFunction = void (*)(EdictE4C85F3*);
using CreateNamedEntityFunction = EdictE4C85F3* (*)(EngineStringHandle);
using PvAllocEntPrivateDataFunction = void* (*)(EdictE4C85F3*, long);
using PvEntPrivateDataFunction = void* (*)(EdictE4C85F3*);
using FreeEntPrivateDataFunction = void (*)(EdictE4C85F3*);
using SzFromIndexFunction = const char* (*)(EngineStringHandle);
using AllocStringFunction = EngineStringHandle (*)(const char*);
using IndexOfEdictFunction = int (*)(const EdictE4C85F3*);
using PEntityOfEntIndexFunction = EdictE4C85F3* (*)(int);
using FindEntityByStringFunction = EdictE4C85F3* (*)(EdictE4C85F3*, const char*, const char*);

static_assert(sizeof(void*) == 4, "Entity lifecycle bridge is pinned to i386.");
static_assert(sizeof(long) == 4, "Xash private-data allocation uses 32-bit long.");
static_assert(sizeof(EngineStringHandle) == 4, "Engine string handles must be 32-bit.");

struct EntityHandleE4C85F3 {
    EdictE4C85F3* edict = nullptr;
    std::int32_t serial = 0;

    explicit operator bool() const noexcept { return edict != nullptr; }
};

class EntityLifecycleE4C85F3 final {
public:
    explicit EntityLifecycleE4C85F3(
        const XashEngineFunctionsE4C85F3* functions) noexcept
        : functions_(functions) {}

    bool valid() const noexcept { return functions_ != nullptr; }

    // The module receives the engine table after loading. Binding updates this
    // non-owning view without moving the lifecycle object referenced by factories.
    void bind(const XashEngineFunctionsE4C85F3* functions) noexcept {
        functions_ = functions;
    }

    EntityHandleE4C85F3 create_entity() const noexcept {
        const auto fn = get<CreateEntityFunction>(XashEngineSlotE4C85F3::CreateEntity);
        return capture(fn ? fn() : nullptr);
    }

    EntityHandleE4C85F3 create_named_entity(const char* classname) const noexcept {
        if (!classname || classname[0] == '\0') return {};
        const auto alloc = get<AllocStringFunction>(XashEngineSlotE4C85F3::AllocString);
        const auto create = get<CreateNamedEntityFunction>(XashEngineSlotE4C85F3::CreateNamedEntity);
        if (!alloc || !create) return {};
        const EngineStringHandle handle = alloc(classname);
        if (handle == 0) return {};
        return capture(create(handle));
    }

    bool remove_entity(EntityHandleE4C85F3& handle) const noexcept {
        if (!resolve(handle)) return false;
        const auto fn = get<RemoveEntityFunction>(XashEngineSlotE4C85F3::RemoveEntity);
        if (!fn) return false;
        fn(handle.edict);
        // Pinned Xash rejects removal of world/client edicts. Preserve the
        // caller's handle unless the engine actually invalidated the slot.
        if (resolve(handle)) return false;
        handle = {};
        return true;
    }

    bool allocate_private_data(EntityHandleE4C85F3 handle, std::size_t size,
                               void*& output) const noexcept {
        output = nullptr;
        if (!resolve(handle) || size == 0 ||
            size > static_cast<std::size_t>(std::numeric_limits<long>::max())) return false;
        const auto fn = get<PvAllocEntPrivateDataFunction>(
            XashEngineSlotE4C85F3::PvAllocEntPrivateData);
        if (!fn) return false;
        output = fn(handle.edict, static_cast<long>(size));
        return output != nullptr;
    }

    bool private_data(EntityHandleE4C85F3 handle, void*& output) const noexcept {
        output = nullptr;
        if (!resolve(handle)) return false;
        const auto fn = get<PvEntPrivateDataFunction>(
            XashEngineSlotE4C85F3::PvEntPrivateData);
        if (!fn) return false;
        output = fn(handle.edict);
        return output != nullptr;
    }

    bool can_free_private_data() const noexcept {
        return get<FreeEntPrivateDataFunction>(
            XashEngineSlotE4C85F3::FreeEntPrivateData) != nullptr;
    }

    bool free_private_data(EntityHandleE4C85F3 handle) const noexcept {
        if (!resolve(handle)) return false;
        const auto fn = get<FreeEntPrivateDataFunction>(
            XashEngineSlotE4C85F3::FreeEntPrivateData);
        if (!fn) return false;
        fn(handle.edict);
        return true;
    }

    bool allocate_string(const char* value, EngineStringHandle& output) const noexcept {
        output = 0;
        if (!value || value[0] == '\0') return false;
        const auto fn = get<AllocStringFunction>(XashEngineSlotE4C85F3::AllocString);
        if (!fn) return false;
        const EngineStringHandle allocated = fn(value);
        if (allocated == 0) return false;
        output = allocated;
        return true;
    }

    bool can_find_entity_by_string() const noexcept {
        return get<FindEntityByStringFunction>(
            XashEngineSlotE4C85F3::FindEntityByString) != nullptr;
    }

    bool find_entity_by_string(
        EntityHandleE4C85F3 search_after, const char* field,
        const char* value, EntityHandleE4C85F3& output,
        bool& found) const noexcept {
        output = {};
        found = false;
        if (!field || field[0] == '\0' || !value || value[0] == '\0')
            return false;
        if (search_after && !resolve(search_after)) return false;
        const auto fn = get<FindEntityByStringFunction>(
            XashEngineSlotE4C85F3::FindEntityByString);
        if (!fn) return false;
        EdictE4C85F3* edict = fn(search_after.edict, field, value);
        if (!edict) return true;
        output = capture(edict);
        if (!output) return false;
        found = true;
        return true;
    }

    bool string_from_handle(EngineStringHandle handle, const char*& output) const noexcept {
        output = nullptr;
        if (handle == 0) return false;
        const auto fn = get<SzFromIndexFunction>(XashEngineSlotE4C85F3::SzFromIndex);
        if (!fn) return false;
        output = fn(handle);
        return output != nullptr;
    }

    bool entity_index(EntityHandleE4C85F3 handle, int& output) const noexcept {
        if (!resolve(handle)) return false;
        const auto fn = get<IndexOfEdictFunction>(XashEngineSlotE4C85F3::IndexOfEdict);
        if (!fn) return false;
        const int index = fn(handle.edict);
        if (index < 0) return false;
        output = index;
        return true;
    }

    EntityHandleE4C85F3 entity_by_index(int index) const noexcept {
        if (index < 0) return {};
        const auto fn = get<PEntityOfEntIndexFunction>(
            XashEngineSlotE4C85F3::PEntityOfEntIndex);
        return capture(fn ? fn(index) : nullptr);
    }

    EntityHandleE4C85F3 capture(EdictE4C85F3* edict) const noexcept {
        if (!edict || edict->free) return {};
        return {edict, edict->serialnumber};
    }

    bool resolve(EntityHandleE4C85F3 handle) const noexcept {
        return handle.edict != nullptr &&
               handle.edict->free == 0 &&
               handle.edict->serialnumber == handle.serial;
    }

private:
    template <typename Function>
    Function get(XashEngineSlotE4C85F3 slot) const noexcept {
        static_assert(sizeof(Function) == sizeof(GenericFunction),
            "Typed callback pointer must match the engine table slot width.");
        if (!functions_) return nullptr;
        const auto index = static_cast<std::size_t>(slot);
        if (index >= kXashEngineFunctionCount) return nullptr;
        const GenericFunction raw = functions_->slots[index];
        return raw ? reinterpret_cast<Function>(raw) : nullptr;
    }

    const XashEngineFunctionsE4C85F3* functions_;
};

} // namespace hlsdk_rewrite::abi
