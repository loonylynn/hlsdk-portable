#pragma once

#include "abi/entity_lifecycle.hpp"
#include "abi/server_api.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hlsdk_rewrite::abi {

enum class EntityKeyValueCaptureResultE4C85F3 {
    Captured,
    DuplicateCaptured,
    ClassesNotInitialized,
    InvalidEntity,
    InvalidInput,
    InvalidClassname,
    InvalidKey,
    ClassnameTooLong,
    KeyTooLong,
    ValueTooLong,
    ClassnameMismatch,
    EntityCapacityExceeded,
    PropertyCapacityExceeded
};

// Bounded, allocation-free map property collector. The engine retains
// ownership of the edict; this store only keeps copied text until Spawn has
// consumed it or the runtime is shut down.
template <std::size_t EntityCapacity, std::size_t PropertiesPerEntity,
          std::size_t MaxClassnameLength = 64,
          std::size_t MaxKeyLength = 64,
          std::size_t MaxValueLength = 256>
class EntityKeyValueStoreE4C85F3 final {
    static_assert(EntityCapacity > 0, "KeyValue entity capacity must be non-zero.");
    static_assert(PropertiesPerEntity > 0,
                  "Each entity must have at least one property slot.");
    static_assert(MaxClassnameLength > 1 && MaxKeyLength > 1 &&
                  MaxValueLength > 0,
                  "String buffers must have room for the required text.");

public:
    using CaptureResult = EntityKeyValueCaptureResultE4C85F3;

    CaptureResult capture(EntityHandleE4C85F3 handle,
                          const KeyValueDataE4C85F3& data,
                          const EntityLifecycleE4C85F3& lifecycle) noexcept {
        if (!lifecycle.resolve(handle)) return CaptureResult::InvalidEntity;
        if (!data.szClassName || !data.szKeyName || !data.szValue)
            return CaptureResult::InvalidInput;

        char classname[MaxClassnameLength]{};
        char key[MaxKeyLength]{};
        char value[MaxValueLength]{};

        if (!copy_bounded(classname, data.szClassName, MaxClassnameLength))
            return data.szClassName[0] == '\0'
                ? CaptureResult::InvalidClassname
                : CaptureResult::ClassnameTooLong;
        if (classname[0] == '\0') return CaptureResult::InvalidClassname;

        if (!copy_bounded(key, data.szKeyName, MaxKeyLength))
            return data.szKeyName[0] == '\0'
                ? CaptureResult::InvalidKey
                : CaptureResult::KeyTooLong;
        if (key[0] == '\0') return CaptureResult::InvalidKey;

        if (!copy_bounded(value, data.szValue, MaxValueLength))
            return CaptureResult::ValueTooLong;

        Slot* slot = find(handle);
        if (slot && std::strcmp(slot->classname, classname) != 0)
            return CaptureResult::ClassnameMismatch;

        if (!slot) {
            slot = first_available();
            if (!slot) return CaptureResult::EntityCapacityExceeded;
        }

        bool duplicate_key = false;
        if (slot->active) {
            for (std::size_t i = 0; i < slot->property_count; ++i) {
                if (std::strcmp(slot->properties[i].key, key) == 0) {
                    duplicate_key = true;
                    break;
                }
            }
            if (slot->property_count >= PropertiesPerEntity)
                return CaptureResult::PropertyCapacityExceeded;
        }

        if (!slot->active) {
            slot->edict = handle.edict;
            slot->serial = handle.serial;
            copy_text(slot->classname, classname);
            slot->property_count = 0;
            slot->active = true;
        }

        Property& property = slot->properties[slot->property_count++];
        copy_text(property.key, key);
        copy_text(property.value, value);
        return duplicate_key ? CaptureResult::DuplicateCaptured
                             : CaptureResult::Captured;
    }

    bool get(EntityHandleE4C85F3 handle, const char* key,
             const char*& value) const noexcept {
        value = nullptr;
        if (!key || key[0] == '\0') return false;
        const Slot* slot = find(handle);
        if (!slot) return false;
        // Scalar convenience lookup returns the latest occurrence. The
        // backing property sequence still retains every duplicate in order.
        for (std::size_t i = slot->property_count; i > 0; --i) {
            const Property& property = slot->properties[i - 1];
            if (std::strcmp(property.key, key) == 0) {
                value = property.value;
                return true;
            }
        }
        return false;
    }

    const char* classname(EntityHandleE4C85F3 handle) const noexcept {
        const Slot* slot = find(handle);
        return slot ? slot->classname : nullptr;
    }

