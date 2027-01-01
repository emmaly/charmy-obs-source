// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/json.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <utility>

namespace charmy::json {

Value::Value() = default;
Value::~Value() = default;
// Not the default: at -O3 GCC 16 warns of a string in it that is not there.
Value::Value(const Value &other) : Value() { v_ = other.v_; }
Value::Value(Value &&) noexcept = default;
Value &Value::operator=(const Value &) = default;
Value &Value::operator=(Value &&) noexcept = default;
Value::Value(std::nullptr_t) {}
Value::Value(bool v) : v_(v) {}
Value::Value(std::int64_t v) : v_(v) {}
Value::Value(double v) : v_(v) {}
Value::Value(std::string v) : v_(std::move(v)) {}
Value::Value(const char *v) : v_(std::string(v)) {}
Value::Value(Array v) : v_(std::move(v)) {}
Value::Value(Object v) : v_(std::move(v)) {}

std::optional<bool> Value::boolean() const {
    if (const bool *b = std::get_if<bool>(&v_)) return *b;
    return std::nullopt;
}

std::optional<std::int64_t> Value::integer() const {
    if (const auto *i = std::get_if<std::int64_t>(&v_)) return *i;
    return std::nullopt;
}

std::optional<double> Value::number() const {
    if (const auto *i = std::get_if<std::int64_t>(&v_)) return static_cast<double>(*i);
    if (const auto *d = std::get_if<double>(&v_)) return *d;
    return std::nullopt;
}

const Value *Value::find(std::string_view key) const {
    if (const Object *o = object())
        for (const Member &m : *o)
            if (m.key == key) return &m.value;
    return nullptr;
}

std::size_t utf8Length(std::string_view s, std::size_t i) {
    const auto byte = [&](std::size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned char c = byte(i);
    if (c < 0x80) return 1;
    std::size_t n = 0;
    unsigned char low = 0x80, high = 0xBF; // of the second byte
    if (c >= 0xC2 && c <= 0xDF) {
        n = 2;
    } else if (c >= 0xE0 && c <= 0xEF) {
        n = 3;
        if (c == 0xE0) low = 0xA0;
        if (c == 0xED) high = 0x9F;
    } else if (c >= 0xF0 && c <= 0xF4) {
        n = 4;
        if (c == 0xF0) low = 0x90;
        if (c == 0xF4) high = 0x8F;
    } else {
        return 0;
    }
    if (s.size() - i < n) return 0;
    if (byte(i + 1) < low || byte(i + 1) > high) return 0;
    for (std::size_t k = 2; k < n; ++k)
        if (byte(i + k) < 0x80 || byte(i + k) > 0xBF) return 0;
    return n;
}

namespace {

void appendUtf8(std::string &out, unsigned cp) {
    const auto put = [&](unsigned b) { out += static_cast<char>(static_cast<unsigned char>(b)); };
    if (cp < 0x80) {
        put(cp);
    } else if (cp < 0x800) {
        put(0xC0 | cp >> 6);
        put(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        put(0xE0 | cp >> 12);
        put(0x80 | (cp >> 6 & 0x3F));
        put(0x80 | (cp & 0x3F));
    } else {
        put(0xF0 | cp >> 18);
        put(0x80 | (cp >> 12 & 0x3F));
        put(0x80 | (cp >> 6 & 0x3F));
        put(0x80 | (cp & 0x3F));
    }
}

class Parser {
public:
    Parser(std::string_view text, std::size_t depth) : s_(text), depth_(depth) {}

    ParseResult run() {
        ParseResult r;
        space();
        if (value(r.value, depth_)) {
            space();
            if (i_ != s_.size()) fail("data after the value");
        }
        if (error_) {
            r.value = Value();
            r.error = std::string(error_) + " at byte " + std::to_string(i_);
        }
        return r;
    }

private:
    bool fail(const char *why) {
        if (!error_) error_ = why;
        return false;
    }
    bool more() const { return i_ < s_.size(); }
    bool at(char c) const { return more() && s_[i_] == c; }
    bool take(char c) {
        if (!at(c)) return false;
        ++i_;
        return true;
    }
    bool digit() const { return more() && s_[i_] >= '0' && s_[i_] <= '9'; }
    void space() {
        while (at(' ') || at('\t') || at('\n') || at('\r')) ++i_;
    }

    // depth is how many more arrays and objects may open.
    bool value(Value &out, std::size_t depth) {
        if (!more()) return fail("unexpected end");
        switch (s_[i_]) {
        case '{': return object(out, depth);
        case '[': return array(out, depth);
        case '"': {
            std::string text;
            if (!string(text)) return false;
            out = Value(std::move(text));
            return true;
        }
        case 't': return word("true", Value(true), out);
        case 'f': return word("false", Value(false), out);
        case 'n': return word("null", Value(), out);
        default: return number(out);
        }
    }

    bool word(std::string_view w, Value v, Value &out) {
        if (s_.substr(i_, w.size()) != w) return fail("unexpected text");
        i_ += w.size();
        out = std::move(v);
        return true;
    }

    bool array(Value &out, std::size_t depth) {
        if (depth == 0) return fail("nested too deep");
        ++i_;
        Array items;
        space();
        if (!take(']')) {
            do {
                space();
                Value item;
                if (!value(item, depth - 1)) return false;
                items.push_back(std::move(item));
                space();
            } while (take(','));
            if (!take(']')) return fail("expected , or ]");
        }
        out = Value(std::move(items));
        return true;
    }

    bool object(Value &out, std::size_t depth) {
        if (depth == 0) return fail("nested too deep");
        ++i_;
        Object members;
        std::set<std::string> keys;
        space();
        if (!take('}')) {
            do {
                space();
                Member m;
                if (!at('"')) return fail("expected a key");
                if (!string(m.key)) return false;
                if (!keys.insert(m.key).second) return fail("key given twice");
                space();
                if (!take(':')) return fail("expected :");
                space();
                if (!value(m.value, depth - 1)) return false;
                members.push_back(std::move(m));
                space();
            } while (take(','));
            if (!take('}')) return fail("expected , or }");
        }
        out = Value(std::move(members));
        return true;
    }

    bool hex4(unsigned &out) {
        if (s_.size() - i_ < 4) return fail("bad escape");
        out = 0;
        for (int k = 0; k < 4; ++k, ++i_) {
            const char c = s_[i_];
            unsigned d = 0;
            if (c >= '0' && c <= '9') d = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') d = static_cast<unsigned>(c - 'a') + 10;
            else if (c >= 'A' && c <= 'F') d = static_cast<unsigned>(c - 'A') + 10;
            else return fail("bad escape");
            out = out << 4 | d;
        }
        return true;
    }

    bool escape(std::string &out) {
        if (!more()) return fail("unexpected end");
        switch (s_[i_++]) {
        case '"': out += '"'; return true;
        case '\\': out += '\\'; return true;
        case '/': out += '/'; return true;
        case 'b': out += '\b'; return true;
        case 'f': out += '\f'; return true;
        case 'n': out += '\n'; return true;
        case 'r': out += '\r'; return true;
        case 't': out += '\t'; return true;
        case 'u': break;
        default: return fail("bad escape");
        }
        unsigned cp = 0;
        if (!hex4(cp)) return false;
        if (cp >= 0xDC00 && cp <= 0xDFFF) return fail("lone surrogate");
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            unsigned low = 0;
            if (!take('\\') || !take('u')) return fail("lone surrogate");
            if (!hex4(low)) return false;
            if (low < 0xDC00 || low > 0xDFFF) return fail("lone surrogate");
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        }
        appendUtf8(out, cp);
        return true;
    }

    bool string(std::string &out) {
        ++i_;
        while (more()) {
            const char c = s_[i_];
            if (c == '"') {
                ++i_;
                return true;
            }
            if (c == '\\') {
                ++i_;
                if (!escape(out)) return false;
                continue;
            }
            if (static_cast<unsigned char>(c) < 0x20) return fail("control character in a string");
            const std::size_t n = utf8Length(s_, i_);
            if (n == 0) return fail("bad UTF-8");
            out.append(s_, i_, n);
            i_ += n;
        }
        return fail("unexpected end");
    }

    bool digits() {
        if (!digit()) return fail("expected a digit");
        while (digit()) ++i_;
        return true;
    }

    bool number(Value &out) {
        const std::size_t start = i_;
        take('-');
        if (take('0')) {
            if (digit()) return fail("number starts with 0");
        } else if (!digits()) {
            return false;
        }
        bool whole = true;
        if (take('.')) {
            whole = false;
            if (!digits()) return false;
        }
        if (at('e') || at('E')) {
            ++i_;
            whole = false;
            if (!take('+')) take('-');
            if (!digits()) return false;
        }
        const char *first = s_.data() + start, *last = s_.data() + i_;
        if (whole) {
            std::int64_t n = 0;
            if (std::from_chars(first, last, n).ec == std::errc()) {
                out = Value(n);
                return true;
            }
        }
        double d = 0;
        if (std::from_chars(first, last, d).ec != std::errc() || !std::isfinite(d))
            return fail("number out of range");
        out = Value(d);
        return true;
    }

    std::string_view s_;
    std::size_t depth_;
    std::size_t i_ = 0;
    const char *error_ = nullptr;
};

void writeString(std::string &out, std::string_view s) {
    static constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = utf8Length(s, i);
        if (n == 0) {
            out += "\xEF\xBF\xBD";
            ++i;
            continue;
        }
        if (c == '"' || c == '\\') {
            out += '\\';
            out += s[i];
        } else if (c < 0x20 || c == 0x7F) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 0xF];
        } else {
            out.append(s, i, n);
        }
        i += n;
    }
    out += '"';
}

