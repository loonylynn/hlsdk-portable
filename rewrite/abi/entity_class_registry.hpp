#pragma once

#include "abi/entity_lifecycle.hpp"

#include <cstddef>
#include <cstdint>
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
    MissingStringService,
    TargetRelationshipCapacityExceeded,
    ClassesNotInitialized,
    InvalidClassname,
    UnknownClass,
    ConstructionFailed,
    SpawnFailed,
    RegistryFull
};

// Think receives the entity itself. Use, Touch and Blocked receive the entity
// whose callback is running plus the other entity involved in the event. The
// other handle may be empty when the engine supplies a null pointer.
using EntityThinkCallbackE4C85F3 =
    void (*)(EntityHandleE4C85F3, void*) noexcept;
using EntityPairCallbackE4C85F3 =
    void (*)(EntityHandleE4C85F3, EntityHandleE4C85F3, void*) noexcept;

enum class EntityUseTypeE4C85F3 : std::uint8_t {
    Off,
    On,
    Set,
    Toggle
};

using EntityTargetUseCallbackE4C85F3 =
    void (*)(EntityHandleE4C85F3, EntityHandleE4C85F3,
             EntityHandleE4C85F3, EntityUseTypeE4C85F3,
             float, void*) noexcept;

enum class EntityEventDispatchResultE4C85F3 {
    Dispatched,
    ClassesNotInitialized,
    InvalidEntity,
    InvalidOtherEntity,
    MissingClassnameService,
    InvalidClassname,
    UnknownClass,
    CallbackNotRegistered
};

struct EntityClassDefinitionE4C85F3 {
    const char* classname = nullptr;
    bool (*construct)(EntityHandleE4C85F3, void*) noexcept = nullptr;
    bool (*spawn)(EntityHandleE4C85F3, void*) noexcept = nullptr;
    // Non-owning. The pointed-to context must outlive this registration and
    // every entity that can dispatch through it.
    void* context = nullptr;
    // Event callbacks are optional. An absent callback is a normal, explicit
    // no-op class capability, not a call through a null function pointer.
    EntityThinkCallbackE4C85F3 think = nullptr;
    EntityPairCallbackE4C85F3 use = nullptr;
    EntityPairCallbackE4C85F3 touch = nullptr;
    EntityPairCallbackE4C85F3 blocked = nullptr;
    EntityTargetUseCallbackE4C85F3 target_use = nullptr;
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
    using ThinkCallback = EntityThinkCallbackE4C85F3;
    using PairCallback = EntityPairCallbackE4C85F3;
    using Definition = EntityClassDefinitionE4C85F3;
    using RegistrationResult = EntityClassRegistrationResultE4C85F3;
    using EventResult = EntityEventDispatchResultE4C85F3;

    // Legacy one-at-a-time registration remains useful for isolated primitive
    // tests. Production initialization should use register_classes(), which
    // validates the full set before changing the registry and then seals it.
    bool register_class(const char* classname, Callback construct,
                        Callback spawn, void* context = nullptr,
                        ThinkCallback think = nullptr,
                        PairCallback use = nullptr,
                        PairCallback touch = nullptr,
                        PairCallback blocked = nullptr,
                        EntityTargetUseCallbackE4C85F3 target_use = nullptr) noexcept {
        if (sealed_ || !valid_definition(classname, construct, spawn))
            return false;
        if (find(classname)) return false;
        Entry* available = first_available();
        if (!available) return false;
        write_entry(*available, classname, construct, spawn, context,
                    think, use, touch, blocked, target_use);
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
                        definition.context, definition.think, definition.use,
                        definition.touch, definition.blocked,
                        definition.target_use);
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

    EventResult dispatch_think(
        EntityHandleE4C85F3 handle,
        const EntityLifecycleE4C85F3& lifecycle) const noexcept {
        const Entry* entry = nullptr;
        const EventResult resolved = resolve_event_entry(handle, lifecycle, entry);
        if (resolved != EventResult::Dispatched) return resolved;
        const ThinkCallback callback = entry->think;
        void* const context = entry->context;
        if (!callback) return EventResult::CallbackNotRegistered;
        // Do not access the edict or registry entry after calling user code:
        // the callback is allowed to remove this entity synchronously.
        callback(handle, context);
        return EventResult::Dispatched;
    }

