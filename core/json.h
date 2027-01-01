// SPDX-License-Identifier: GPL-2.0-or-later
// A strict JSON reader and writer. The reader treats its input as hostile.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace charmy::json {

class Value;
struct Member;
using Array = std::vector<Value>;
using Object = std::vector<Member>; // keys in the order written

class Value {
public:
    // Out of line, because Member is not complete yet here.
    Value();
    ~Value();
    Value(const Value &);
    Value(Value &&) noexcept;
    Value &operator=(const Value &);
    Value &operator=(Value &&) noexcept;
    Value(std::nullptr_t);
    Value(bool v);
    Value(std::int64_t v);
    Value(double v);
    Value(std::string v);
    Value(const char *v);
    Value(Array v);
    Value(Object v);

    bool isNull() const { return std::holds_alternative<std::monostate>(v_); }
    std::optional<bool> boolean() const;
    std::optional<std::int64_t> integer() const; // set only for a number written as one that fits
    std::optional<double> number() const;        // any number; always finite when parsed
    const std::string *string() const { return std::get_if<std::string>(&v_); }
    const Array *array() const { return std::get_if<Array>(&v_); }
    const Object *object() const { return std::get_if<Object>(&v_); }
    const Value *find(std::string_view key) const; // null when absent or not an object

private:
    std::variant<std::monostate, bool, std::int64_t, double, std::string, Array, Object> v_;
};

struct Member {
    std::string key;
    Value value;
};

struct Limits {
    std::size_t bytes = std::size_t{4} << 20;
    std::size_t depth = 16;
};

struct ParseResult {
    Value value;       // null on any error
    std::string error; // "" when the text was read
};

// parse reads exactly one JSON value. It refuses text past the limits, bad
// UTF-8, a lone surrogate, a key given twice, a number too big for a double,
// and anything after the value but white space.
ParseResult parse(std::string_view text, Limits limits = {});

// write gives one line of JSON that parse reads. Bytes that are not UTF-8
// become U+FFFD, and a number that is not finite becomes null.
std::string write(const Value &value);

// pretty adds line breaks and spaces to what write gave, for a person to read.
// It changes nothing else.
std::string pretty(std::string_view text);

// validUtf8 refuses overlong forms, surrogates, and anything past U+10FFFF.
bool validUtf8(std::string_view s);

// utf8Length is the length of the well-formed sequence at s[i], or 0.
std::size_t utf8Length(std::string_view s, std::size_t i);

} // namespace charmy::json
