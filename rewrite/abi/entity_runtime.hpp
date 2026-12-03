#pragma once

#include "abi/entity_class_registry.hpp"
#include "abi/entity_object_factory.hpp"
#include "abi/entity_keyvalue_store.hpp"
#include "abi/entity_properties.hpp"

#include <cstddef>

namespace hlsdk_rewrite::abi {

enum class EntityRuntimeClassInitResultE4C85F3 {
    Initialized,
    EngineNotBound,
    AlreadyInitialized,
    NullDefinitions,
    InvalidDefinition,
    DuplicateClassname,
    CapacityExceeded
};

// Module-owned composition root for engine-facing entity services. The engine
// owns edicts/private-data blocks; this runtime owns the registries and
// coordinates their callbacks while the module remains loaded.
template <std::size_t PrivateCapacity, std::size_t ClassCapacity,
          std::size_t KeyValueEntityCapacity = 64,
          std::size_t KeyValuesPerEntity = 32,
          std::size_t KeyValueMaxClassnameLength = 64,
          std::size_t KeyValueMaxKeyLength = 64,
          std::size_t KeyValueMaxValueLength = 256>
class EntityRuntimeE4C85F3 final {
public:
    using PrivateRegistry = PrivateObjectRegistryE4C85F3<PrivateCapacity>;
    using ClassRegistry = EntityClassRegistryE4C85F3<ClassCapacity>;
    using ClassDefinition = typename ClassRegistry::Definition;
    using ClassRegistrationResult = EntityRuntimeClassInitResultE4C85F3;
    using KeyValueStore = EntityKeyValueStoreE4C85F3<
        KeyValueEntityCapacity, KeyValuesPerEntity,
        KeyValueMaxClassnameLength, KeyValueMaxKeyLength,
        KeyValueMaxValueLength>;
    using KeyValueCaptureResult = EntityKeyValueCaptureResultE4C85F3;
    using PropertyReader = EntityPropertyReaderE4C85F3<KeyValueStore>;

    EntityRuntimeE4C85F3() noexcept : lifecycle_(nullptr) {}

    EntityRuntimeE4C85F3(const EntityRuntimeE4C85F3&) = delete;
    EntityRuntimeE4C85F3& operator=(const EntityRuntimeE4C85F3&) = delete;
    EntityRuntimeE4C85F3(EntityRuntimeE4C85F3&&) = delete;
    EntityRuntimeE4C85F3& operator=(EntityRuntimeE4C85F3&&) = delete;

    void bind_engine(const XashEngineFunctionsE4C85F3* functions) noexcept {
        lifecycle_.bind(functions);
    }

    bool initialized() const noexcept { return lifecycle_.valid(); }
    bool classes_initialized() const noexcept { return classes_initialized_; }

    // Called once from the module's GameInit path, after GiveFnptrsToDll has
    // supplied the engine table. The registry validates the complete static
    // module-owned definition set, copies its names/callbacks/contexts, and
    // seals itself against late registration.
    ClassRegistrationResult initialize_classes(
        const ClassDefinition* definitions, std::size_t count) noexcept {
        if (!lifecycle_.valid())
            return ClassRegistrationResult::EngineNotBound;
        if (classes_initialized_)
            return ClassRegistrationResult::AlreadyInitialized;

        const auto result = classes_.register_classes(definitions, count);
        switch (result) {
        case EntityClassRegistrationResultE4C85F3::Registered:
            classes_initialized_ = true;
            return ClassRegistrationResult::Initialized;
        case EntityClassRegistrationResultE4C85F3::AlreadySealed:
            return ClassRegistrationResult::AlreadyInitialized;
        case EntityClassRegistrationResultE4C85F3::NullDefinitions:
            return ClassRegistrationResult::NullDefinitions;
        case EntityClassRegistrationResultE4C85F3::InvalidDefinition:
            return ClassRegistrationResult::InvalidDefinition;
        case EntityClassRegistrationResultE4C85F3::DuplicateClassname:
            return ClassRegistrationResult::DuplicateClassname;
        case EntityClassRegistrationResultE4C85F3::CapacityExceeded:
            return ClassRegistrationResult::CapacityExceeded;
        }
        return ClassRegistrationResult::InvalidDefinition;
    }

    EntityLifecycleE4C85F3& lifecycle() noexcept { return lifecycle_; }
    const EntityLifecycleE4C85F3& lifecycle() const noexcept { return lifecycle_; }

    PrivateRegistry& private_objects() noexcept { return private_objects_; }
    const PrivateRegistry& private_objects() const noexcept { return private_objects_; }

    const ClassRegistry& classes() const noexcept { return classes_; }

    KeyValueStore& key_values() noexcept { return key_values_; }
    const KeyValueStore& key_values() const noexcept { return key_values_; }

    PropertyReader property_reader(EntityHandleE4C85F3 handle) const noexcept {
        return PropertyReader(key_values_, handle);
    }

