#include "json.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace swc {

double round2(double v) {
    if (!std::isfinite(v)) {
        return 0.0;
    }
    double r = std::round(v * 100.0) / 100.0;
    if (r == 0.0) {
        r = 0.0; // avoid negative zero
    }
    return r;
}

Json Json::null() {
    return Json();
}

Json Json::boolean(bool v) {
    Json j;
    j.type = Type::Bool;
    j.bool_value = v;
    return j;
}

Json Json::integer(int64_t v) {
    Json j;
    j.type = Type::Int;
    j.int_value = v;
    return j;
}

Json Json::floating(double v) {
    Json j;
    j.type = Type::Float;
    j.float_value = v;
    return j;
}

Json Json::string(std::string v) {
    Json j;
    j.type = Type::String;
    j.string_value = std::move(v);
    return j;
}

Json Json::array() {
    Json j;
    j.type = Type::Array;
    return j;
}

Json Json::object() {
    Json j;
    j.type = Type::Object;
    return j;
}

void Json::set(const std::string& key, Json value) {
    if (type != Type::Object) {
        type = Type::Object;
        object_value.clear();
    }
    for (auto& kv : object_value) {
        if (kv.first == key) {
            kv.second = std::move(value);
            return;
        }
    }
    object_value.emplace_back(key, std::move(value));
}

void Json::push(Json value) {
    if (type != Type::Array) {
        type = Type::Array;
        array_value.clear();
    }
    array_value.push_back(std::move(value));
}

const Json* Json::get(const std::string& key) const {
    if (type != Type::Object) {
        return nullptr;
    }
    for (const auto& kv : object_value) {
        if (kv.first == key) {
            return &kv.second;
        }
    }
    return nullptr;
}

const std::string* Json::as_string() const {
    return type == Type::String ? &string_value : nullptr;
}

bool Json::as_bool() const {
    return type == Type::Bool && bool_value;
}

bool Json::as_i64(int64_t& out) const {
    if (type == Type::Int) {
        out = int_value;
        return true;
    }
    if (type == Type::Float && std::isfinite(float_value) && std::fmod(float_value, 1.0) == 0.0) {
        out = static_cast<int64_t>(float_value);
        return true;
    }
    return false;
}

bool Json::as_f64(double& out) const {
    if (type == Type::Int) {
        out = static_cast<double>(int_value);
        return true;
    }
    if (type == Type::Float) {
        out = float_value;
        return true;
    }
    return false;
}

namespace {

void append_escaped(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    out.push_back('"');
}

void append_indent(std::string& out, int n) {
    out.append(static_cast<size_t>(n) * 2, ' ');
}

} // namespace

void Json::write_pretty(std::string& out, int indent) const {
    switch (type) {
    case Type::Null:
        out += "null";
        break;
    case Type::Bool:
        out += bool_value ? "true" : "false";
        break;
    case Type::Int:
        out += std::to_string(int_value);
        break;
    case Type::Float: {
        char buf[64];
        double v = std::isfinite(float_value) ? round2(float_value) : 0.0;
        if (v == 0.0) {
            v = 0.0; // avoid "-0.00"
        }
        std::snprintf(buf, sizeof(buf), "%.2f", v);
        out += buf;
        break;
    }
    case Type::String:
        append_escaped(out, string_value);
        break;
    case Type::Array:
        if (array_value.empty()) {
            out += "[]";
            break;
        }
        out += "[\n";
        for (size_t i = 0; i < array_value.size(); ++i) {
            append_indent(out, indent + 1);
            array_value[i].write_pretty(out, indent + 1);
            if (i + 1 < array_value.size()) {
                out += ",";
            }
            out += "\n";
        }
        append_indent(out, indent);
        out += "]";
        break;
    case Type::Object:
        if (object_value.empty()) {
            out += "{}";
            break;
        }
        out += "{\n";
        for (size_t i = 0; i < object_value.size(); ++i) {
            append_indent(out, indent + 1);
            append_escaped(out, object_value[i].first);
            out += ": ";
            object_value[i].second.write_pretty(out, indent + 1);
            if (i + 1 < object_value.size()) {
                out += ",";
            }
            out += "\n";
        }
        append_indent(out, indent);
        out += "}";
        break;
    }
}

std::string Json::pretty() const {
    std::string out;
    write_pretty(out, 0);
    out.push_back('\n');
    return out;
}

void Json::write_compact(std::string& out) const {
    switch (type) {
    case Type::Null:
        out += "null";
        break;
    case Type::Bool:
        out += bool_value ? "true" : "false";
        break;
    case Type::Int:
        out += std::to_string(int_value);
        break;
    case Type::Float: {
        char buf[64];
        double v = std::isfinite(float_value) ? round2(float_value) : 0.0;
        if (v == 0.0) {
            v = 0.0; // avoid "-0.00"
        }
        std::snprintf(buf, sizeof(buf), "%.2f", v);
        out += buf;
        break;
    }
    case Type::String:
        append_escaped(out, string_value);
        break;
    case Type::Array:
        out += "[";
        for (size_t i = 0; i < array_value.size(); ++i) {
            if (i > 0) {
                out += ",";
            }
            array_value[i].write_compact(out);
        }
        out += "]";
        break;
    case Type::Object:
        out += "{";
        for (size_t i = 0; i < object_value.size(); ++i) {
            if (i > 0) {
                out += ",";
            }
            append_escaped(out, object_value[i].first);
            out += ":";
            object_value[i].second.write_compact(out);
        }
        out += "}";
        break;
    }
}

std::string Json::compact() const {
    std::string out;
    write_compact(out);
    return out;
}

