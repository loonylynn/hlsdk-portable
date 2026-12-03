#pragma once

#include "abi/entity_lifecycle.hpp"

#include <cstddef>
#include <cstring>

namespace hlsdk_rewrite::abi {

// Result of committing a complete class-definition set. A successful commit
// seals the registry so later map/runtime activity cannot alter its dispatch
// surface.
enum class EntityClassRegistrationResultE4C85F3 {
    Registered,
    AlreadySealed,
    NullDefinitions,
    InvalidDefinition,
    DuplicateClassname,
    CapacityExceeded
};

enum class EntityDispatchResultE4C85F3 {
    Dispatched,
    InvalidEntity,
    MissingClassnameService,
    ClassesNotInitialized,
    InvalidClassname,
    UnknownClass,
    ConstructionFailed,
    SpawnFailed,
    RegistryFull
};

template <std::size_t MaxClassnameLength = 64>
struct EntityClassDefinitionE4C85F3 {
    const char* classname = nullptr;
    bool (*construct)(EntityHandleE4C85F3, void*) noexcept = nullptr;
    bool (*spawn)(EntityHandleE4C85F3, void*) noexcept = nullptr;
    // Non-owning. The pointed-to context must outlive this registration and
    // every entity that can dispatch through it.
    void* context = nullptr;
};

// Fixed-capacity classname registry. It owns copied classname text and callback
// metadata only; entity slots and C++ objects remain engine/factory-owned.
template <std::size_t Capacity, std::size_t MaxClassnameLength = 64>
class EntityClassRegistryE4C85F3 final {
    static_assert(Capacity > 0, "Class registry capacity must be non-zero.");
    static_assert(MaxClassnameLength > 1,
                  "Classname storage must include a terminator.");

public:
    using Callback = bool (*)(EntityHandleE4C85F3, void*) noexcept;
    using Definition = EntityClassDefinitionE4C85F3<MaxClassnameLength>;
    using RegistrationResult = EntityClassRegistrationResultE4C85F3;

    // Legacy one-at-a-time registration remains useful for isolated primitive
    // tests. Production initialization should use register_classes(), which
    // validates the full set before changing the registry and then seals it.
    bool register_class(const char* classname, Callback construct,
                        Callback spawn, void* context = nullptr) noexcept {
        if (sealed_ || !valid_definition(classname, construct, spawn))
            return false;
        if (find(classname)) return false;
        Entry* available = first_available();
        if (!available) return false;
        write_entry(*available, classname, construct, spawn, context);
        ++active_count_;
        return true;
    }

    RegistrationResult register_classes(
        const Definition* definitions, std::size_t count) noexcept {
        if (sealed_) return RegistrationResult::AlreadySealed;
        if (count != 0 && !definitions)
            return RegistrationResult::NullDefinitions;

        // Validate the entire batch before writing any entries. This makes a
        // failed startup registration atomic: no prefix is left installed.
        for (std::size_t i = 0; i < count; ++i) {
            const Definition& definition = definitions[i];
            if (!valid_definition(definition.classname,
                                  definition.construct, definition.spawn))
                return RegistrationResult::InvalidDefinition;
            if (find(definition.classname))
                return RegistrationResult::DuplicateClassname;
            for (std::size_t previous = 0; previous < i; ++previous) {
                if (std::strcmp(definitions[previous].classname,
                                definition.classname) == 0)
                    return RegistrationResult::DuplicateClassname;
            }
        }

        if (count > Capacity - active_count_)
            return RegistrationResult::CapacityExceeded;

        for (std::size_t i = 0; i < count; ++i) {
            Entry* available = first_available();
            if (!available) {
                // The capacity check above and single-threaded initialization
                // make this unreachable unless the implementation is changed.
                return RegistrationResult::CapacityExceeded;
            }
            const Definition& definition = definitions[i];
            write_entry(*available, definition.classname,
                        definition.construct, definition.spawn,
                        definition.context);
            ++active_count_;
        }

        // An empty definition set is valid: it deliberately seals an
        // intentionally empty module registry.
        sealed_ = true;
        return RegistrationResult::Registered;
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
        sealed_ = false;
    }

    std::size_t size() const noexcept { return active_count_; }
    bool is_sealed() const noexcept { return sealed_; }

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

    static bool valid_definition(const char* classname, Callback construct,
                                 Callback spawn) noexcept {
        if (!classname || classname[0] == '\0' || !construct || !spawn)
            return false;
        std::size_t length = 0;
        while (length < MaxClassnameLength && classname[length] != '\0')
            ++length;
        return length > 0 && length < MaxClassnameLength;
    }

    Entry* first_available() noexcept {
        for (auto& entry : entries_) {
            if (!entry.active) return &entry;
        }
        return nullptr;
    }

    void write_entry(Entry& entry, const char* classname,
                     Callback construct, Callback spawn,
                     void* context) noexcept {
        std::size_t length = 0;
        while (classname[length] != '\0') ++length;
        std::memcpy(entry.classname, classname, length);
        entry.classname[length] = '\0';
        entry.construct = construct;
        entry.spawn = spawn;
        entry.context = context;
        entry.active = true;
    }

    const Entry* find(const char* classname) const noexcept {
        for (const auto& entry : entries_) {
            if (entry.active && std::strcmp(entry.classname, classname) == 0)
                return &entry;
        }
        return nullptr;
    }

    Entry entries_[Capacity]{};
    std::size_t active_count_ = 0;
    bool sealed_ = false;
};

} // namespace hlsdk_rewrite::abi
