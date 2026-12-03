#pragma once

#include "abi/entity_keyvalue_store.hpp"

#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace hlsdk_rewrite::abi {

enum class EntityPropertyTypeE4C85F3 {
    String,
    Integer,
    Float,
    Boolean,
    Vector3
};

enum class EntityPropertyParseResultE4C85F3 {
    Parsed,
    Missing,
    InvalidInput,
    InvalidInteger,
    InvalidFloat,
    InvalidBoolean,
    InvalidVector
};

enum class EntityPropertySchemaResultE4C85F3 {
    Valid,
    InvalidSchema,
    MissingRequired,
    InvalidValue
};

struct EntityPropertyRuleE4C85F3 {
    const char* key = nullptr;
    EntityPropertyTypeE4C85F3 type = EntityPropertyTypeE4C85F3::String;
    bool required = false;
    // Optional textual default. It is validated using the same parser as a
    // supplied map value, and can be retrieved through raw_or_default().
    const char* default_value = nullptr;
};

// A non-owning, read-only view over the runtime's copied KeyValue sequence.
// It never retains pointers beyond the lifetime of the underlying store slot.
template <typename KeyValueStore>
class EntityPropertyReaderE4C85F3 final {
public:
    EntityPropertyReaderE4C85F3(
        const KeyValueStore& store, EntityHandleE4C85F3 handle) noexcept
        : store_(&store), handle_(handle) {}

    bool valid() const noexcept {
        return store_ && store_->contains(handle_);
    }

    bool raw(const char* key, const char*& output) const noexcept {
        output = nullptr;
        return store_ && store_->get(handle_, key, output);
    }

    bool raw_or_default(const char* key, const char* default_value,
                        const char*& output) const noexcept {
        if (raw(key, output)) return true;
        if (!valid()) {
            output = nullptr;
            return false;
        }
        output = default_value;
        return output != nullptr;
    }

    EntityPropertyParseResultE4C85F3 string(
        const char* key, const char*& output) const noexcept {
        output = nullptr;
        return raw(key, output)
            ? EntityPropertyParseResultE4C85F3::Parsed
            : EntityPropertyParseResultE4C85F3::Missing;
    }

    EntityPropertyParseResultE4C85F3 integer(
        const char* key, int& output) const noexcept {
        const char* text = nullptr;
        if (!raw(key, text)) return EntityPropertyParseResultE4C85F3::Missing;
        if (!text || !*text) return EntityPropertyParseResultE4C85F3::InvalidInput;
        errno = 0;
        char* end = nullptr;
        const long parsed = std::strtol(text, &end, 10);
        if (end == text || errno == ERANGE ||
            parsed < std::numeric_limits<int>::min() ||
            parsed > std::numeric_limits<int>::max() || !only_space(end))
            return EntityPropertyParseResultE4C85F3::InvalidInteger;
        output = static_cast<int>(parsed);
        return EntityPropertyParseResultE4C85F3::Parsed;
    }

    EntityPropertyParseResultE4C85F3 floating(
        const char* key, float& output) const noexcept {
        const char* text = nullptr;
        if (!raw(key, text)) return EntityPropertyParseResultE4C85F3::Missing;
        float parsed = 0.0f;
        if (!parse_float_token(text, parsed))
            return EntityPropertyParseResultE4C85F3::InvalidFloat;
        output = parsed;
        return EntityPropertyParseResultE4C85F3::Parsed;
    }

    EntityPropertyParseResultE4C85F3 boolean(
        const char* key, bool& output) const noexcept {
        const char* text = nullptr;
        if (!raw(key, text)) return EntityPropertyParseResultE4C85F3::Missing;
        if (equals_ascii_case(text, "1") || equals_ascii_case(text, "true")) {
            output = true;
            return EntityPropertyParseResultE4C85F3::Parsed;
        }
        if (equals_ascii_case(text, "0") || equals_ascii_case(text, "false")) {
            output = false;
            return EntityPropertyParseResultE4C85F3::Parsed;
        }
        return EntityPropertyParseResultE4C85F3::InvalidBoolean;
    }