    bool property_at(EntityHandleE4C85F3 handle, std::size_t index,
                      const char*& key, const char*& value) const noexcept {
        key = nullptr;
        value = nullptr;
        const Slot* slot = find(handle);
        if (!slot || index >= slot->property_count) return false;
        key = slot->properties[index].key;
        value = slot->properties[index].value;
        return true;
    }

    std::size_t property_count(EntityHandleE4C85F3 handle) const noexcept {
        const Slot* slot = find(handle);
        return slot ? slot->property_count : 0;
    }

    bool contains(EntityHandleE4C85F3 handle) const noexcept {
        return find(handle) != nullptr;
    }

    bool clear(EntityHandleE4C85F3 handle) noexcept {
        Slot* slot = find(handle);
        if (!slot) return false;
        *slot = {};
        return true;
    }

    // Called on entity retirement even if that edict never acquired private
    // data, so pending map properties cannot outlive an engine edict slot.
    bool clear_edict(const EdictE4C85F3* edict) noexcept {
        if (!edict) return false;
        bool cleared = false;
        for (auto& slot : slots_) {
            if (slot.active && slot.edict == edict) {
                slot = {};
                cleared = true;
            }
        }
        return cleared;
    }

    void clear_all() noexcept {
        for (auto& slot : slots_) slot = {};
    }

    std::size_t active_entity_count() const noexcept {
        prune_stale_slots();
        std::size_t count = 0;
        for (const auto& slot : slots_) {
            if (slot.active) ++count;
        }
        return count;
    }

private:
    struct Property {
        char key[MaxKeyLength]{};
        char value[MaxValueLength]{};
    };

    struct Slot {
        EdictE4C85F3* edict = nullptr;
        std::int32_t serial = 0;
        char classname[MaxClassnameLength]{};
        Property properties[PropertiesPerEntity]{};
        std::size_t property_count = 0;
        bool active = false;
    };

    static bool copy_bounded(char* destination, const char* source,
                             std::size_t capacity) noexcept {
        if (!destination || !source || capacity == 0) return false;
        std::size_t length = 0;
        while (length < capacity && source[length] != '\0') ++length;
        if (length >= capacity) return false;
        std::memcpy(destination, source, length);
        destination[length] = '\0';
        return true;
    }

    template <std::size_t N>
    static void copy_text(char (&destination)[N], const char* source) noexcept {
        std::size_t length = 0;
        while (length + 1 < N && source[length] != '\0') ++length;
        std::memcpy(destination, source, length);
        destination[length] = '\0';
    }

    void prune_stale_slots() const noexcept {
        for (auto& slot : slots_) {
            if (slot.active &&
                (!slot.edict || slot.edict->free != 0 ||
                 slot.edict->serialnumber != slot.serial))
                slot = {};
        }
    }

    Slot* first_available() noexcept {
        prune_stale_slots();
        for (auto& slot : slots_) {
            if (!slot.active) return &slot;
        }
        return nullptr;
    }

    Slot* find(EntityHandleE4C85F3 handle) noexcept {
        if (!handle.edict) return nullptr;
        for (auto& slot : slots_) {
            if (!slot.active || slot.edict != handle.edict) continue;

            // First determine whether the stored record still belongs to the
            // edict's current generation. Retire that record if the engine has
            // freed or reused the edict slot.
            if (handle.edict->free != 0 ||
                handle.edict->serialnumber != slot.serial) {
                slot = {};
                return nullptr;
            }

            // A caller may itself hold an old handle. Reject it without
            // disturbing properties belonging to the edict's newer generation.
            return slot.serial == handle.serial ? &slot : nullptr;
        }
        return nullptr;
    }

    const Slot* find(EntityHandleE4C85F3 handle) const noexcept {
        if (!handle.edict) return nullptr;
        for (auto& slot : slots_) {
            if (!slot.active || slot.edict != handle.edict) continue;
            if (handle.edict->free != 0 ||
                handle.edict->serialnumber != slot.serial) {
                slot = {};
                return nullptr;
            }
            return slot.serial == handle.serial ? &slot : nullptr;
        }
        return nullptr;
    }

    // Lookups and capacity queries may lazily retire records after Xash changes
    // an edict's serial. The array is mutable only for this housekeeping; the
    // stored properties are never modified by a successful const lookup.
    mutable Slot slots_[EntityCapacity]{};
};

} // namespace hlsdk_rewrite::abi