    EventResult dispatch_use(
        EntityHandleE4C85F3 handle, EntityHandleE4C85F3 other,
        const EntityLifecycleE4C85F3& lifecycle) const noexcept {
        return dispatch_pair_event(handle, other, lifecycle, &Entry::use);
    }

    EventResult dispatch_target_use(
        EntityHandleE4C85F3 handle, EntityHandleE4C85F3 activator,
        EntityHandleE4C85F3 caller, EntityUseTypeE4C85F3 use_type,
        float value, const EntityLifecycleE4C85F3& lifecycle) const noexcept {
        if (!lifecycle.resolve(handle)) return EventResult::InvalidEntity;
        if (activator.edict && !lifecycle.resolve(activator))
            return EventResult::InvalidOtherEntity;
        if (caller.edict && !lifecycle.resolve(caller))
            return EventResult::InvalidOtherEntity;

        const Entry* entry = nullptr;
        const EventResult resolved = resolve_event_entry(handle, lifecycle, entry);
        if (resolved != EventResult::Dispatched) return resolved;

        const EntityTargetUseCallbackE4C85F3 callback = entry->target_use;
        void* const context = entry->context;
        if (!callback) return EventResult::CallbackNotRegistered;
        // Callback may remove the target, activator or caller synchronously.
        callback(handle, activator, caller, use_type, value, context);
        return EventResult::Dispatched;
    }

    EventResult dispatch_touch(
        EntityHandleE4C85F3 handle, EntityHandleE4C85F3 other,
        const EntityLifecycleE4C85F3& lifecycle) const noexcept {
        return dispatch_pair_event(handle, other, lifecycle, &Entry::touch);
    }

    EventResult dispatch_blocked(
        EntityHandleE4C85F3 handle, EntityHandleE4C85F3 other,
        const EntityLifecycleE4C85F3& lifecycle) const noexcept {
        return dispatch_pair_event(handle, other, lifecycle, &Entry::blocked);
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
        ThinkCallback think = nullptr;
        PairCallback use = nullptr;
        PairCallback touch = nullptr;
        PairCallback blocked = nullptr;
        EntityTargetUseCallbackE4C85F3 target_use = nullptr;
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
                     Callback construct, Callback spawn, void* context,
                     ThinkCallback think, PairCallback use,
                     PairCallback touch, PairCallback blocked,
                      EntityTargetUseCallbackE4C85F3 target_use) noexcept {
        std::size_t length = 0;
        while (classname[length] != '\0') ++length;
        std::memcpy(entry.classname, classname, length);
        entry.classname[length] = '\0';
        entry.construct = construct;
        entry.spawn = spawn;
        entry.context = context;
        entry.think = think;
        entry.use = use;
        entry.touch = touch;
        entry.blocked = blocked;
        entry.target_use = target_use;
        entry.active = true;
    }

    EventResult resolve_event_entry(
        EntityHandleE4C85F3 handle,
        const EntityLifecycleE4C85F3& lifecycle,
        const Entry*& output) const noexcept {
        output = nullptr;
        if (!lifecycle.resolve(handle)) return EventResult::InvalidEntity;
        const char* classname = nullptr;
        if (!lifecycle.string_from_handle(handle.edict->v.classname, classname))
            return EventResult::MissingClassnameService;
        if (!classname || classname[0] == '\0')
            return EventResult::InvalidClassname;
        output = find(classname);
        return output ? EventResult::Dispatched : EventResult::UnknownClass;
    }

    EventResult dispatch_pair_event(
        EntityHandleE4C85F3 handle, EntityHandleE4C85F3 other,
        const EntityLifecycleE4C85F3& lifecycle,
        PairCallback Entry::* callback_member) const noexcept {
        if (!lifecycle.resolve(handle)) return EventResult::InvalidEntity;
        if (other.edict && !lifecycle.resolve(other))
            return EventResult::InvalidOtherEntity;

        const Entry* entry = nullptr;
        const EventResult resolved = resolve_event_entry(handle, lifecycle, entry);
        if (resolved != EventResult::Dispatched) return resolved;

        const PairCallback callback = entry->*callback_member;
        void* const context = entry->context;
        if (!callback) return EventResult::CallbackNotRegistered;
        // Both handles are generation-checked before entry. Either callback
        // participant may be removed by user code; nothing is dereferenced
        // after the callback returns.
        callback(handle, other, context);
        return EventResult::Dispatched;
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