    EntityPropertyParseResultE4C85F3 vector3(
        const char* key, float (&output)[3]) const noexcept {
        const char* text = nullptr;
        if (!raw(key, text)) return EntityPropertyParseResultE4C85F3::Missing;
        if (!text) return EntityPropertyParseResultE4C85F3::InvalidVector;

        float parsed[3]{};
        const char* cursor = skip_space(text);
        for (int i = 0; i < 3; ++i) {
            if (!parse_float_token(cursor, parsed[i], &cursor))
                return EntityPropertyParseResultE4C85F3::InvalidVector;
            if (i != 2) {
                if (*cursor == '\0' || !is_space(*cursor))
                    return EntityPropertyParseResultE4C85F3::InvalidVector;
                cursor = skip_space(cursor);
            }
        }
        if (!only_space(cursor))
            return EntityPropertyParseResultE4C85F3::InvalidVector;
        for (int i = 0; i < 3; ++i) output[i] = parsed[i];
        return EntityPropertyParseResultE4C85F3::Parsed;
    }

    // Text-level parsers are also available to class callbacks when they
    // convert a schema's textual default into their own typed state.
    static EntityPropertyParseResultE4C85F3 parse_integer_text(
        const char* text, int& output) noexcept {
        if (!text || !*text)
            return EntityPropertyParseResultE4C85F3::InvalidInteger;
        errno = 0;
        char* end = nullptr;
        const long parsed = std::strtol(text, &end, 10);
        if (end == text || errno == ERANGE ||
            parsed < std::numeric_limits<int>::min() ||
            parsed > std::numeric_limits<int>::max() || !only_space(end))
            return EntityPropertyParseResultE4C85F3::InvalidInteger;
        output = static_cast<int>(parsed);
        return EntityPropertyParseResultE4C85F3::Parsed;
    }

    static EntityPropertyParseResultE4C85F3 parse_float_text(
        const char* text, float& output) noexcept {
        if (!text) return EntityPropertyParseResultE4C85F3::InvalidFloat;
        float parsed = 0.0f;
        if (!parse_float_token(text, parsed))
            return EntityPropertyParseResultE4C85F3::InvalidFloat;
        output = parsed;
        return EntityPropertyParseResultE4C85F3::Parsed;
    }

    static EntityPropertyParseResultE4C85F3 parse_boolean_text(
        const char* text, bool& output) noexcept {
        if (equals_ascii_case(text, "1") || equals_ascii_case(text, "true")) {
            output = true;
            return EntityPropertyParseResultE4C85F3::Parsed;
        }
        if (equals_ascii_case(text, "0") || equals_ascii_case(text, "false")) {
            output = false;
            return EntityPropertyParseResultE4C85F3::Parsed;
        }
        return EntityPropertyParseResultE4C85F3::InvalidBoolean;
    }

    static EntityPropertyParseResultE4C85F3 parse_vector3_text(
        const char* text, float (&output)[3]) noexcept {
        if (!text) return EntityPropertyParseResultE4C85F3::InvalidVector;
        float parsed[3]{};
        const char* cursor = skip_space(text);
        for (int i = 0; i < 3; ++i) {
            if (!parse_float_token(cursor, parsed[i], &cursor))
                return EntityPropertyParseResultE4C85F3::InvalidVector;
            if (i != 2) {
                if (*cursor == '\0' || !is_space(*cursor))
                    return EntityPropertyParseResultE4C85F3::InvalidVector;
                cursor = skip_space(cursor);
            }
        }
        if (!only_space(cursor))
            return EntityPropertyParseResultE4C85F3::InvalidVector;
        for (int i = 0; i < 3; ++i) output[i] = parsed[i];
        return EntityPropertyParseResultE4C85F3::Parsed;
    }

