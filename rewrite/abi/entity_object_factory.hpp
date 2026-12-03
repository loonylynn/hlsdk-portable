#pragma once

#include "abi/private_object_registry.hpp"

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

namespace hlsdk_rewrite::abi {

// Type-specific construction/access for one root object in engine-owned
// private data. The engine still owns and releases the backing allocation.
template <typename T, std::size_t Capacity>
class EntityObjectFactoryE4C85F3 final {
    static_assert(std::is_object<T>::value, "Entity root type must be an object.");
    static_assert(!std::is_array<T>::value, "Entity root type cannot be an array.");
    static_assert(alignof(T) <= alignof(std::max_align_t),
                  "Over-aligned entity objects are not supported by this ABI slice.");

public:
    using Registry = PrivateObjectRegistryE4C85F3<Capacity>;

    EntityObjectFactoryE4C85F3(EntityLifecycleE4C85F3& lifecycle,
                               Registry& registry) noexcept
        : lifecycle_(lifecycle), registry_(registry) {}

    template <typename... Args>
    T* construct(EntityHandleE4C85F3 handle, Args&&... args) noexcept {
        static_assert(std::is_nothrow_constructible<T, Args&&...>::value,
                      "Entity root constructors must be noexcept.");
        static_assert(std::is_nothrow_destructible<T>::value,
                      "Entity root destructors must be noexcept.");

        if (!lifecycle_.resolve(handle) ||
            handle.edict->pvPrivateData != nullptr ||
            !lifecycle_.can_free_private_data())
            return nullptr;

        void* storage = nullptr;
        if (!lifecycle_.allocate_private_data(handle, sizeof(T), storage))
            return nullptr;

        // The engine allocation is authoritative. Do not construct if its
        // returned pointer is not the block attached to this exact edict.
        if (!storage || handle.edict->pvPrivateData != storage)
            return nullptr;
        if ((reinterpret_cast<std::uintptr_t>(storage) % alignof(T)) != 0) {
            (void)lifecycle_.free_private_data(handle);
            return nullptr;
        }

        T* object = ::new (storage) T(std::forward<Args>(args)...);
        if (!registry_.register_object(handle, storage, object, &destroy_root)) {
            object->~T();
            (void)lifecycle_.free_private_data(handle);
            return nullptr;
        }
        return object;
    }

    T* get(EntityHandleE4C85F3 handle) const noexcept {
        if (!lifecycle_.resolve(handle)) return nullptr;
        void* storage = handle.edict->pvPrivateData;
        if (!storage || !registry_.contains(handle, storage) ||
            (reinterpret_cast<std::uintptr_t>(storage) % alignof(T)) != 0)
            return nullptr;
        return std::launder(static_cast<T*>(storage));
    }

    // Explicit release destroys the registered C++ root first, then asks the
    // engine to release its own block. The later OnFree callback is harmless
    // because destroy_now retires the registration before invoking the dtor.
    bool release(EntityHandleE4C85F3 handle) noexcept {
        if (!lifecycle_.resolve(handle) || !lifecycle_.can_free_private_data())
            return false;
        void* storage = handle.edict->pvPrivateData;
        if (!storage || !registry_.destroy_now(handle, storage))
            return false;
        return lifecycle_.free_private_data(handle);
    }

private:
    static void destroy_root(void* object) noexcept {
        static_cast<T*>(object)->~T();
    }

    EntityLifecycleE4C85F3& lifecycle_;
    Registry& registry_;
};

} // namespace hlsdk_rewrite::abi
