#pragma once

#include "io/web_io.hpp"
#include <unordered_map>

namespace frame::io::step {

struct StepVal {
    enum class Kind : u8 { Null, Ref, Enum, Num, Str, List, Typed };
    Kind kind = Kind::Null;
    u64 ref = 0;
    f64 num = 0.0;
    std::string str;   // Enum name, String text, or Typed wrapper name
    std::span<const StepVal> list; // List elements, or Typed inner args (size 1: the value)
};

struct StepComp {
    std::string type;
    std::span<const StepVal> args;
};

struct StepEntity {
    u64 id = 0;
    std::vector<StepComp> components;
};

// All argument spans borrow the backing lists for the lifetime of the document.
struct Document {
    std::vector<std::vector<StepVal>> lists;
    std::unordered_map<u64, StepEntity> entities;
    std::vector<u64> entityOrder;
    bool schema = false;

    Document() = default;
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
};

bool read(std::span<const u8> bytes, Document& doc, std::string* error);
bool evaluate(const Document& doc, ParsedStepScene& out, std::string* error, const StepDecodeOptions& options);

} // namespace frame::io::step