    static EntityPropertyParseResultE4C85F3 validate_value(
        EntityPropertyTypeE4C85F3 type, const char* text) noexcept {
        if (!text) return EntityPropertyParseResultE4C85F3::InvalidInput;
        switch (type) {
        case EntityPropertyTypeE4C85F3::String:
            return EntityPropertyParseResultE4C85F3::Parsed;
        case EntityPropertyTypeE4C85F3::Integer: {
            if (!*text) return EntityPropertyParseResultE4C85F3::InvalidInteger;
            errno = 0;
            char* end = nullptr;
            const long parsed = std::strtol(text, &end, 10);
            return end != text && errno != ERANGE &&
                   parsed >= std::numeric_limits<int>::min() &&
                   parsed <= std::numeric_limits<int>::max() && only_space(end)
                ? EntityPropertyParseResultE4C85F3::Parsed
                : EntityPropertyParseResultE4C85F3::InvalidInteger;
        }
        case EntityPropertyTypeE4C85F3::Float: {
            float parsed = 0.0f;
            return parse_float_token(text, parsed)
                ? EntityPropertyParseResultE4C85F3::Parsed
                : EntityPropertyParseResultE4C85F3::InvalidFloat;
        }
        case EntityPropertyTypeE4C85F3::Boolean:
            return equals_ascii_case(text, "1") ||
                   equals_ascii_case(text, "0") ||
                   equals_ascii_case(text, "true") ||
                   equals_ascii_case(text, "false")
                ? EntityPropertyParseResultE4C85F3::Parsed
                : EntityPropertyParseResultE4C85F3::InvalidBoolean;
        case EntityPropertyTypeE4C85F3::Vector3: {
            float values[3]{};
            const char* cursor = skip_space(text);
            for (int i = 0; i < 3; ++i) {
                if (!parse_float_token(cursor, values[i], &cursor))
                    return EntityPropertyParseResultE4C85F3::InvalidVector;
                if (i != 2) {
                    if (*cursor == '\0' || !is_space(*cursor))
                        return EntityPropertyParseResultE4C85F3::InvalidVector;
                    cursor = skip_space(cursor);
                }
            }
            return only_space(cursor)
                ? EntityPropertyParseResultE4C85F3::Parsed
                : EntityPropertyParseResultE4C85F3::InvalidVector;
        }
        }
        return EntityPropertyParseResultE4C85F3::InvalidInput;
    }

    static EntityPropertySchemaResultE4C85F3 validate_schema(
        const EntityPropertyReaderE4C85F3& reader,
        const EntityPropertyRuleE4C85F3* rules, std::size_t count,
        const char*& failed_key) noexcept {
        failed_key = nullptr;
        if ((count != 0 && !rules) || !reader.valid())
            return EntityPropertySchemaResultE4C85F3::InvalidSchema;

        for (std::size_t i = 0; i < count; ++i) {
            const auto& rule = rules[i];
            if (!rule.key || rule.key[0] == '\0')
                return EntityPropertySchemaResultE4C85F3::InvalidSchema;
            for (std::size_t j = 0; j < i; ++j) {
                if (std::strcmp(rules[j].key, rule.key) == 0)
                    return EntityPropertySchemaResultE4C85F3::InvalidSchema;
            }

            const char* value = nullptr;
            const bool present = reader.raw(rule.key, value);
            if (!present) {
                if (rule.default_value) {
                    if (validate_value(rule.type, rule.default_value) !=
                        EntityPropertyParseResultE4C85F3::Parsed) {
                        failed_key = rule.key;
                        return EntityPropertySchemaResultE4C85F3::InvalidValue;
                    }
                } else if (rule.required) {
                    failed_key = rule.key;
                    return EntityPropertySchemaResultE4C85F3::MissingRequired;
                }
                continue;
            }

            if (validate_value(rule.type, value) !=
                EntityPropertyParseResultE4C85F3::Parsed) {
                failed_key = rule.key;
                return EntityPropertySchemaResultE4C85F3::InvalidValue;
            }
        }
        return EntityPropertySchemaResultE4C85F3::Valid;
    }

private:
    static bool is_space(char c) noexcept {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
               c == '\f' || c == '\v';
    }

    static const char* skip_space(const char* text) noexcept {
        while (text && is_space(*text)) ++text;
        return text;
    }

    static bool only_space(const char* text) noexcept {
        if (!text) return false;
        while (is_space(*text)) ++text;
        return *text == '\0';
    }

    static bool parse_float_token(const char* text, float& output,
                                  const char** end_output = nullptr) noexcept {
        if (!text) return false;
        text = skip_space(text);
        if (!*text) return false;
        errno = 0;
        char* end = nullptr;
        const float parsed = std::strtof(text, &end);
        if (end == text || errno == ERANGE || !std::isfinite(parsed))
            return false;
        if (end_output) *end_output = end;
        else if (!only_space(end)) return false;
        output = parsed;
        return true;
    }

    static bool equals_ascii_case(const char* left, const char* right) noexcept {
        if (!left || !right) return false;
        while (*left && *right) {
            char a = *left++;
            char b = *right++;
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) return false;
        }
        return *left == '\0' && *right == '\0';
    }

    const KeyValueStore* store_;
    EntityHandleE4C85F3 handle_;
};

} // namespace hlsdk_rewrite::abi
