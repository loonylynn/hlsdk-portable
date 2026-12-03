#pragma once

#include "abi/entity_lifecycle.hpp"

#include <cstddef>
#include <cstring>

namespace hlsdk_rewrite::abi {

// A fixed-capacity classname registry. It owns only copied classname text and
// callback metadata; entity slots and C++ entity objects remain engine/factory
// responsibilities.
enum class EntityDispatchResultE4C85F3 {
    Dispatched,
    InvalidEntity,
    MissingClassnameService,
    InvalidClassname,
    UnknownClass,
    ConstructionFailed,
    SpawnFailed,
    RegistryFull
};

template <std::size_t Capacity, std::size_t MaxClassnameLength = 64>
class EntityClassRegistryE4C85F3 final {
    static_assert(Capacity > 0, "Class registry capacity must be non-zero.");
    static_assert(MaxClassnameLength > 1, "Classname storage must include a terminator.");

public:
    using Callback = bool (*)(EntityHandleE4C85F3, void*) noexcept;

    bool register_class(const char* classname, Callback construct,
                        Callback spawn, void* context = nullptr) noexcept {
        if (!classname || classname[0] == '\0' || !construct || !spawn)
            return false;
        std::size_t length = 0;
        while (length < MaxClassnameLength && classname[length] != '\0')
            ++length;
        if (length == 0 || length >= MaxClassnameLength)
            return false;
        if (find(classname)) return false;
        Entry* available = nullptr;
        for (auto& entry : entries_) {
            if (!entry.active) { available = &entry; break; }
        }
        if (!available) return false;
        std::memcpy(available->classname, classname, length);
        available->classname[length] = '\0';
        available->construct = construct;
        available->spawn = spawn;
        available->context = context;
        available->active = true;
        ++active_count_;
        return true;
    }

    EntityDispatchResultE4C85F3 dispatch_spawn(
        EntityHandleE4C85F3 handle,
        const EntityLifecycleE4C85F3& lifecycle) const noexcept {
        if (!lifecycle.resolve(handle))
            return EntityDispatchResultE4C85F3::InvalidEntity;

        const char* classname = nullptr;
        if (!lifecycle.string_from_handle(handle.edict->v.classname, classname))
            return EntityDispatchResultE4C85F3::MissingClassnameService;
        if (!classname || classname[0] == '\0')
            return EntityDispatchResultE4C85F3::InvalidClassname;

        const Entry* entry = find(classname);
        if (!entry) return EntityDispatchResultE4C85F3::UnknownClass;
        if (!entry->construct(handle, entry->context))
            return EntityDispatchResultE4C85F3::ConstructionFailed;
        if (!entry->spawn(handle, entry->context))
            return EntityDispatchResultE4C85F3::SpawnFailed;
        return EntityDispatchResultE4C85F3::Dispatched;
    }

    // Drop registrations only after the runtime has confirmed that no
    // engine-owned private-data objects remain alive.
    void clear() noexcept {
        for (auto& entry : entries_) entry = {};
        active_count_ = 0;
    }

    std::size_t size() const noexcept { return active_count_; }

    bool contains(const char* classname) const noexcept {
        return classname && find(classname) != nullptr;
    }

private:
    struct Entry {
        char classname[MaxClassnameLength]{};
        Callback construct = nullptr;
        Callback spawn = nullptr;
        void* context = nullptr;
        bool active = false;
    };

    const Entry* find(const char* classname) const noexcept {
        for (const auto& entry : entries_) {
            if (entry.active && std::strcmp(entry.classname, classname) == 0)
                return &entry;
        }
        return nullptr;
    }

    Entry entries_[Capacity]{};
    std::size_t active_count_ = 0;
};

} // namespace hlsdk_rewrite::abi
