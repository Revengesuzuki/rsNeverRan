// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace rsnr {

// Small JSON value: enough for our records, ctest's listing and gtest's listing.
class Json {
public:
    enum class Kind { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(bool b) : kind_(Kind::Bool), bool_(b) {}
    Json(double n) : kind_(Kind::Number), num_(n) {}
    Json(int n) : Json(static_cast<double>(n)) {}
    Json(std::size_t n) : Json(static_cast<double>(n)) {}
    Json(std::string s) : kind_(Kind::String), str_(std::move(s)) {}
    Json(const char* s) : Json(std::string(s)) {}

    static Json array() { Json j; j.kind_ = Kind::Array; return j; }
    static Json object() { Json j; j.kind_ = Kind::Object; return j; }
    static Json parse(std::string_view text);  // throws std::runtime_error

    Kind kind() const { return kind_; }
    bool isArray() const { return kind_ == Kind::Array; }
    bool isObject() const { return kind_ == Kind::Object; }
    bool isString() const { return kind_ == Kind::String; }

    bool boolean(bool fallback = false) const { return kind_ == Kind::Bool ? bool_ : fallback; }
    int integer(int fallback = 0) const;
    const std::string& string() const { return str_; }
    const std::vector<Json>& items() const { return arr_; }
    const std::map<std::string, Json>& members() const { return obj_; }

    // Missing keys give a null value, so lookups can be chained.
    const Json& operator[](const std::string& key) const;
    Json& set(const std::string& key, Json value);
    void push(Json value) { arr_.push_back(std::move(value)); }

    std::string dump(int indent = 0) const;

private:
    void write(std::string& out, int indent) const;
    Kind kind_ = Kind::Null;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    std::vector<Json> arr_;
    std::map<std::string, Json> obj_;
};

}  // namespace rsnr
