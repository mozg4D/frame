#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace frame::editor::argument {

// Value observations match the WASM input ABI. Integer is a constraint on
// an observed number. An absent property differs from an explicit null.
enum class Kind : uint8_t { Null, Bool, Number, String, Array, Object, Unsupported };
enum class Type : uint8_t { Any, Null, Boolean, Number, Integer, String, Array, Object };
constexpr std::string_view typeName(Type type) {
    constexpr std::string_view names[] = {"", "null", "boolean", "number", "integer", "string", "array", "object"};
    return names[static_cast<uint8_t>(type)];
}
struct Rule;
// Explicit bindings distinguish owners from plain strings, and positions
// from arbitrary arrays. Other arguments follow their scalar rule.
enum class Binding : uint8_t { Automatic, Entity, Entities, Vector, Value };
struct Property {
    std::string_view name;
    const Rule* rule;
    bool required = false;
    Binding binding = Binding::Automatic;
};

struct Rule {
    Type type = Type::Any;
    Type alternate = Type::Any;
    bool open = false, exclusiveLow = false, exclusiveHigh = false;
    double low = -std::numeric_limits<double>::infinity();
    double high = std::numeric_limits<double>::infinity();
    static constexpr uint32_t unbounded = UINT32_MAX;
    uint32_t minCount = unbounded, maxCount = unbounded;
    const Rule* item = nullptr;
    std::span<const Property> properties{};
    std::span<const std::string_view> tokens{};
    std::span<const Rule* const> choices{};

    constexpr bool unconstrained() const {
        return type == Type::Any && tokens.empty() && choices.empty();
    }
    constexpr const Rule* find(std::string_view key) const {
        for (const auto& prop : properties) if (prop.name == key) return prop.rule;
        return nullptr;
    }
};

struct ArgumentPath {
    const ArgumentPath* parent = nullptr;
    std::string_view field;
    size_t index = std::numeric_limits<size_t>::max();

    std::string text() const {
        if (!parent) return "arguments";
        if (index != std::numeric_limits<size_t>::max())
            return parent->text() + "[" + std::to_string(index) + "]";
        return parent->text() + "." + std::string(field);
    }
};

// The native protocol borrows the parsed request. WASM borrows type, range
// and length observations. Neither path needs a serialized command.
template<class Value>
bool validate(const Rule& rule, Value value, std::string& error, const ArgumentPath& path = {}) {
    if (value.placeholder()) return true;
    auto fail = [&](std::string_view reason) {
        error = path.text();
        error.append(reason);
        return false;
    };
    if (!rule.choices.empty()) {
        for (const auto* choice : rule.choices) {
            if (validate(*choice, value, error, path)) { error.clear(); return true; }
        }
        return fail(" does not match any allowed schema");
    }
    if (!rule.tokens.empty()) {
        if (value.kind() == Kind::String)
            for (auto token : rule.tokens) if (token == value.text()) return true;
        std::string expected;
        for (auto token : rule.tokens) {
            if (!expected.empty()) expected += ", ";
            expected += token;
        }
        return fail(" must be one of " + expected);
    }
    if (rule.type == Type::Any) return true;
    const auto matches = [&](Type type) {
        switch (value.kind()) {
        case Kind::Object: return type == Type::Object;
        case Kind::Array: return type == Type::Array;
        case Kind::Bool: return type == Type::Boolean;
        case Kind::Null: return type == Type::Null;
        case Kind::Unsupported: return false;
        case Kind::String: return type == Type::String;
        case Kind::Number: {
            const double v = value.number();
            return (type == Type::Number && std::isfinite(v)) ||
                   (type == Type::Integer && std::abs(v) <= 9007199254740991. && std::trunc(v) == v);
        }
        default: return false;
        }
    };
    if (!matches(rule.type) && !matches(rule.alternate)) {
        std::string expected(typeName(rule.type));
        if (rule.alternate != Type::Any) {
            expected += '/';
            expected += typeName(rule.alternate);
        }
        return fail(" must be " + expected);
    }
    switch (value.kind()) {
    case Kind::Object: {
        for (const auto& field : rule.properties) {
            if (field.required && !value.has(field.name))
                return fail("." + std::string(field.name) + " is required");
        }
        if (rule.properties.empty() && rule.open) return true;
        return value.members([&](std::string_view key, Value child) {
            if (const auto* prop = rule.find(key))
                return validate(*prop, child, error, {&path, key});
            if (rule.open) return true;
            error = "Unknown " + path.text() + "." + std::string(key);
            return false;
        });
    }
    case Kind::Array:
        if ((rule.minCount != Rule::unbounded && value.count() < rule.minCount) ||
            (rule.maxCount != Rule::unbounded && value.count() > rule.maxCount)) return fail(" has invalid length");
        // Unconstrained item payloads never enter the WASM observation span.
        if (!rule.item || rule.item->unconstrained()) return true;
        return value.items([&](size_t i, Value child) {
            return validate(*rule.item, child, error, {&path, {}, i});
        });
    case Kind::String:
        if (rule.minCount != Rule::unbounded && rule.minCount && value.atMost(rule.minCount - 1)) return fail(" is too short");
        if (rule.maxCount != Rule::unbounded && !value.atMost(rule.maxCount)) return fail(" is too long");
        return true;
    case Kind::Number: {
        const double v = value.number();
        if (v < rule.low || v > rule.high || (rule.exclusiveLow && v == rule.low) ||
            (rule.exclusiveHigh && v == rule.high)) return fail(" is out of range");
        return true;
    }
    default: return true;
    }
}
} // namespace frame::editor::argument
