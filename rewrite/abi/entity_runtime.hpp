#pragma once

#include "abi/entity_class_registry.hpp"
#include "abi/entity_object_factory.hpp"
#include "abi/entity_keyvalue_store.hpp"
#include "abi/entity_properties.hpp"
#include "abi/entity_targets.hpp"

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
          std::size_t KeyValueMaxValueLength = 256,
          std::size_t TargetRelationshipCapacity = KeyValueEntityCapacity,
          std::size_t MaxTargetMatches = 128>
class EntityRuntimeE4C85F3 final {
    static_assert(MaxTargetMatches > 0,
                  "Target match snapshot capacity must be non-zero.");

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
    using KillTargetRegistry = EntityKillTargetRegistryE4C85F3<TargetRelationshipCapacity>;
    using TargetFireReport = EntityTargetFireReportE4C85F3;
    using TargetFireStatus = EntityTargetFireStatusE4C85F3;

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
        // killtarget is not an entvars field. Convert its temporary map text
        // to an engine string handle before the KeyValue record is cleared.
        const char* killtarget_text = nullptr;
        EngineStringHandle killtarget_handle = 0;
        if (key_values_.get(handle, "killtarget", killtarget_text) &&
            killtarget_text && killtarget_text[0] != '\0') {
            if (!lifecycle_.allocate_string(killtarget_text, killtarget_handle)) {
                key_values_.clear(handle);
                return EntityDispatchResultE4C85F3::MissingStringService;
            }
            if (!kill_targets_.set(handle, killtarget_handle)) {
                key_values_.clear(handle);
                return EntityDispatchResultE4C85F3::TargetRelationshipCapacityExceeded;
            }
        } else {
            kill_targets_.clear(handle);
        }

        const EntityDispatchResultE4C85F3 result =
            classes_.dispatch_spawn(handle, lifecycle_);
        // The class construct/Spawn callbacks have now had their only
        // synchronous opportunity to inspect map properties.
        key_values_.clear(handle);
        if (result != EntityDispatchResultE4C85F3::Dispatched)
            kill_targets_.clear(handle);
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
        kill_targets_.clear_edict(edict);
        return private_objects_.on_free_ent_private_data(edict);
    }

    // GameShutdown may retire the runtime only after the engine has delivered
    // OnFree for every registered object. Never discard live destructor records.
    bool shutdown() noexcept {
        if (private_objects_.active_count() != 0) return false;
        classes_.clear();
        key_values_.clear_all();
        kill_targets_.clear_all();
        classes_initialized_ = false;
        lifecycle_.bind(nullptr);
        return true;
    }

    TargetFireReport fire_targets(
        EntityHandleE4C85F3 source, EntityHandleE4C85F3 activator,
        EntityUseTypeE4C85F3 use_type, float value) noexcept {
        TargetFireReport report{};
        if (!lifecycle_.valid()) {
            report.status = TargetFireStatus::MissingEngineServices;
            return report;
        }
        if (!classes_initialized_) {
            report.status = TargetFireStatus::ClassesNotInitialized;
            return report;
        }
        if (!lifecycle_.resolve(source)) {
            report.status = TargetFireStatus::InvalidSource;
            return report;
        }
        if (activator.edict && !lifecycle_.resolve(activator)) {
            report.status = TargetFireStatus::InvalidActivator;
            return report;
        }

        const char* target_name = nullptr;
        if (source.edict->v.target != 0 &&
            !lifecycle_.string_from_handle(source.edict->v.target, target_name)) {
            report.status = TargetFireStatus::MissingEngineServices;
            return report;
        }

        EngineStringHandle killtarget_handle = 0;
        const char* killtarget_name = nullptr;
        if (kill_targets_.get(source, killtarget_handle) &&
            !lifecycle_.string_from_handle(killtarget_handle, killtarget_name)) {
            report.status = TargetFireStatus::MissingEngineServices;
            return report;
        }

        if ((target_name && target_name[0] != '\0') ||
            (killtarget_name && killtarget_name[0] != '\0')) {
            if (!lifecycle_.can_find_entity_by_string()) {
                report.status = TargetFireStatus::MissingFindService;
                return report;
            }
        }

        EntityHandleE4C85F3 kill_matches[MaxTargetMatches]{};
        EntityHandleE4C85F3 target_matches[MaxTargetMatches]{};
        std::size_t kill_count = 0;
        std::size_t target_count = 0;
        if (killtarget_name && killtarget_name[0] != '\0') {
            const TargetCollectionResult collection =
                collect_targetname_matches(killtarget_name, kill_matches, kill_count);
            if (collection != TargetCollectionResult::Success) {
                report.status = collection == TargetCollectionResult::CapacityExceeded
                    ? TargetFireStatus::TargetMatchCapacityExceeded
                    : TargetFireStatus::EntitySearchFailed;
                return report;
            }
        }
        if (target_name && target_name[0] != '\0') {
            const TargetCollectionResult collection =
                collect_targetname_matches(target_name, target_matches, target_count);
            if (collection != TargetCollectionResult::Success) {
                report.status = collection == TargetCollectionResult::CapacityExceeded
                    ? TargetFireStatus::TargetMatchCapacityExceeded
                    : TargetFireStatus::EntitySearchFailed;
                return report;
            }
        }

        // Snapshot both sets before mutating the world. killtarget is applied
        // first; any overlapping target handles are stale by the time the
        // target callbacks run and are safely skipped.
        for (std::size_t i = 0; i < kill_count; ++i) {
            if (lifecycle_.remove_entity(kill_matches[i]))
                ++report.kill_targets_removed;
            else
                ++report.kill_target_remove_failures;
        }

        report.target_matches = target_count;
        for (std::size_t i = 0; i < target_count; ++i) {
            const EntityEventDispatchResultE4C85F3 dispatched =
                classes_.dispatch_target_use(
                    target_matches[i], activator, source, use_type, value,
                    lifecycle_);
            if (dispatched == EntityEventDispatchResultE4C85F3::Dispatched)
                ++report.target_callbacks_dispatched;
            else
                ++report.target_callbacks_skipped;
        }
        report.status = TargetFireStatus::Completed;
        return report;
    }

    std::size_t live_object_count() const noexcept {
        return private_objects_.active_count();
    }

private:
    enum class TargetCollectionResult {
        Success,
        SearchFailed,
        CapacityExceeded
    };

    TargetCollectionResult collect_targetname_matches(
        const char* targetname,
        EntityHandleE4C85F3 (&output)[MaxTargetMatches],
        std::size_t& count) const noexcept {
        count = 0;
        EntityHandleE4C85F3 cursor{};
        for (;;) {
            EntityHandleE4C85F3 found{};
            bool has_match = false;
            if (!lifecycle_.find_entity_by_string(
                    cursor, "targetname", targetname, found, has_match))
                return TargetCollectionResult::SearchFailed;
            if (!has_match) return TargetCollectionResult::Success;
            if (cursor.edict == found.edict)
                return TargetCollectionResult::SearchFailed;
            if (count >= MaxTargetMatches)
                return TargetCollectionResult::CapacityExceeded;
            output[count++] = found;
            cursor = found;
        }
    }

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
    KillTargetRegistry kill_targets_{};
    bool classes_initialized_ = false;
};

} // namespace hlsdk_rewrite::abi
