#pragma once

#include "abi/entity_lifecycle.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace hlsdk_rewrite::abi {

// The engine owns the private-data allocation. This registry owns only the
// responsibility to invoke a registered C++ object's destructor exactly once.
template <std::size_t Capacity>
class PrivateObjectRegistryE4C85F3 final {
    static_assert(Capacity > 0, "Private-object registry capacity must be non-zero.");

public:
    using Destructor = void (*)(void*) noexcept;

    struct Registration {
        EdictE4C85F3* edict = nullptr;
        std::int32_t serial = 0;
        void* private_data = nullptr;
        void* object = nullptr;
        Destructor destructor = nullptr;
        bool active = false;
    };

    bool register_object(EntityHandleE4C85F3 handle,
                         void* private_data,
                         void* object,
                         Destructor destructor) noexcept {
        if (!handle.edict || !private_data || object != private_data || !destructor)
            return false;

        // Registration is allowed only while the exact engine slot and its
        // current engine-owned private-data block are still attached.
        if (handle.edict->free != 0 ||
            handle.edict->serialnumber != handle.serial ||
            handle.edict->pvPrivateData != private_data)
            return false;

        std::size_t free_slot = Capacity;
        for (std::size_t i = 0; i < Capacity; ++i) {
            const Registration& entry = entries_[i];
            if (!entry.active) {
                if (free_slot == Capacity) free_slot = i;
                continue;
            }

            // One root C++ object, placement-constructed at the beginning of
            // each engine-owned private-data block. This avoids ambiguous
            // destruction ordering and accidental double ownership.
            if (entry.edict == handle.edict ||
                entry.private_data == private_data ||
                entry.object == object)
                return false;
        }

        if (free_slot == Capacity) return false;
        entries_[free_slot] = {
            handle.edict, handle.serial, private_data, object, destructor, true
        };
        return true;
    }

    // Called by the NEW_DLL_FUNCTIONS OnFreeEntPrivateData adapter. Xash calls
    // this before releasing or replacing pvPrivateData. Do not reject edict->free:
    // the engine may invoke this while reinitializing a previously free slot.
    bool on_free_ent_private_data(EdictE4C85F3* edict) noexcept {
        if (!edict || !edict->pvPrivateData) return false;
        return destroy_matching(edict, edict->serialnumber, edict->pvPrivateData);
    }

    // Optional explicit destruction while the entity is still live. The
    // registration is removed before the destructor runs, so a later engine
    // callback cannot invoke it a second time.
    bool destroy_now(EntityHandleE4C85F3 handle, void* private_data) noexcept {
        if (!handle.edict || handle.edict->free != 0 ||
            handle.edict->serialnumber != handle.serial ||
            handle.edict->pvPrivateData != private_data)
            return false;
        return destroy_matching(handle.edict, handle.serial, private_data);
    }

    std::size_t active_count() const noexcept {
        std::size_t count = 0;
        for (const Registration& entry : entries_)
            if (entry.active) ++count;
        return count;
    }

    bool contains(EntityHandleE4C85F3 handle, void* private_data) const noexcept {
        if (!handle.edict || !private_data) return false;
        for (const Registration& entry : entries_) {
            if (entry.active && entry.edict == handle.edict &&
                entry.serial == handle.serial &&
                entry.private_data == private_data)
                return true;
        }
        return false;
    }

private:
    bool destroy_matching(EdictE4C85F3* edict,
                          std::int32_t serial,
                          void* private_data) noexcept {
        for (Registration& entry : entries_) {
            if (!entry.active || entry.edict != edict ||
                entry.serial != serial || entry.private_data != private_data)
                continue;

            // Copy what is needed, then retire the registration BEFORE calling
            // user code. A re-entrant callback therefore cannot double-destroy.
            void* object = entry.object;
            Destructor destructor = entry.destructor;
            entry = {};
            destructor(object);
            return true;
        }
        return false;
    }

    std::array<Registration, Capacity> entries_{};
};

} // namespace hlsdk_rewrite::abi
