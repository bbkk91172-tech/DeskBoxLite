#include "core/JsonUtil.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace dbl {

namespace {

constexpr int kMaxNestingDepth = 128;

void AppendUtf8Codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class Parser {
public:
    explicit Parser(const std::string& input) : s_(input), pos_(0) {
        // Skip optional UTF-8 BOM
        if (s_.size() >= 3 &&
            static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB &&
            static_cast<unsigned char>(s_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    bool Parse(JsonValue& out) {
        SkipWhitespace();
        if (!ParseValue(out, 0)) {
            return false;
        }
        SkipWhitespace();
        if (pos_ != s_.size()) {
            return Fail("Unexpected trailing characters");
        }
        return true;
    }

    const std::string& Error() const { return err_; }

private:
    const std::string& s_;
    size_t pos_;
    std::string err_;

    bool Fail(const std::string& msg) {
        if (err_.empty()) {
            err_ = msg + " at offset " + std::to_string(pos_);
        }
        return false;
    }

    void SkipWhitespace() {
        while (pos_ < s_.size()) {
            const char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool MatchLiteral(const char* lit) {
        size_t i = 0;
        while (lit[i] != '\0') {
            if (pos_ + i >= s_.size() || s_[pos_ + i] != lit[i]) {
                return false;
            }
            ++i;
        }
        pos_ += i;
        return true;
    }

    bool ParseHex4(uint32_t& out) {
        if (pos_ + 4 > s_.size()) {
            return Fail("Incomplete \\uXXXX escape");
        }
        uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_ + static_cast<size_t>(i)];
            val <<= 4;
            if (c >= '0' && c <= '9') {
                val |= static_cast<uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                val |= static_cast<uint32_t>(10 + (c - 'a'));
            } else if (c >= 'A' && c <= 'F') {
                val |= static_cast<uint32_t>(10 + (c - 'A'));
            } else {
                return Fail("Invalid hex digit in \\uXXXX escape");
            }
        }
        pos_ += 4;
        out = val;
        return true;
    }

    bool ParseString(std::string& out) {
        if (pos_ >= s_.size() || s_[pos_] != '"') {
            return Fail("Expected '\"'");
        }
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const unsigned char ch = static_cast<unsigned char>(s_[pos_++]);
            if (ch == '"') {
                return true;
            }
            if (ch < 0x20) {
                return Fail("Unescaped control character in string");
            }
            if (ch == '\\') {
                if (pos_ >= s_.size()) {
                    return Fail("Unterminated escape sequence");
                }
                const char esc = s_[pos_++];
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
                        if (!ParseHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') {
                                return Fail("Missing low surrogate after high surrogate");
                            }
                            pos_ += 2;
                            uint32_t low = 0;
                            if (!ParseHex4(low)) return false;
                            if (low < 0xDC00 || low > 0xDFFF) {
                                return Fail("Invalid low surrogate code unit");
                            }
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            return Fail("Unexpected lone low surrogate");
                        }
                        AppendUtf8Codepoint(out, cp);
                        break;
                    }
                    default:
                        return Fail("Invalid escape character");
                }
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
        return Fail("Unterminated string");
    }

    bool ParseNumber(double& out) {
        const size_t start = pos_;
        if (pos_ < s_.size() && s_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= s_.size()) {
            return Fail("Invalid number");
        }
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
                ++pos_;
            }
        } else {
            return Fail("Invalid number");
        }

        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                return Fail("Invalid fractional number");
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
                ++pos_;
            }
        }

        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') {
                return Fail("Invalid exponent in number");
            }
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
                ++pos_;
            }
        }

        const std::string numStr = s_.substr(start, pos_ - start);
        char* endPtr = nullptr;
        const double val = std::strtod(numStr.c_str(), &endPtr);
        if (endPtr == numStr.c_str() || !std::isfinite(val)) {
            return Fail("Number out of range");
        }
        out = val;
        return true;
    }

    bool ParseArray(JsonValue& out, int depth) {
        if (depth >= kMaxNestingDepth) {
            return Fail("Maximum nesting depth exceeded");
        }
        ++pos_; // skip '['
        out = JsonValue::MakeArray();
        SkipWhitespace();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            return true;
        }
        for (;;) {
            SkipWhitespace();
            JsonValue elem;
            if (!ParseValue(elem, depth + 1)) {
                return false;
            }
            out.PushBack(std::move(elem));
            SkipWhitespace();
            if (pos_ >= s_.size()) {
                return Fail("Unterminated array");
            }
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return Fail("Expected ',' or ']' in array");
        }
    }

    bool ParseObject(JsonValue& out, int depth) {
        if (depth >= kMaxNestingDepth) {
            return Fail("Maximum nesting depth exceeded");
        }
        ++pos_; // skip '{'
        out = JsonValue::MakeObject();
        SkipWhitespace();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            return true;
        }
        for (;;) {
            SkipWhitespace();
            std::string key;
            if (!ParseString(key)) {
                return false;
            }
            SkipWhitespace();
            if (pos_ >= s_.size() || s_[pos_] != ':') {
                return Fail("Expected ':' after object key");
            }
            ++pos_;
            SkipWhitespace();
            JsonValue val;
            if (!ParseValue(val, depth + 1)) {
                return false;
            }
            out.Set(key, std::move(val));
            SkipWhitespace();
            if (pos_ >= s_.size()) {
                return Fail("Unterminated object");
            }
            if (s_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return Fail("Expected ',' or '}' in object");
        }
    }

    bool ParseValue(JsonValue& out, int depth) {
        if (pos_ >= s_.size()) {
            return Fail("Unexpected end of input");
        }
        const char c = s_[pos_];
        if (c == 'n') {
            if (!MatchLiteral("null")) return Fail("Invalid literal");
            out = JsonValue::MakeNull();
            return true;
        }
        if (c == 't') {
            if (!MatchLiteral("true")) return Fail("Invalid literal");
            out = JsonValue::MakeBool(true);
            return true;
        }
        if (c == 'f') {
            if (!MatchLiteral("false")) return Fail("Invalid literal");
            out = JsonValue::MakeBool(false);
            return true;
        }
        if (c == '"') {
            std::string str;
            if (!ParseString(str)) return false;
            out = JsonValue::MakeString(std::move(str));
            return true;
        }
        if (c == '[') {
            return ParseArray(out, depth);
        }
        if (c == '{') {
            return ParseObject(out, depth);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            double num = 0.0;
            if (!ParseNumber(num)) return false;
            out = JsonValue::MakeNumber(num);
            return true;
        }
        return Fail("Unexpected character");
    }
};