    KeyValueCaptureResult capture_key_value(
        EdictE4C85F3* edict, KeyValueDataE4C85F3* data) noexcept {
        if (!data) return KeyValueCaptureResult::InvalidInput;
        data->fHandled = 0;
        if (!classes_initialized_)
            return KeyValueCaptureResult::ClassesNotInitialized;
        const EntityHandleE4C85F3 handle = lifecycle_.capture(edict);
        if (!handle) return KeyValueCaptureResult::InvalidEntity;
        const KeyValueCaptureResult result =
            key_values_.capture(handle, *data, lifecycle_);
        if (result == KeyValueCaptureResult::Captured ||
            result == KeyValueCaptureResult::DuplicateCaptured)
            data->fHandled = 1;
        return result;
    }

    template <typename T>
    EntityObjectFactoryE4C85F3<T, PrivateCapacity> factory() noexcept {
        return EntityObjectFactoryE4C85F3<T, PrivateCapacity>(
            lifecycle_, private_objects_);
    }

    EntityDispatchResultE4C85F3 dispatch_spawn(
        EdictE4C85F3* edict) noexcept {
        if (!lifecycle_.valid())
            return EntityDispatchResultE4C85F3::MissingClassnameService;
        if (!classes_initialized_)
            return EntityDispatchResultE4C85F3::ClassesNotInitialized;
        const EntityHandleE4C85F3 handle = lifecycle_.capture(edict);
        if (!handle) return EntityDispatchResultE4C85F3::InvalidEntity;
        const EntityDispatchResultE4C85F3 result =
            classes_.dispatch_spawn(handle, lifecycle_);
        // The class construct/Spawn callbacks have now had their only
        // synchronous opportunity to inspect map properties.
        key_values_.clear(handle);
        return result;
    }

    EntityEventDispatchResultE4C85F3 dispatch_think(
        EdictE4C85F3* edict) noexcept {
        if (!lifecycle_.valid())
            return EntityEventDispatchResultE4C85F3::MissingClassnameService;
        if (!classes_initialized_)
            return EntityEventDispatchResultE4C85F3::ClassesNotInitialized;
        const EntityHandleE4C85F3 handle = lifecycle_.capture(edict);
        if (!handle) return EntityEventDispatchResultE4C85F3::InvalidEntity;
        return classes_.dispatch_think(handle, lifecycle_);
    }

    EntityEventDispatchResultE4C85F3 dispatch_use(
        EdictE4C85F3* used, EdictE4C85F3* other) noexcept {
        return dispatch_pair_event(used, other, &ClassRegistry::dispatch_use);
    }

    EntityEventDispatchResultE4C85F3 dispatch_touch(
        EdictE4C85F3* touched, EdictE4C85F3* other) noexcept {
        return dispatch_pair_event(touched, other, &ClassRegistry::dispatch_touch);
    }

    EntityEventDispatchResultE4C85F3 dispatch_blocked(
        EdictE4C85F3* blocked, EdictE4C85F3* other) noexcept {
        return dispatch_pair_event(blocked, other, &ClassRegistry::dispatch_blocked);
    }

    bool on_free_private_data(EdictE4C85F3* edict) noexcept {
        key_values_.clear_edict(edict);
        return private_objects_.on_free_ent_private_data(edict);
    }

    // GameShutdown may retire the runtime only after the engine has delivered
    // OnFree for every registered object. Never discard live destructor records.
    bool shutdown() noexcept {
        if (private_objects_.active_count() != 0) return false;
        classes_.clear();
        key_values_.clear_all();
        classes_initialized_ = false;
        lifecycle_.bind(nullptr);
        return true;
    }

    std::size_t live_object_count() const noexcept {
        return private_objects_.active_count();
    }

private:
    using PairDispatchMethod = EntityEventDispatchResultE4C85F3
        (ClassRegistry::*)(EntityHandleE4C85F3, EntityHandleE4C85F3,
                           const EntityLifecycleE4C85F3&) const noexcept;

    EntityEventDispatchResultE4C85F3 dispatch_pair_event(
        EdictE4C85F3* self, EdictE4C85F3* other,
        PairDispatchMethod method) noexcept {
        if (!lifecycle_.valid())
            return EntityEventDispatchResultE4C85F3::MissingClassnameService;
        if (!classes_initialized_)
            return EntityEventDispatchResultE4C85F3::ClassesNotInitialized;

        const EntityHandleE4C85F3 self_handle = lifecycle_.capture(self);
        if (!self_handle)
            return EntityEventDispatchResultE4C85F3::InvalidEntity;

        EntityHandleE4C85F3 other_handle{};
        if (other) {
            other_handle = lifecycle_.capture(other);
            if (!other_handle)
                return EntityEventDispatchResultE4C85F3::InvalidOtherEntity;
        }
        return (classes_.*method)(self_handle, other_handle, lifecycle_);
    }

    EntityLifecycleE4C85F3 lifecycle_;
    PrivateRegistry private_objects_{};
    ClassRegistry classes_{};
    KeyValueStore key_values_{};
    bool classes_initialized_ = false;
};

} // namespace hlsdk_rewrite::abi