void writeValue(std::string &out, const Value &v) {
    if (const auto b = v.boolean()) {
        out += *b ? "true" : "false";
    } else if (const auto i = v.integer()) {
        out += std::to_string(*i);
    } else if (const auto d = v.number()) {
        char buf[64];
        const auto end = std::to_chars(buf, buf + sizeof buf, *d);
        if (std::isfinite(*d) && end.ec == std::errc()) out.append(buf, end.ptr);
        else out += "null";
    } else if (const auto *s = v.string()) {
        writeString(out, *s);
    } else if (const auto *a = v.array()) {
        out += '[';
        for (std::size_t k = 0; k < a->size(); ++k) {
            if (k) out += ',';
            writeValue(out, (*a)[k]);
        }
        out += ']';
    } else if (const auto *o = v.object()) {
        out += '{';
        for (std::size_t k = 0; k < o->size(); ++k) {
            if (k) out += ',';
            writeString(out, (*o)[k].key);
            out += ':';
            writeValue(out, (*o)[k].value);
        }
        out += '}';
    } else {
        out += "null";
    }
}

} // namespace

ParseResult parse(std::string_view text, Limits limits) {
    if (text.size() > limits.bytes) return {Value(), "too long"};
    return Parser(text, limits.depth).run();
}

std::string write(const Value &value) {
    std::string out;
    writeValue(out, value);
    return out;
}

std::string pretty(std::string_view text) {
    std::string out;
    std::size_t depth = 0;
    bool quoted = false, escaped = false;
    const auto line = [&] {
        out += '\n';
        out.append(depth * 2, ' ');
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            out += c;
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') quoted = false;
            continue;
        }
        if ((c == '}' || c == ']') && depth > 0) {
            --depth;
            line();
        }
        out += c;
        if (c == '"') {
            quoted = true;
        } else if ((c == '{' || c == '[') && i + 1 < text.size() && (text[i + 1] == '}' || text[i + 1] == ']')) {
            out += text[++i];
        } else if (c == '{' || c == '[') {
            ++depth;
            line();
        } else if (c == ',') {
            line();
        } else if (c == ':') {
            out += ' ';
        }
    }
    return out;
}

bool validUtf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t n = utf8Length(s, i);
        if (n == 0) return false;
        i += n;
    }
    return true;
}

} // namespace charmy::json
