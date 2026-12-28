#pragma once

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace dbl {

class JsonValue {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<JsonValue>;
    using Object = std::vector<std::pair<std::string, JsonValue>>;

    JsonValue() : type_(Type::Null) {}
    explicit JsonValue(bool b) : type_(Type::Bool), boolVal_(b) {}
    explicit JsonValue(double n) : type_(Type::Number), numVal_(n) {}
    explicit JsonValue(int64_t n) : type_(Type::Number), numVal_(static_cast<double>(n)) {}
    explicit JsonValue(int n) : type_(Type::Number), numVal_(static_cast<double>(n)) {}
    explicit JsonValue(std::string s) : type_(Type::String), strVal_(std::move(s)) {}
    explicit JsonValue(const char* s) : type_(Type::String), strVal_(s ? s : "") {}
    explicit JsonValue(Array arr) : type_(Type::Array), arrVal_(std::move(arr)) {}
    explicit JsonValue(Object obj) : type_(Type::Object), objVal_(std::move(obj)) {}

    static JsonValue MakeNull() { return JsonValue(); }
    static JsonValue MakeBool(bool b) { return JsonValue(b); }
    static JsonValue MakeNumber(double n) { return JsonValue(n); }
    static JsonValue MakeString(std::string s) { return JsonValue(std::move(s)); }
    static JsonValue MakeArray() { return JsonValue(Array{}); }
    static JsonValue MakeObject() { return JsonValue(Object{}); }

    Type GetType() const { return type_; }
    bool IsNull() const { return type_ == Type::Null; }
    bool IsBool() const { return type_ == Type::Bool; }
    bool IsNumber() const { return type_ == Type::Number; }
    bool IsString() const { return type_ == Type::String; }
    bool IsArray() const { return type_ == Type::Array; }
    bool IsObject() const { return type_ == Type::Object; }

    bool AsBool(bool defaultVal = false) const {
        return type_ == Type::Bool ? boolVal_ : defaultVal;
    }
    double AsDouble(double defaultVal = 0.0) const {
        return type_ == Type::Number ? numVal_ : defaultVal;
    }
    int64_t AsInt64(int64_t defaultVal = 0) const {
        if (type_ != Type::Number || !std::isfinite(numVal_)) return defaultVal;
        if (numVal_ >= static_cast<double>(std::numeric_limits<int64_t>::max())) {
            return std::numeric_limits<int64_t>::max();
        }
        if (numVal_ <= static_cast<double>(std::numeric_limits<int64_t>::min())) {
            return std::numeric_limits<int64_t>::min();
        }
        return static_cast<int64_t>(numVal_);
    }
    int AsInt(int defaultVal = 0) const {
        if (type_ != Type::Number || !std::isfinite(numVal_)) return defaultVal;
        if (numVal_ >= static_cast<double>(std::numeric_limits<int>::max())) {
            return std::numeric_limits<int>::max();
        }
        if (numVal_ <= static_cast<double>(std::numeric_limits<int>::min())) {
            return std::numeric_limits<int>::min();
        }
        return static_cast<int>(numVal_);
    }
    const std::string& AsString() const { return strVal_; }
    std::string AsStringOr(const std::string& defaultVal) const {
        return type_ == Type::String ? strVal_ : defaultVal;
    }
    const Array& AsArray() const { return arrVal_; }
    Array& AsArray() { return arrVal_; }
    const Object& AsObject() const { return objVal_; }
    Object& AsObject() { return objVal_; }

    void PushBack(JsonValue v) {
        if (type_ != Type::Array) {
            type_ = Type::Array;
            arrVal_.clear();
        }
        arrVal_.push_back(std::move(v));
    }

    const JsonValue* Find(const std::string& key) const {
        if (type_ != Type::Object) return nullptr;
        for (const auto& kv : objVal_) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    JsonValue* Find(const std::string& key) {
        if (type_ != Type::Object) return nullptr;
        for (auto& kv : objVal_) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    void Set(const std::string& key, JsonValue v) {
        if (type_ != Type::Object) {
            type_ = Type::Object;
            objVal_.clear();
        }
        for (auto& kv : objVal_) {
            if (kv.first == key) {
                kv.second = std::move(v);
                return;
            }
        }
        objVal_.emplace_back(key, std::move(v));
    }

    bool GetBool(const std::string& key, bool defaultVal = false) const {
        const auto* v = Find(key);
        return v ? v->AsBool(defaultVal) : defaultVal;
    }
    int GetInt(const std::string& key, int defaultVal = 0) const {
        const auto* v = Find(key);
        return v ? v->AsInt(defaultVal) : defaultVal;
    }
    double GetDouble(const std::string& key, double defaultVal = 0.0) const {
        const auto* v = Find(key);
        return v ? v->AsDouble(defaultVal) : defaultVal;
    }
    std::string GetString(const std::string& key, const std::string& defaultVal = "") const {
        const auto* v = Find(key);
        return (v && v->IsString()) ? v->AsString() : defaultVal;
    }

private:
    Type type_ = Type::Null;
    bool boolVal_ = false;
    double numVal_ = 0.0;
    std::string strVal_;
    Array arrVal_;
    Object objVal_;
};

// Parses UTF-8 JSON (accepts optional UTF-8 BOM). Returns true on success.
bool ParseJson(const std::string& input, JsonValue& outValue, std::string* outError = nullptr);

// Serializes JsonValue to UTF-8 JSON string (preserving raw UTF-8 characters cleanly).
std::string SerializeJson(const JsonValue& value, bool pretty = true, int indentSpaces = 2);

} // namespace dbl
