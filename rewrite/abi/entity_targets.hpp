#pragma once

#include "abi/entity_lifecycle.hpp"

#include <cstddef>

namespace hlsdk_rewrite::abi {

enum class EntityTargetFireStatusE4C85F3 {
    Completed,
    ClassesNotInitialized,
    InvalidSource,
    InvalidActivator,
    MissingEngineServices,
    MissingFindService,
    EntitySearchFailed,
    TargetMatchCapacityExceeded
};

struct EntityTargetFireReportE4C85F3 {
    EntityTargetFireStatusE4C85F3 status =
        EntityTargetFireStatusE4C85F3::InvalidSource;
    std::size_t kill_targets_removed = 0;
    std::size_t kill_target_remove_failures = 0;
    std::size_t target_matches = 0;
    std::size_t target_callbacks_dispatched = 0;
    std::size_t target_callbacks_skipped = 0;
};

// killtarget is map metadata, not an entvars member. Store only its engine
// string handle, keyed by the full edict/serial identity. Engine string-pool
// memory is owned by Xash; this registry owns only the small relationship map.
template <std::size_t Capacity>
class EntityKillTargetRegistryE4C85F3 final {
    static_assert(Capacity > 0,
                  "Killtarget registry capacity must be non-zero.");

public:
    bool set(EntityHandleE4C85F3 owner,
             EngineStringHandle killtarget) noexcept {
        if (!owner || killtarget == 0) return false;
        Entry* entry = find(owner);
        if (!entry) entry = first_available_or_stale(owner);
        if (!entry) return false;
        entry->owner = owner;
        entry->killtarget = killtarget;
        entry->active = true;
        return true;
    }

    bool get(EntityHandleE4C85F3 owner,
             EngineStringHandle& output) const noexcept {
        output = 0;
        if (!owner) return false;
        const Entry* entry = find(owner);
        if (!entry) return false;
        output = entry->killtarget;
        return output != 0;
    }

    void clear(EntityHandleE4C85F3 owner) noexcept {
        if (!owner) return;
        Entry* entry = find(owner);
        if (entry) *entry = {};
    }

    void clear_edict(const EdictE4C85F3* edict) noexcept {
        if (!edict) return;
        for (Entry& entry : entries_) {
            if (entry.active && entry.owner.edict == edict)
                entry = {};
        }
    }

    void clear_all() noexcept {
        for (Entry& entry : entries_) entry = {};
    }

    std::size_t size() const noexcept {
        std::size_t count = 0;
        for (const Entry& entry : entries_)
            if (entry.active) ++count;
        return count;
    }

private:
    struct Entry {
        EntityHandleE4C85F3 owner{};
        EngineStringHandle killtarget = 0;
        bool active = false;
    };

    Entry* find(EntityHandleE4C85F3 owner) noexcept {
        for (Entry& entry : entries_) {
            if (entry.active && entry.owner.edict == owner.edict &&
                entry.owner.serial == owner.serial)
                return &entry;
        }
        return nullptr;
    }

    const Entry* find(EntityHandleE4C85F3 owner) const noexcept {
        for (const Entry& entry : entries_) {
            if (entry.active && entry.owner.edict == owner.edict &&
                entry.owner.serial == owner.serial)
                return &entry;
        }
        return nullptr;
    }

    Entry* first_available_or_stale(EntityHandleE4C85F3 new_owner) noexcept {
        for (Entry& entry : entries_) {
            if (!entry.active) return &entry;
            // Edict slots are reused with a new serial. Reclaim the old
            // relationship instead of leaking capacity across map churn.
            if (entry.owner.edict == new_owner.edict &&
                entry.owner.serial != new_owner.serial)
                return &entry;
        }
        return nullptr;
    }

    Entry entries_[Capacity]{};
};

} // namespace hlsdk_rewrite::abi
