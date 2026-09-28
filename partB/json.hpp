// json.hpp — a tiny, self-contained JSON parser (no external dependencies).
//
// Supports the subset of JSON needed for this assignment's config file:
// objects, arrays, strings, numbers, booleans, and null. It produces a small
// value tree and throws std::runtime_error with a human-readable message on
// malformed input. Typed accessors that name the offending field live in
// config.hpp.
//
// This replaces vendoring nlohmann/json.hpp; the assignment allows either.
#ifndef ACN_JSON_HPP
#define ACN_JSON_HPP

#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace acnjson {

struct Value;
using ValuePtr = std::shared_ptr<Value>;

enum class Type { Null, Bool, Number, String, Array, Object };

struct Value {
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string str;
    std::vector<ValuePtr> array;
    std::map<std::string, ValuePtr> object;

    bool is_object() const { return type == Type::Object; }
    bool is_array()  const { return type == Type::Array; }
    bool is_string() const { return type == Type::String; }
    bool is_number() const { return type == Type::Number; }
    bool is_bool()   const { return type == Type::Bool; }
};

class Parser {
public:
    explicit Parser(const std::string& text) : s_(text), i_(0) {}

    ValuePtr parse() {
        skip_ws();
        ValuePtr v = parse_value();
        skip_ws();
        if (i_ != s_.size())
            fail("trailing characters after JSON document");
        return v;
    }

private:
    const std::string& s_;
    size_t i_;

    [[noreturn]] void fail(const std::string& msg) {
        throw std::runtime_error("malformed JSON: " + msg +
                                 " (at byte " + std::to_string(i_) + ")");
    }

    void skip_ws() {
        while (i_ < s_.size()) {
            char c = s_[i_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') i_++;
            else break;
        }
    }

    char peek() {
        if (i_ >= s_.size()) fail("unexpected end of input");
        return s_[i_];
    }

    ValuePtr parse_value() {
        skip_ws();
        char c = peek();
        switch (c) {
            case '{': return parse_object();
            case '[': return parse_array();
            case '"': return parse_string_value();
            case 't': case 'f': return parse_bool();
            case 'n': return parse_null();
            default:
                if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
                fail(std::string("unexpected character '") + c + "'");
        }
    }

    ValuePtr parse_object() {
        auto v = std::make_shared<Value>();
        v->type = Type::Object;
        i_++; // consume '{'
        skip_ws();
        if (peek() == '}') { i_++; return v; }
        while (true) {
            skip_ws();
            if (peek() != '"') fail("expected string key in object");
            std::string key = parse_string_raw();
            skip_ws();
            if (peek() != ':') fail("expected ':' after object key");
            i_++;
            ValuePtr val = parse_value();
            v->object[key] = val;
            skip_ws();
            char c = peek();
            if (c == ',') { i_++; continue; }
            if (c == '}') { i_++; break; }
            fail("expected ',' or '}' in object");
        }
        return v;
    }

    ValuePtr parse_array() {
        auto v = std::make_shared<Value>();
        v->type = Type::Array;
        i_++; // consume '['
        skip_ws();
        if (peek() == ']') { i_++; return v; }
        while (true) {
            ValuePtr val = parse_value();
            v->array.push_back(val);
            skip_ws();
            char c = peek();
            if (c == ',') { i_++; continue; }
            if (c == ']') { i_++; break; }
            fail("expected ',' or ']' in array");
        }
        return v;
    }

    std::string parse_string_raw() {
        i_++; // consume opening quote
        std::string out;
        while (true) {
            if (i_ >= s_.size()) fail("unterminated string");
            char c = s_[i_++];
            if (c == '"') break;
            if (c == '\\') {
                if (i_ >= s_.size()) fail("unterminated escape");
                char e = s_[i_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'n': out.push_back('\n'); break;
                    case 't': out.push_back('\t'); break;
                    case 'r': out.push_back('\r'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'u': {
                        if (i_ + 4 > s_.size()) fail("bad \\u escape");
                        // Minimal: accept only ASCII code points.
                        int code = 0;
                        for (int k = 0; k < 4; k++) {
                            char h = s_[i_++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                            else fail("bad hex digit in \\u escape");
                        }
                        if (code < 128) out.push_back(static_cast<char>(code));
                        else out.push_back('?');
                        break;
                    }
                    default: fail("bad escape character");
                }
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

    ValuePtr parse_string_value() {
        auto v = std::make_shared<Value>();
        v->type = Type::String;
        v->str = parse_string_raw();
        return v;
    }

    ValuePtr parse_number() {
        size_t start = i_;
        if (peek() == '-') i_++;
        while (i_ < s_.size()) {
            char c = s_[i_];
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' ||
                c == '+' || c == '-') i_++;
            else break;
        }
        std::string num = s_.substr(start, i_ - start);
        auto v = std::make_shared<Value>();
        v->type = Type::Number;
        try {
            v->number = std::stod(num);
        } catch (...) {
            fail("invalid number literal");
        }
        return v;
    }

    ValuePtr parse_bool() {
        auto v = std::make_shared<Value>();
        v->type = Type::Bool;
        if (s_.compare(i_, 4, "true") == 0) { v->boolean = true; i_ += 4; }
        else if (s_.compare(i_, 5, "false") == 0) { v->boolean = false; i_ += 5; }
        else fail("invalid literal");
        return v;
    }

    ValuePtr parse_null() {
        auto v = std::make_shared<Value>();
        v->type = Type::Null;
        if (s_.compare(i_, 4, "null") == 0) i_ += 4;
        else fail("invalid literal");
        return v;
    }
};

} // namespace acnjson

#endif // ACN_JSON_HPP
