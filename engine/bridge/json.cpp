#include "json.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace gomoku::bridge_json {
namespace {

constexpr int kMaxDepth = 128;

void append_utf8(std::string& out, const unsigned int cp) {
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0x10FFFFU) {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        throw std::runtime_error("invalid unicode code point");
    }
}

void append_escaped_string(std::string& out, const std::string& text) {
    static const char* hex = "0123456789abcdef";
    out.push_back('"');
    for (const unsigned char ch : text) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20U) {
                    out += "\\u00";
                    out.push_back(hex[(ch >> 4U) & 0x0FU]);
                    out.push_back(hex[ch & 0x0FU]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
}

void append_number(std::string& out, const Json& value) {
    if (value.is_integer_number()) {
        long long integer = 0;
        if (value.get_int64(integer)) {
            out += std::to_string(integer);
            return;
        }
    }
    double number = 0.0;
    if (!value.get_double(number)) {
        out += "null";
        return;
    }
    if (!std::isfinite(number)) {
        out += "null";
        return;
    }
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::setprecision(17) << number;
    std::string text = stream.str();
    // 与 Python JSON 的浮点外观保持一致，整数值浮点仍带小数点。
    if (text.find_first_of(".eE") == std::string::npos) text += ".0";
    out += text;
}

void dump_value(std::string& out, const Json& value) {
    switch (value.type()) {
        case Json::Type::Null:
            out += "null";
            break;
        case Json::Type::Bool: {
            bool flag = false;
            value.get_bool(flag);
            out += flag ? "true" : "false";
            break;
        }
        case Json::Type::Number:
            append_number(out, value);
            break;
        case Json::Type::String: {
            std::string text;
            value.get_string(text);
            append_escaped_string(out, text);
            break;
        }
        case Json::Type::Array: {
            out.push_back('[');
            bool first = true;
            for (const Json& item : value.items()) {
                if (!first) out.push_back(',');
                first = false;
                dump_value(out, item);
            }
            out.push_back(']');
            break;
        }
        case Json::Type::Object: {
            out.push_back('{');
            bool first = true;
            for (const auto& [key, item] : value.members()) {
                if (!first) out.push_back(',');
                first = false;
                append_escaped_string(out, key);
                out.push_back(':');
                dump_value(out, item);
            }
            out.push_back('}');
            break;
        }
    }
}

}  // namespace

Json::Json(std::nullptr_t) : type_(Type::Null) {}
Json::Json(const bool value) : type_(Type::Bool), bool_(value) {}
Json::Json(const int value)
    : type_(Type::Number), integer_(true), int_(value), number_(value) {}
Json::Json(const long long value)
    : type_(Type::Number), integer_(true), int_(value), number_(static_cast<double>(value)) {}
Json::Json(const std::size_t value)
    : type_(Type::Number),
      integer_(true),
      int_(static_cast<long long>(value)),
      number_(static_cast<double>(value)) {}
Json::Json(const double value)
    : type_(Type::Number), integer_(false), number_(value) {}
Json::Json(const char* value)
    : type_(Type::String), string_(value ? value : "") {}
Json::Json(std::string value)
    : type_(Type::String), string_(std::move(value)) {}
Json::Json(Array value)
    : type_(Type::Array), array_(std::move(value)) {}
Json::Json(Object value)
    : type_(Type::Object), object_(std::move(value)) {}

Json Json::array() {
    Json value;
    value.type_ = Type::Array;
    return value;
}

Json Json::object() {
    Json value;
    value.type_ = Type::Object;
    return value;
}

bool Json::get_bool(bool& out) const noexcept {
    if (type_ != Type::Bool) return false;
    out = bool_;
    return true;
}

