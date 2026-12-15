#pragma once

// 零依赖 JSON 值类型：只服务 bridge 的单行请求/响应协议。
// 保留 UTF-8 原字节，负责转义、严格语法校验与基本类型读取。

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace gomoku::bridge_json {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    Json() = default;
    Json(std::nullptr_t);
    Json(bool value);
    Json(int value);
    Json(long long value);
    Json(std::size_t value);
    Json(double value);
    Json(const char* value);
    Json(std::string value);
    Json(Array value);
    Json(Object value);

    static Json array();
    static Json object();
    static Json parse(std::string_view text);

    Type type() const noexcept { return type_; }
    bool is_null() const noexcept { return type_ == Type::Null; }
    bool is_bool() const noexcept { return type_ == Type::Bool; }
    bool is_number() const noexcept { return type_ == Type::Number; }
    bool is_string() const noexcept { return type_ == Type::String; }
    bool is_array() const noexcept { return type_ == Type::Array; }
    bool is_object() const noexcept { return type_ == Type::Object; }
    bool is_integer_number() const noexcept { return type_ == Type::Number && integer_; }

    bool get_bool(bool& out) const noexcept;
    // 只接受 JSON 整数字面量（或整数值），不接受小数与布尔值。
    bool get_int(int& out) const noexcept;
    bool get_int64(long long& out) const noexcept;
    bool get_double(double& out) const noexcept;
    bool get_string(std::string& out) const;

    const Json* find(std::string_view key) const noexcept;
    Json* find(std::string_view key) noexcept;

    Json& operator[](std::string key);
    const Json& at(std::string_view key) const;
    void push_back(Json value);

    const Array& items() const noexcept { return array_; }
    const Object& members() const noexcept { return object_; }

    std::string dump() const;

private:
    friend class Parser;

    Type type_ = Type::Null;
    bool bool_ = false;
    bool integer_ = false;
    long long int_ = 0;
    double number_ = 0.0;
    std::string string_;
    Array array_;
    Object object_;
};

}  // namespace gomoku::bridge_json
