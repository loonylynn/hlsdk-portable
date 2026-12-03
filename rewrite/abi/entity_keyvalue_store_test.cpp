#include "abi/entity_keyvalue_store.hpp"

#include <cstddef>
#include <cstring>
#include <iostream>

namespace abi = hlsdk_rewrite::abi;

namespace {
bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
} // namespace

int main() {
    abi::XashEngineFunctionsE4C85F3 functions{};
    abi::EntityLifecycleE4C85F3 lifecycle(&functions);
    abi::EntityKeyValueStoreE4C85F3<2, 3, 32, 16, 16> store;

    abi::EdictE4C85F3 first{};
    abi::EdictE4C85F3 second{};
    abi::EdictE4C85F3 third{};
    first.free = second.free = third.free = 0;
    first.serialnumber = 11;
    second.serialnumber = 12;
    third.serialnumber = 13;
    const abi::EntityHandleE4C85F3 first_handle{&first, 11};
    const abi::EntityHandleE4C85F3 second_handle{&second, 12};
    const abi::EntityHandleE4C85F3 third_handle{&third, 13};

    abi::KeyValueDataE4C85F3 data{
        const_cast<char*>("test_entity"),
        const_cast<char*>("health"),
        const_cast<char*>("100"),
        0
    };

    if (store.capture(first_handle, data, lifecycle) !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        store.active_entity_count() != 1 ||
        store.property_count(first_handle) != 1 ||
        std::strcmp(store.classname(first_handle), "test_entity") != 0)
        return fail("initial entity classname/property capture failed") ? 0 : 1;

    data.szValue = const_cast<char*>("200");
    if (store.capture(first_handle, data, lifecycle) !=
            abi::EntityKeyValueCaptureResultE4C85F3::DuplicateCaptured ||
        store.property_count(first_handle) != 2)
        return fail("duplicate property occurrence was not preserved") ? 0 : 1;

    const char* value = nullptr;
    if (!store.get(first_handle, "health", value) ||
        !value || std::strcmp(value, "200") != 0)
        return fail("duplicate key did not preserve the latest value") ? 0 : 1;

    const char* ordered_key = nullptr;
    const char* ordered_value = nullptr;
    if (!store.property_at(first_handle, 0, ordered_key, ordered_value) ||
        std::strcmp(ordered_key, "health") != 0 ||
        std::strcmp(ordered_value, "100") != 0 ||
        !store.property_at(first_handle, 1, ordered_key, ordered_value) ||
        std::strcmp(ordered_key, "health") != 0 ||
        std::strcmp(ordered_value, "200") != 0 ||
        store.property_at(first_handle, 2, ordered_key, ordered_value))
        return fail("ordered duplicate property enumeration did not preserve each occurrence") ? 0 : 1;

    data.szKeyName = const_cast<char*>("targetname");
    data.szValue = const_cast<char*>("door_a");
    if (store.capture(first_handle, data, lifecycle) !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        store.property_count(first_handle) != 3)
        return fail("second distinct property was not captured") ? 0 : 1;

    data.szKeyName = const_cast<char*>("third_key");
    data.szValue = const_cast<char*>("overflow");
    if (store.capture(first_handle, data, lifecycle) !=
            abi::EntityKeyValueCaptureResultE4C85F3::PropertyCapacityExceeded ||
        store.property_count(first_handle) != 3)
        return fail("per-entity property capacity was not enforced atomically") ? 0 : 1;

    data.szClassName = const_cast<char*>("another_class");
    data.szKeyName = const_cast<char*>("key");
    data.szValue = const_cast<char*>("value");
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::ClassnameMismatch)
        return fail("one edict accepted multiple map classnames") ? 0 : 1;
    data.szClassName = const_cast<char*>("test_entity");

    data.szClassName = const_cast<char*>("this_classname_is_far_too_long_for_this_buffer");
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::ClassnameTooLong)
        return fail("overlong classname was accepted") ? 0 : 1;
    data.szClassName = const_cast<char*>("test_entity");

    data.szKeyName = const_cast<char*>("a_key_name_that_is_too_long");
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::KeyTooLong)
        return fail("overlong key was accepted") ? 0 : 1;

    data.szKeyName = const_cast<char*>("key");
    data.szValue = const_cast<char*>("a_value_that_is_too_long");
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::ValueTooLong)
        return fail("overlong value was accepted") ? 0 : 1;

    data.szValue = const_cast<char*>("value");
    data.szKeyName = nullptr;
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::InvalidInput)
        return fail("null key pointer was accepted") ? 0 : 1;
    data.szKeyName = const_cast<char*>("");
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::InvalidKey)
        return fail("empty key was accepted") ? 0 : 1;

    data.szKeyName = const_cast<char*>("key");
    data.szClassName = const_cast<char*>("");
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::InvalidClassname)
        return fail("empty classname was accepted") ? 0 : 1;
    data.szClassName = const_cast<char*>("test_entity");

    data.szValue = nullptr;
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::InvalidInput)
        return fail("null property text pointer was accepted") ? 0 : 1;
    data.szValue = const_cast<char*>("value");

    first.free = 1;
    if (store.capture(first_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::InvalidEntity)
        return fail("freed edict accepted keyvalue input") ? 0 : 1;
    if (store.contains(first_handle) ||
        store.property_count(first_handle) != 0 ||
        store.classname(first_handle) != nullptr ||
        store.get(first_handle, "health", value) || value != nullptr ||
        store.property_at(first_handle, 0, ordered_key, ordered_value) ||
        store.clear(first_handle))
        return fail("freed edict still exposed pending map properties") ? 0 : 1;

    first.free = 0;
    ++first.serialnumber;
    value = nullptr;
    if (store.contains(first_handle) ||
        store.property_count(first_handle) != 0 ||
        store.classname(first_handle) != nullptr ||
        store.get(first_handle, "health", value) || value != nullptr ||
        store.property_at(first_handle, 0, ordered_key, ordered_value) ||
        store.clear(first_handle) ||
        store.active_entity_count() != 0)
        return fail("stale serial handle exposed properties or retained its obsolete slot") ? 0 : 1;

    // The same edict storage now represents a new entity generation. Its
    // property capture must reclaim the obsolete slot instead of exhausting
    // the fixed-capacity table.
    const abi::EntityHandleE4C85F3 reused_handle{
        &first, first.serialnumber
    };
    data.szKeyName = const_cast<char*>("reused_key");
    data.szValue = const_cast<char*>("fresh_value");
    if (store.capture(reused_handle, data, lifecycle) !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        !store.contains(reused_handle) ||
        store.property_count(reused_handle) != 1 ||
        !store.get(reused_handle, "reused_key", value) ||
        !value || std::strcmp(value, "fresh_value") != 0)
        return fail("reused edict could not reclaim its stale KeyValue slot") ? 0 : 1;

    // An old handle must not be able to observe or erase properties belonging
    // to the new serial generation.
    value = nullptr;
    if (store.contains(first_handle) ||
        store.get(first_handle, "reused_key", value) || value != nullptr ||
        !store.contains(reused_handle) ||
        !store.get(reused_handle, "reused_key", value) ||
        !value || std::strcmp(value, "fresh_value") != 0)
        return fail("stale handle disturbed the new edict generation's properties") ? 0 : 1;

    if (store.capture(second_handle, data, lifecycle) !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        store.active_entity_count() != 2)
        return fail("second entity property capture failed") ? 0 : 1;

    if (store.capture(third_handle, data, lifecycle) !=
        abi::EntityKeyValueCaptureResultE4C85F3::EntityCapacityExceeded)
        return fail("entity slot capacity was not enforced") ? 0 : 1;

    if (!store.clear_edict(&first) || store.contains(first_handle) ||
        store.active_entity_count() != 1 ||
        store.capture(third_handle, data, lifecycle) !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured)
        return fail("edict retirement did not release its property slot") ? 0 : 1;

    if (!store.clear(second_handle) || store.contains(second_handle))
        return fail("single-entity property clear failed") ? 0 : 1;
    store.clear_all();
    if (store.active_entity_count() != 0)
        return fail("clear-all did not release every property slot") ? 0 : 1;

    std::cout << "Entity KeyValue store passed: bounded capture, ordered duplicate key preservation with latest-value lookup, "
                 "class consistency, malformed/oversized input rejection, per-entity and entity "
                 "capacity, stale-handle isolation, edict-generation slot reclamation and cleanup.\n";
    return 0;
}
