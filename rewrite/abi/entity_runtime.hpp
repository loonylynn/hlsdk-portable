#pragma once

#include "abi/entity_class_registry.hpp"
#include "abi/entity_object_factory.hpp"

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
template <std::size_t PrivateCapacity, std::size_t ClassCapacity>
class EntityRuntimeE4C85F3 final {
public:
    using PrivateRegistry = PrivateObjectRegistryE4C85F3<PrivateCapacity>;
    using ClassRegistry = EntityClassRegistryE4C85F3<ClassCapacity>;
    using ClassDefinition = typename ClassRegistry::Definition;
    using ClassRegistrationResult = EntityRuntimeClassInitResultE4C85F3;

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

    template <typename T>
    EntityObjectFactoryE4C85F3<T, PrivateCapacity> factory() noexcept {
        return EntityObjectFactoryE4C85F3<T, PrivateCapacity>(
            lifecycle_, private_objects_);
    }

    EntityDispatchResultE4C85F3 dispatch_spawn(
        EdictE4C85F3* edict) const noexcept {
        if (!lifecycle_.valid())
            return EntityDispatchResultE4C85F3::MissingClassnameService;
        if (!classes_initialized_)
            return EntityDispatchResultE4C85F3::ClassesNotInitialized;
        const EntityHandleE4C85F3 handle = lifecycle_.capture(edict);
        if (!handle) return EntityDispatchResultE4C85F3::InvalidEntity;
        return classes_.dispatch_spawn(handle, lifecycle_);
    }

    bool on_free_private_data(EdictE4C85F3* edict) noexcept {
        return private_objects_.on_free_ent_private_data(edict);
    }

    // GameShutdown may retire the runtime only after the engine has delivered
    // OnFree for every registered object. Never discard live destructor records.
    bool shutdown() noexcept {
        if (private_objects_.active_count() != 0) return false;
        classes_.clear();
        classes_initialized_ = false;
        lifecycle_.bind(nullptr);
        return true;
    }

    std::size_t live_object_count() const noexcept {
        return private_objects_.active_count();
    }

private:
    EntityLifecycleE4C85F3 lifecycle_;
    PrivateRegistry private_objects_{};
    ClassRegistry classes_{};
    bool classes_initialized_ = false;
};

} // namespace hlsdk_rewrite::abi
