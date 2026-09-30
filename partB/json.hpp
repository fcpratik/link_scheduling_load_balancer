#pragma once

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
    explicit Parser(const std::string& text) : src_(text), pos_(0) {}

    ValuePtr parse() {
        skip_ws();
        ValuePtr v = parse_value();
        skip_ws();
        if (pos_ != src_.size())
            fail("trailing characters after JSON document");
        return v;
    }

private:
    const std::string& src_;
    size_t pos_;

    [[noreturn]] void fail(const std::string& msg) {
        throw std::runtime_error("malformed JSON: " + msg +
                                 " (at byte " + std::to_string(pos_) + ")");
    }

    void skip_ws() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') pos_++;
            else break;
        }
    }

    char peek() {
        if (pos_ >= src_.size()) fail("unexpected end of input");
        return src_[pos_];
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
        pos_++;
        skip_ws();
        if (peek() == '}') { pos_++; return v; }
        while (true) {
            skip_ws();
            if (peek() != '"') fail("expected string key in object");
            std::string key = parse_string_raw();
            skip_ws();
            if (peek() != ':') fail("expected ':' after object key");
            pos_++;
            v->object[key] = parse_value();
            skip_ws();
            char c = peek();
            if (c == ',') { pos_++; continue; }
            if (c == '}') { pos_++; break; }
            fail("expected ',' or '}' in object");
        }
        return v;
    }

    ValuePtr parse_array() {
        auto v = std::make_shared<Value>();
        v->type = Type::Array;
        pos_++;
        skip_ws();
        if (peek() == ']') { pos_++; return v; }
        while (true) {
            v->array.push_back(parse_value());
            skip_ws();
            char c = peek();
            if (c == ',') { pos_++; continue; }
            if (c == ']') { pos_++; break; }
            fail("expected ',' or ']' in array");
        }
        return v;
    }

    std::string parse_string_raw() {
        pos_++;
        std::string out;
        while (true) {
            if (pos_ >= src_.size()) fail("unterminated string");
            char c = src_[pos_++];
            if (c == '"') break;
            if (c == '\\') {
                if (pos_ >= src_.size()) fail("unterminated escape");
                char e = src_[pos_++];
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
                        if (pos_ + 4 > src_.size()) fail("bad \\u escape");
                        int code = 0;
                        for (int k = 0; k < 4; k++) {
                            char h = src_[pos_++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                            else fail("bad hex digit in \\u escape");
                        }
                        out.push_back(code < 128 ? static_cast<char>(code) : '?');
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
        size_t start = pos_;
        if (peek() == '-') pos_++;
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' ||
                c == '+' || c == '-') pos_++;
            else break;
        }
        auto v = std::make_shared<Value>();
        v->type = Type::Number;
        try {
            v->number = std::stod(src_.substr(start, pos_ - start));
        } catch (...) {
            fail("invalid number literal");
        }
        return v;
    }

    ValuePtr parse_bool() {
        auto v = std::make_shared<Value>();
        v->type = Type::Bool;
        if (src_.compare(pos_, 4, "true") == 0) { v->boolean = true; pos_ += 4; }
        else if (src_.compare(pos_, 5, "false") == 0) { v->boolean = false; pos_ += 5; }
        else fail("invalid literal");
        return v;
    }

    ValuePtr parse_null() {
        auto v = std::make_shared<Value>();
        v->type = Type::Null;
        if (src_.compare(pos_, 4, "null") == 0) pos_ += 4;
        else fail("invalid literal");
        return v;
    }
};

}