void EscapeString(std::string& out, const std::string& s) {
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
                    char buf[8] = {};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void AppendIndent(std::string& out, int depth, int indentSpaces) {
    if (indentSpaces <= 0) return;
    out.append(static_cast<size_t>(depth * indentSpaces), ' ');
}

void WriteValue(std::string& out, const JsonValue& v, bool pretty, int indentSpaces, int depth) {
    switch (v.GetType()) {
        case JsonValue::Type::Null:
            out += "null";
            break;
        case JsonValue::Type::Bool:
            out += v.AsBool() ? "true" : "false";
            break;
        case JsonValue::Type::Number: {
            const double d = v.AsDouble();
            if (!std::isfinite(d)) {
                out += "null";
                break;
            }
            const double rounded = std::trunc(d);
            if (d == rounded &&
                d >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
                d < static_cast<double>(std::numeric_limits<int64_t>::max())) {
                out += std::to_string(static_cast<int64_t>(d));
            } else {
                char buf[64] = {};
                std::snprintf(buf, sizeof(buf), "%.17g", d);
                out += buf;
            }
            break;
        }
        case JsonValue::Type::String:
            EscapeString(out, v.AsString());
            break;
        case JsonValue::Type::Array: {
            const auto& arr = v.AsArray();
            if (arr.empty()) {
                out += "[]";
                break;
            }
            out.push_back('[');
            if (pretty) out.push_back('\n');
            for (size_t i = 0; i < arr.size(); ++i) {
                if (pretty) AppendIndent(out, depth + 1, indentSpaces);
                WriteValue(out, arr[i], pretty, indentSpaces, depth + 1);
                if (i + 1 < arr.size()) out.push_back(',');
                if (pretty) out.push_back('\n');
            }
            if (pretty) AppendIndent(out, depth, indentSpaces);
            out.push_back(']');
            break;
        }
        case JsonValue::Type::Object: {
            const auto& obj = v.AsObject();
            if (obj.empty()) {
                out += "{}";
                break;
            }
            out.push_back('{');
            if (pretty) out.push_back('\n');
            for (size_t i = 0; i < obj.size(); ++i) {
                if (pretty) AppendIndent(out, depth + 1, indentSpaces);
                EscapeString(out, obj[i].first);
                out += pretty ? ": " : ":";
                WriteValue(out, obj[i].second, pretty, indentSpaces, depth + 1);
                if (i + 1 < obj.size()) out.push_back(',');
                if (pretty) out.push_back('\n');
            }
            if (pretty) AppendIndent(out, depth, indentSpaces);
            out.push_back('}');
            break;
        }
    }
}

} // namespace

bool ParseJson(const std::string& input, JsonValue& outValue, std::string* outError) {
    Parser parser(input);
    if (!parser.Parse(outValue)) {
        if (outError) {
            *outError = parser.Error();
        }
        return false;
    }
    return true;
}

std::string SerializeJson(const JsonValue& value, bool pretty, int indentSpaces) {
    std::string out;
    out.reserve(256);
    WriteValue(out, value, pretty, indentSpaces, 0);
    if (pretty) {
        out.push_back('\n');
    }
    return out;
}

} // namespace dbl