bool Json::get_int64(long long& out) const noexcept {
    if (type_ != Type::Number) return false;
    if (!integer_) {
        if (!std::isfinite(number_)) return false;
        const double rounded = std::trunc(number_);
        if (rounded != number_) return false;
        if (number_ < static_cast<double>(std::numeric_limits<long long>::min())
            || number_ > static_cast<double>(std::numeric_limits<long long>::max())) {
            return false;
        }
        out = static_cast<long long>(number_);
        return true;
    }
    out = int_;
    return true;
}

bool Json::get_int(int& out) const noexcept {
    long long value = 0;
    if (!get_int64(value)) return false;
    if (value < std::numeric_limits<int>::min()
        || value > std::numeric_limits<int>::max()) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

bool Json::get_double(double& out) const noexcept {
    if (type_ != Type::Number) return false;
    if (integer_) {
        out = static_cast<double>(int_);
    } else {
        out = number_;
    }
    return std::isfinite(out);
}

bool Json::get_string(std::string& out) const {
    if (type_ != Type::String) return false;
    out = string_;
    return true;
}

const Json* Json::find(const std::string_view key) const noexcept {
    if (type_ != Type::Object) return nullptr;
    const auto it = object_.find(std::string(key));
    if (it == object_.end()) return nullptr;
    return &it->second;
}

Json* Json::find(const std::string_view key) noexcept {
    if (type_ != Type::Object) return nullptr;
    const auto it = object_.find(std::string(key));
    if (it == object_.end()) return nullptr;
    return &it->second;
}

Json& Json::operator[](std::string key) {
    if (type_ != Type::Object) {
        type_ = Type::Object;
        object_.clear();
    }
    return object_[std::move(key)];
}

const Json& Json::at(const std::string_view key) const {
    const Json* found = find(key);
    if (!found) throw std::out_of_range("missing json key");
    return *found;
}

void Json::push_back(Json value) {
    if (type_ != Type::Array) {
        type_ = Type::Array;
        array_.clear();
    }
    array_.push_back(std::move(value));
}

std::string Json::dump() const {
    std::string out;
    dump_value(out, *this);
    return out;
}

class Parser {
public:
    explicit Parser(const std::string_view text) : text_(text) {}

    Json parse() {
        skip_ws();
        Json value = parse_value(0);
        skip_ws();
        if (pos_ != text_.size()) {
            throw std::runtime_error("trailing characters after json value");
        }
        return value;
    }

private:
    const std::string_view text_;
    std::size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < text_.size()) {
            const char ch = text_[pos_];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    char peek() const {
        if (pos_ >= text_.size()) throw std::runtime_error("unexpected end of json");
        return text_[pos_];
    }

    char take() {
        const char ch = peek();
        ++pos_;
        return ch;
    }

    void expect(const char expected) {
        if (take() != expected) throw std::runtime_error("unexpected json token");
    }

    Json parse_value(const int depth) {
        if (depth > kMaxDepth) throw std::runtime_error("json nesting too deep");
        skip_ws();
        const char ch = peek();
        switch (ch) {
            case 'n': return parse_literal("null", Json(nullptr));
            case 't': return parse_literal("true", Json(true));
            case 'f': return parse_literal("false", Json(false));
            case '"': return Json(parse_string());
            case '[': return parse_array(depth + 1);
            case '{': return parse_object(depth + 1);
            default:
                if (ch == '-' || (ch >= '0' && ch <= '9')) return parse_number();
                throw std::runtime_error("invalid json value");
        }
    }

    Json parse_literal(const char* literal, Json value) {
        const std::string_view token(literal);
        if (text_.substr(pos_, token.size()) != token) {
            throw std::runtime_error("invalid json literal");
        }
        pos_ += token.size();
        return value;
    }

    unsigned int parse_hex4() {
        if (pos_ + 4 > text_.size()) throw std::runtime_error("short unicode escape");
        unsigned int value = 0;
        for (int i = 0; i < 4; ++i) {
            const char ch = text_[pos_++];
            value <<= 4U;
            if (ch >= '0' && ch <= '9') {
                value |= static_cast<unsigned int>(ch - '0');
            } else if (ch >= 'a' && ch <= 'f') {
                value |= static_cast<unsigned int>(ch - 'a' + 10);
            } else if (ch >= 'A' && ch <= 'F') {
                value |= static_cast<unsigned int>(ch - 'A' + 10);
            } else {
                throw std::runtime_error("invalid unicode escape");
            }
        }
        return value;
    }

    std::string parse_string() {
        expect('"');
        std::string out;
        while (true) {
            if (pos_ >= text_.size()) throw std::runtime_error("unterminated json string");
            const unsigned char ch = static_cast<unsigned char>(text_[pos_++]);
            if (ch == '"') break;
            if (ch < 0x20U) throw std::runtime_error("control character in json string");
            if (ch != '\\') {
                out.push_back(static_cast<char>(ch));
                continue;
            }
            const char escaped = take();
            switch (escaped) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    unsigned int cp = parse_hex4();
                    if (cp >= 0xD800U && cp <= 0xDBFFU) {
                        if (pos_ + 2 > text_.size()
                            || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                            throw std::runtime_error("missing low surrogate");
                        }
                        pos_ += 2;
                        const unsigned int low = parse_hex4();
                        if (low < 0xDC00U || low > 0xDFFFU) {
                            throw std::runtime_error("invalid low surrogate");
                        }
                        cp = 0x10000U + ((cp - 0xD800U) << 10U) + (low - 0xDC00U);
                    } else if (cp >= 0xDC00U && cp <= 0xDFFFU) {
                        throw std::runtime_error("unexpected low surrogate");
                    }
                    append_utf8(out, cp);
                    break;
                }
                default:
                    throw std::runtime_error("invalid json escape");
            }
        }
        return out;
    }

    Json parse_number() {
        const std::size_t start = pos_;
        if (text_[pos_] == '-') ++pos_;
        if (pos_ >= text_.size()) throw std::runtime_error("invalid json number");
        if (text_[pos_] == '0') {
            ++pos_;
        } else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        } else {
            throw std::runtime_error("invalid json number");
        }
        bool is_integer = true;
        if (pos_ < text_.size() && text_[pos_] == '.') {
            is_integer = false;
            ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                throw std::runtime_error("invalid json fraction");
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            is_integer = false;
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') {
                throw std::runtime_error("invalid json exponent");
            }
            while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        }
        const std::string token(text_.substr(start, pos_ - start));
        if (is_integer) {
            try {
                std::size_t used = 0;
                const long long value = std::stoll(token, &used, 10);
                if (used == token.size()) return Json(value);
            } catch (const std::exception&) {
                // 超出 int64 时按 double 解析，由字段读取阶段拒绝。
            }
        }
        const double value = std::strtod(token.c_str(), nullptr);
        if (!std::isfinite(value)) throw std::runtime_error("json number out of range");
        return Json(value);
    }

    Json parse_array(const int depth) {
        expect('[');
        Json out = Json::array();
        skip_ws();
        if (peek() == ']') {
            ++pos_;
            return out;
        }
        while (true) {
            out.push_back(parse_value(depth));
            skip_ws();
            const char ch = take();
            if (ch == ']') break;
            if (ch != ',') throw std::runtime_error("expected comma in json array");
        }
        return out;
    }

    Json parse_object(const int depth) {
        expect('{');
        Json out = Json::object();
        skip_ws();
        if (peek() == '}') {
            ++pos_;
            return out;
        }
        while (true) {
            skip_ws();
            if (peek() != '"') throw std::runtime_error("expected json object key");
            std::string key = parse_string();
            skip_ws();
            expect(':');
            out[std::move(key)] = parse_value(depth);
            skip_ws();
            const char ch = take();
            if (ch == '}') break;
            if (ch != ',') throw std::runtime_error("expected comma in json object");
        }
        return out;
    }
};

Json Json::parse(const std::string_view text) {
    return Parser(text).parse();
}

}  // namespace gomoku::bridge_json