// ---------------------------------------------------------------------------
// Parser
// ---------------------------------------------------------------------------

namespace {

class Parser {
public:
    explicit Parser(const std::string& text) : text_(text) {}

    bool parse(Json& out, std::string& err) {
        skip_ws();
        if (!parse_value(out, 0)) {
            err = error_;
            return false;
        }
        skip_ws();
        if (pos_ != text_.size()) {
            err = "unexpected trailing characters at offset " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    const std::string& text_;
    size_t pos_ = 0;
    std::string error_;

    bool fail(const std::string& msg) {
        if (error_.empty()) {
            error_ = msg + " at offset " + std::to_string(pos_);
        }
        return false;
    }

    void skip_ws() {
        while (pos_ < text_.size()) {
            char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parse_value(Json& out, int depth) {
        if (depth > 64) {
            return fail("nesting too deep");
        }
        if (pos_ >= text_.size()) {
            return fail("unexpected end of input");
        }
        char c = text_[pos_];
        if (c == '{') return parse_object(out, depth);
        if (c == '[') return parse_array(out, depth);
        if (c == '"') {
            std::string s;
            if (!parse_string(s)) return false;
            out = Json::string(std::move(s));
            return true;
        }
        if (c == 't') return parse_literal("true", Json::boolean(true), out);
        if (c == 'f') return parse_literal("false", Json::boolean(false), out);
        if (c == 'n') return parse_literal("null", Json::null(), out);
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(out);
        return fail("unexpected character");
    }

    bool parse_literal(const char* lit, Json value, Json& out) {
        size_t len = 0;
        while (lit[len] != '\0') ++len;
        if (text_.compare(pos_, len, lit) != 0) {
            return fail("invalid literal");
        }
        pos_ += len;
        out = std::move(value);
        return true;
    }

    bool parse_object(Json& out, int depth) {
        ++pos_; // '{'
        out = Json::object();
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                return fail("expected string key");
            }
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                return fail("expected ':'");
            }
            ++pos_;
            skip_ws();
            Json val;
            if (!parse_value(val, depth + 1)) return false;
            if (out.get(key) != nullptr) {
                return fail("duplicate key \"" + key + "\"");
            }
            out.set(key, std::move(val));
            skip_ws();
            if (pos_ >= text_.size()) {
                return fail("unterminated object");
            }
            char c = text_[pos_++];
            if (c == '}') return true;
            if (c != ',') return fail("expected ',' or '}'");
        }
    }

    bool parse_array(Json& out, int depth) {
        ++pos_; // '['
        out = Json::array();
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            Json val;
            if (!parse_value(val, depth + 1)) return false;
            out.push(std::move(val));
            skip_ws();
            if (pos_ >= text_.size()) {
                return fail("unterminated array");
            }
            char c = text_[pos_++];
            if (c == ']') return true;
            if (c != ',') return fail("expected ',' or ']'");
        }
    }

    static int hex_val(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool parse_hex4(uint32_t& out) {
        if (pos_ + 4 > text_.size()) {
            return fail("incomplete \\u escape");
        }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            int h = hex_val(text_[pos_ + static_cast<size_t>(i)]);
            if (h < 0) return fail("invalid hex digit in \\u escape");
            v = (v << 4) | static_cast<uint32_t>(h);
        }
        pos_ += 4;
        out = v;
        return true;
    }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool parse_string(std::string& out) {
        ++pos_; // opening quote
        out.clear();
        while (pos_ < text_.size()) {
            unsigned char c = static_cast<unsigned char>(text_[pos_++]);
            if (c == '"') {
                return true;
            }
            if (c < 0x20) {
                return fail("unescaped control character in string");
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (pos_ >= text_.size()) {
                return fail("unterminated escape");
            }
            char esc = text_[pos_++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint32_t cp = 0;
                if (!parse_hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 2 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                        return fail("lone high surrogate");
                    }
                    pos_ += 2;
                    uint32_t low = 0;
                    if (!parse_hex4(low)) return false;
                    if (low < 0xDC00 || low > 0xDFFF) {
                        return fail("invalid low surrogate");
                    }
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return fail("lone low surrogate");
                }
                append_utf8(out, cp);
                break;
            }
            default:
                return fail("invalid escape sequence");
            }
        }
        return fail("unterminated string");
    }

    bool parse_number(Json& out) {
        size_t start = pos_;
        if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;
        if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
            return fail("invalid number");
        }
        if (text_[pos_] == '0') {
            ++pos_;
        } else {
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        bool is_float = false;
        if (pos_ < text_.size() && text_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                return fail("invalid fraction in number");
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                return fail("invalid exponent in number");
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        const char* begin = text_.data() + start;
        const char* end = text_.data() + pos_;
        if (is_float) {
            double v = 0.0;
            auto res = std::from_chars(begin, end, v);
            if (res.ec != std::errc() || res.ptr != end || !std::isfinite(v)) {
                return fail("invalid number");
            }
            out = Json::floating(v);
            return true;
        }
        int64_t v = 0;
        auto res = std::from_chars(begin, end, v);
        if (res.ec == std::errc::result_out_of_range) {
            double d = 0.0;
            auto res2 = std::from_chars(begin, end, d);
            if (res2.ec != std::errc() || res2.ptr != end || !std::isfinite(d)) {
                return fail("number out of range");
            }
            out = Json::floating(d);
            return true;
        }
        if (res.ec != std::errc() || res.ptr != end) {
            return fail("invalid integer");
        }
        out = Json::integer(v);
        return true;
    }
};

} // namespace

bool Json::parse(const std::string& text, Json& out, std::string& err) {
    Parser p(text);
    return p.parse(out, err);
}

} // namespace swc
