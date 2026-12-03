#include "abi/entity_properties.hpp"

#include <cmath>
#include <cstring>
#include <iostream>

namespace abi = hlsdk_rewrite::abi;

namespace {
bool fail(const char* message) {
    std::cerr << "FAIL: " << message << '\n';
    return false;
}
}

int main() {
    abi::XashEngineFunctionsE4C85F3 functions{};
    abi::EntityLifecycleE4C85F3 lifecycle(&functions);
    using Store = abi::EntityKeyValueStoreE4C85F3<2, 12, 48, 32, 128>;
    Store store;

    abi::EdictE4C85F3 edict{};
    edict.free = 0;
    edict.serialnumber = 91;
    const abi::EntityHandleE4C85F3 handle{&edict, 91};

    auto capture = [&](const char* key, const char* value) {
        abi::KeyValueDataE4C85F3 data{
            const_cast<char*>("func_door"),
            const_cast<char*>(key),
            const_cast<char*>(value),
            0
        };
        return store.capture(handle, data, lifecycle);
    };

    if (capture("targetname", "door_main") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        capture("spawnflags", "17") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        capture("speed", "125.5") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        capture("starts_open", "TrUe") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        capture("origin", "128.0 -32 4.5") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured)
        return fail("representative map properties could not be captured") ? 0 : 1;

    abi::EntityPropertyReaderE4C85F3<Store> reader(store, handle);
    const char* name = nullptr;
    int flags = 0;
    float speed = 0.0f;
    bool starts_open = false;
    float origin[3]{};

    if (!reader.valid() ||
        reader.string("targetname", name) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed ||
        !name || std::strcmp(name, "door_main") != 0 ||
        reader.integer("spawnflags", flags) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed || flags != 17 ||
        reader.floating("speed", speed) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed ||
        std::fabs(speed - 125.5f) > 0.001f ||
        reader.boolean("starts_open", starts_open) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed || !starts_open ||
        reader.vector3("origin", origin) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed ||
        std::fabs(origin[0] - 128.0f) > 0.001f ||
        std::fabs(origin[1] + 32.0f) > 0.001f ||
        std::fabs(origin[2] - 4.5f) > 0.001f)
        return fail("typed string/integer/float/boolean/vector access failed") ? 0 : 1;

    const abi::EntityPropertyRuleE4C85F3 rules[] = {
        {"targetname", abi::EntityPropertyTypeE4C85F3::String, true, nullptr},
        {"spawnflags", abi::EntityPropertyTypeE4C85F3::Integer, false, "0"},
        {"speed", abi::EntityPropertyTypeE4C85F3::Float, false, "100"},
        {"starts_open", abi::EntityPropertyTypeE4C85F3::Boolean, false, "false"},
        {"origin", abi::EntityPropertyTypeE4C85F3::Vector3, true, nullptr},
        {"wait", abi::EntityPropertyTypeE4C85F3::Float, false, "3"}
    };
    const char* failed_key = nullptr;
    if (decltype(reader)::validate_schema(reader, rules,
            sizeof(rules) / sizeof(rules[0]), failed_key) !=
            abi::EntityPropertySchemaResultE4C85F3::Valid ||
        failed_key != nullptr)
        return fail("valid class-specific schema with defaults was rejected") ? 0 : 1;

    const char* default_wait = nullptr;
    int default_spawnflags = -1;
    float default_speed = -1.0f;
    bool default_starts_open = true;
    float default_origin[3] = {9.0f, 9.0f, 9.0f};
    if (!reader.raw_or_default("wait", "3", default_wait) ||
        std::strcmp(default_wait, "3") != 0 ||
        !reader.raw_or_default("speed", "100", default_wait) ||
        std::strcmp(default_wait, "125.5") != 0 ||
        decltype(reader)::parse_integer_text("0", default_spawnflags) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed ||
        default_spawnflags != 0 ||
        decltype(reader)::parse_float_text("100", default_speed) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed ||
        std::fabs(default_speed - 100.0f) > 0.001f ||
        decltype(reader)::parse_boolean_text("false", default_starts_open) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed ||
        default_starts_open ||
        decltype(reader)::parse_vector3_text("0 0 0", default_origin) !=
            abi::EntityPropertyParseResultE4C85F3::Parsed ||
        default_origin[0] != 0.0f || default_origin[1] != 0.0f ||
        default_origin[2] != 0.0f)
        return fail("missing/default retrieval or textual default conversion failed") ? 0 : 1;

    const abi::EntityPropertyRuleE4C85F3 missing_required[] = {
        {"missing_required", abi::EntityPropertyTypeE4C85F3::String, true, nullptr}
    };
    if (decltype(reader)::validate_schema(reader, missing_required, 1,
            failed_key) != abi::EntityPropertySchemaResultE4C85F3::MissingRequired ||
        !failed_key || std::strcmp(failed_key, "missing_required") != 0)
        return fail("missing required property was not identified") ? 0 : 1;

    const abi::EntityPropertyRuleE4C85F3 required_with_default[] = {
        {"required_but_absent", abi::EntityPropertyTypeE4C85F3::Integer, true, "5"}
    };
    if (decltype(reader)::validate_schema(reader, required_with_default, 1,
            failed_key) != abi::EntityPropertySchemaResultE4C85F3::MissingRequired ||
        !failed_key || std::strcmp(failed_key, "required_but_absent") != 0)
        return fail("default incorrectly satisfied a required map property") ? 0 : 1;

    const abi::EntityPropertyRuleE4C85F3 duplicate_rules[] = {
        {"speed", abi::EntityPropertyTypeE4C85F3::Float, false, nullptr},
        {"speed", abi::EntityPropertyTypeE4C85F3::Float, false, nullptr}
    };
    if (decltype(reader)::validate_schema(reader, duplicate_rules, 2,
            failed_key) != abi::EntityPropertySchemaResultE4C85F3::InvalidSchema)
        return fail("duplicate class schema keys were accepted") ? 0 : 1;

    if (capture("bad_integer", "12cats") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        capture("bad_float", "nan") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        capture("bad_boolean", "yes") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured ||
        capture("bad_vector", "1 2 nope") !=
            abi::EntityKeyValueCaptureResultE4C85F3::Captured)
        return fail("invalid typed test values were not retained as raw map data") ? 0 : 1;

    int unchanged_int = 777;
    float unchanged_float = 777.0f;
    bool unchanged_bool = true;
    float unchanged_vector[3] = {7.0f, 8.0f, 9.0f};

    if (reader.integer("bad_integer", unchanged_int) !=
            abi::EntityPropertyParseResultE4C85F3::InvalidInteger ||
        unchanged_int != 777 ||
        reader.floating("bad_float", unchanged_float) !=
            abi::EntityPropertyParseResultE4C85F3::InvalidFloat ||
        unchanged_float != 777.0f ||
        reader.boolean("bad_boolean", unchanged_bool) !=
            abi::EntityPropertyParseResultE4C85F3::InvalidBoolean ||
        !unchanged_bool ||
        reader.vector3("bad_vector", unchanged_vector) !=
            abi::EntityPropertyParseResultE4C85F3::InvalidVector ||
        unchanged_vector[0] != 7.0f || unchanged_vector[1] != 8.0f ||
        unchanged_vector[2] != 9.0f)
        return fail("malformed typed values were accepted or partially modified outputs") ? 0 : 1;

    const abi::EntityPropertyRuleE4C85F3 invalid_default[] = {
        {"optional", abi::EntityPropertyTypeE4C85F3::Integer, false, "not_an_int"}
    };
    if (decltype(reader)::validate_schema(reader, invalid_default, 1,
            failed_key) != abi::EntityPropertySchemaResultE4C85F3::InvalidValue ||
        !failed_key || std::strcmp(failed_key, "optional") != 0)
        return fail("invalid schema default was not rejected") ? 0 : 1;

    const abi::EntityPropertyRuleE4C85F3 invalid_present[] = {
        {"bad_boolean", abi::EntityPropertyTypeE4C85F3::Boolean, false, nullptr}
    };
    if (decltype(reader)::validate_schema(reader, invalid_present, 1,
            failed_key) != abi::EntityPropertySchemaResultE4C85F3::InvalidValue ||
        !failed_key || std::strcmp(failed_key, "bad_boolean") != 0)
        return fail("invalid present value was not reported by schema validation") ? 0 : 1;

    if (decltype(reader)::validate_schema(reader, nullptr, 1, failed_key) !=
            abi::EntityPropertySchemaResultE4C85F3::InvalidSchema ||
        decltype(reader)::validate_schema(reader, nullptr, 0, failed_key) !=
            abi::EntityPropertySchemaResultE4C85F3::Valid)
        return fail("empty/null schema handling is incorrect") ? 0 : 1;

    if (reader.integer("not_present", unchanged_int) !=
            abi::EntityPropertyParseResultE4C85F3::Missing)
        return fail("missing typed property did not return Missing") ? 0 : 1;

    store.clear(handle);
    const char* stale_default = nullptr;
    if (reader.valid() ||
        reader.integer("spawnflags", unchanged_int) !=
            abi::EntityPropertyParseResultE4C85F3::Missing ||
        reader.raw_or_default("optional", "fallback", stale_default) ||
        stale_default != nullptr)
        return fail("reader remained valid or exposed defaults after its property record was cleared") ? 0 : 1;

    std::cout << "Entity typed properties passed: strict scalar/vector parsing, "
                 "class schema validation, required/default rules, malformed values, "
                 "output preservation and stale reader invalidation.\n";
    return 0;
}
