#pragma once

#include "abi/entity_class_registry.hpp"
#include "abi/entity_object_factory.hpp"

#include <cstddef>

namespace hlsdk_rewrite::abi {

// Module-owned composition root for the engine-facing entity services.
// The engine owns edicts/private-data blocks; this runtime owns the registries
// and coordinates callbacks while the module remains loaded.
template <std::size_t PrivateCapacity, std::size_t ClassCapacity>
class EntityRuntimeE4C85F3 final {
public:
    using PrivateRegistry = PrivateObjectRegistryE4C85F3<PrivateCapacity>;
    using ClassRegistry = EntityClassRegistryE4C85F3<ClassCapacity>;
    using ClassCallback = typename ClassRegistry::Callback;

    EntityRuntimeE4C85F3() noexcept : lifecycle_(nullptr) {}

    EntityRuntimeE4C85F3(const EntityRuntimeE4C85F3&) = delete;
    EntityRuntimeE4C85F3& operator=(const EntityRuntimeE4C85F3&) = delete;
    EntityRuntimeE4C85F3(EntityRuntimeE4C85F3&&) = delete;
    EntityRuntimeE4C85F3& operator=(EntityRuntimeE4C85F3&&) = delete;

    void bind_engine(const XashEngineFunctionsE4C85F3* functions) noexcept {
        lifecycle_.bind(functions);
    }

    bool initialized() const noexcept { return lifecycle_.valid(); }

    EntityLifecycleE4C85F3& lifecycle() noexcept { return lifecycle_; }
    const EntityLifecycleE4C85F3& lifecycle() const noexcept { return lifecycle_; }

    PrivateRegistry& private_objects() noexcept { return private_objects_; }
    const PrivateRegistry& private_objects() const noexcept { return private_objects_; }

    ClassRegistry& classes() noexcept { return classes_; }
    const ClassRegistry& classes() const noexcept { return classes_; }

    template <typename T>
    EntityObjectFactoryE4C85F3<T, PrivateCapacity> factory() noexcept {
        return EntityObjectFactoryE4C85F3<T, PrivateCapacity>(
            lifecycle_, private_objects_);
    }

    bool register_class(const char* classname, ClassCallback construct,
                        ClassCallback spawn, void* context = nullptr) noexcept {
        return classes_.register_class(classname, construct, spawn, context);
    }

    EntityDispatchResultE4C85F3 dispatch_spawn(
        EdictE4C85F3* edict) const noexcept {
        if (!lifecycle_.valid())
            return EntityDispatchResultE4C85F3::MissingClassnameService;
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
};

} // namespace hlsdk_rewrite::abi
