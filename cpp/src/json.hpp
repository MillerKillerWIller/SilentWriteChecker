// Minimal dependency-free JSON value, parser and pretty printer.
// Floats are rounded to two decimals and serialized with two decimals so the
// JSON report is stable and matches the Rust implementation byte for byte.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace swc {

double round2(double v);

class Json {
public:
    enum class Type { Null, Bool, Int, Float, String, Array, Object };

    Type type = Type::Null;
    bool bool_value = false;
    int64_t int_value = 0;
    double float_value = 0.0;
    std::string string_value;
    std::vector<Json> array_value;
    std::vector<std::pair<std::string, Json>> object_value;

    static Json null();
    static Json boolean(bool v);
    static Json integer(int64_t v);
    static Json floating(double v);
    static Json string(std::string v);
    static Json array();
    static Json object();

    void set(const std::string& key, Json value);
    void push(Json value);
    const Json* get(const std::string& key) const;

    bool is_null() const { return type == Type::Null; }
    bool is_string() const { return type == Type::String; }
    bool is_number() const { return type == Type::Int || type == Type::Float; }
    const std::string* as_string() const;
    bool as_bool() const;
    bool as_i64(int64_t& out) const;
    bool as_f64(double& out) const;

    std::string pretty() const;
    // Single-line JSON (used for compact JSONL history records).
    std::string compact() const;
    static bool parse(const std::string& text, Json& out, std::string& err);

private:
    void write_pretty(std::string& out, int indent) const;
    void write_compact(std::string& out) const;
};

} // namespace swc
