#pragma once

#include "core/frame_value.hpp"

#include <concepts>
#include <functional>
#include <memory>
#include <string_view>
#include <type_traits>

namespace frame::editor::reply {

// Dynamic reply fields use the existing FrameValue tree. Requests and
// command references share the same Number semantics, including -0.
using Value = hash::FrameValue;
using Kind = Value::Kind;

inline Value object(size_t count = 0) {
    Value v;
    v.kind = Kind::Object;
    v.objectVal.reserve(count);
    return v;
}

inline Value array(size_t count = 0) {
    Value v;
    v.kind = Kind::Array;
    v.arrayVal.reserve(count);
    return v;
}

inline void assign(Value& v, Value&& source) { v = std::move(source); }
inline void assign(Value& v, const Value& source) { v = source; }
inline void assign(Value&, std::nullptr_t) {}
inline void assign(Value& v, bool flag) { v.kind = Kind::Bool; v.boolVal = flag; }
inline void assign(Value& v, std::string_view text) { v.kind = Kind::String; v.strVal = text; }
inline void assign(Value& v, const std::string& text) { v.kind = Kind::String; v.strVal = text; }
inline void assign(Value& v, std::string&& text) { v.kind = Kind::String; v.strVal = std::move(text); }
inline void assign(Value& v, const char* text) { if (text) assign(v, std::string_view(text)); }
template<typename T> requires std::is_arithmetic_v<T>
inline void assign(Value& v, T number) {
    if constexpr (std::floating_point<T>) if (!std::isfinite(number)) return;
    v.kind = Kind::Double;
    v.dblVal = static_cast<f64>(number);
}

template<typename T>
Value& field(Value& object, std::string_view key, T&& contents) {
    auto& [name, value] = object.objectVal.emplace_back();
    name = key;
    assign(value, std::forward<T>(contents));
    return value;
}

template<typename T>
Value& item(Value& array, T&& contents) {
    auto& value = array.arrayVal.emplace_back();
    assign(value, std::forward<T>(contents));
    return value;
}

// A braced row owns each nested value until it moves into its final slot.
struct Member {
    std::string_view key;
    Value value;
    template<class T>
    Member(std::string_view name, T&& contents) : key(name) {
        assign(value, std::forward<T>(contents));
    }
};
template<size_t N>
Value record(Member (&&members)[N]) {
    auto out = object(N);
    for (auto& m : members) out.objectVal.emplace_back(m.key, std::move(m.value));
    return out;
}

template<class... T>
void tuple(Value& slot, T... numbers) {
    slot.kind = Kind::Array;
    slot.arrayVal.resize(sizeof...(numbers));
    size_t i = 0;
    (assign(slot.arrayVal[i++], numbers), ...);
}

template<class... T>
Value numbers(T... values) {
    Value out;
    tuple(out, values...);
    return out;
}

inline Value xyz(const auto& p) { return numbers(p.x, p.y, p.z); }

template<class Range>
Value list(const Range& values) {
    auto out = array(values.size());
    for (const auto& value : values) item(out, value);
    return out;
}

inline Value matrix(const auto& m, int rows) {
    auto values = array(rows * 4);
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < rows; ++row)
            item(values, m.m[column * 4 + row]);
    return values;
}

// The same typed record projection can target a command tree or a FrameRecordTape.
class Record {
    Value row_;
public:
    explicit Record(size_t estimate) : row_(object(estimate)) {}
    template<class T>
    void field(std::string_view name, T&& value) {
        reply::field(row_, name, std::forward<T>(value));
    }
    void numbers(std::string_view name, std::span<const f64> items) {
        field(name, list(items));
    }
    template<class Fill>
    void record(std::string_view name, size_t estimate, Fill fill) {
        Record child(estimate);
        fill(child);
        field(name, child.finish());
    }
    Value finish() { return std::move(row_); }
};

// Project large typed arrays one record at a time. The encoder reuses
// one row, a batch reference can read one index without decoding the reply.
using Rows = hash::FrameValueRows;
struct Data {
    Value root;
    std::vector<Rows> lists;
    const Value* attachment = nullptr;
    std::shared_ptr<const Data> payload;

    // A retained receipt can reference a large, immutable answer without
    // duplicating it each time a client polls or retries the request.
    void attach(std::string_view key, std::shared_ptr<const Data> data) {
        attachment = &field(root, key, nullptr);
        payload = std::move(data);
    }
    const Value* resolve(const Value* v) const {
        return payload && v == attachment ? &payload->root : v;
    }
    size_t freeze(size_t budget = SIZE_MAX);
    Value take() { freeze(); return std::move(root); }

    explicit Data(Value value) : root(std::move(value)) {}
    Data(const Data&) = delete;
    Data& operator=(const Data&) = delete;

    // Bind after building the object tree so field addresses are stable.
    template<class T, class Project>
    void bind(const Value& object, std::string_view key, std::vector<T> values, Project project) {
        if (values.empty()) return;
        const Value* target = object.kind == Kind::Array ? &object : object.findKey(key);
        lists.push_back({target, values.size(),
            [rows = std::move(values), project](size_t i, Value& slot) { project(rows[i], slot); }});
    }
    // The synchronous protocol projects these rows before returning. Batch
    // leaves capture their paths before dispatching any subsequent edit.
    template<class Project>
    void view(std::string_view key, size_t count, Project project) {
        view(root, key, count, std::move(project));
    }
    template<class Project>
    void view(const Value& parent, std::string_view name, size_t count, Project project,
              std::function<std::string(size_t)> key = {}) {
        if (count) lists.push_back({parent.findKey(name), count, std::move(project), std::move(key)});
    }
    const Rows* rows(const Value* target) const {
        for (const auto& view : lists) if (view.target == target) return &view;
        return payload ? payload->rows(target) : nullptr;
    }
    void expand(const Value& source, Value& copy) const {
        if (payload && &source == attachment) {
            copy = payload->root;
            payload->expand(payload->root, copy);
            return;
        }
        if (lists.empty() && !payload) return;
        if (const auto* view = rows(&source)) {
            if (view->key) {
                copy.objectVal.reserve(view->count);
                for (size_t i = 0; i < view->count; ++i) view->read(i, field(copy, view->key(i), nullptr));
            } else {
                copy.arrayVal.resize(view->count);
                for (size_t i = 0; i < view->count; ++i) view->read(i, copy.arrayVal[i]);
            }
        } else {
            for (size_t i = 0; i < source.objectVal.size(); ++i)
                expand(source.objectVal[i].second, copy.objectVal[i].second);
            for (size_t i = 0; i < source.arrayVal.size(); ++i)
                expand(source.arrayVal[i], copy.arrayVal[i]);
        }
    }
};

} // namespace frame::editor::reply
