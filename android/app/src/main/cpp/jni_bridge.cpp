// Android JNI 适配层：只做 Java/Kotlin UTF-16 与标准 UTF-8 的转换和异常边界，
// 引擎/会话协议全部委托根引擎的 gomoku::handle_json，不在此复制规则或状态。
#include <jni.h>

#include <cstddef>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <string>

#include "engine/bridge/bridge.hpp"

namespace {

class StringChars {
public:
    StringChars(JNIEnv* env, jstring value)
        : env_(env), value_(value), chars_(env->GetStringChars(value, nullptr)) {}
    ~StringChars() {
        if (chars_ != nullptr) {
            env_->ReleaseStringChars(value_, chars_);
        }
    }
    StringChars(const StringChars&) = delete;
    StringChars& operator=(const StringChars&) = delete;

    const jchar* data() const noexcept { return chars_; }

private:
    JNIEnv* env_;
    jstring value_;
    const jchar* chars_;
};

// 将 Java 的 UTF-16 码元编码为标准 UTF-8；不直接使用 GetStringUTFChars，
// 因为 JNI 的 modified UTF-8 对 NUL 和增补平面字符的编码与协议要求不同。
std::string utf16_to_utf8(JNIEnv* env, jstring value) {
    if (value == nullptr) {
        throw std::invalid_argument("gomoku::handle_json request must not be null");
    }
    const jsize length = env->GetStringLength(value);
    StringChars chars(env, value);
    if (chars.data() == nullptr) {
        throw std::bad_alloc();
    }

    std::string out;
    out.reserve(static_cast<std::size_t>(length) * 3U);
    for (jsize i = 0; i < length; ++i) {
        std::uint32_t cp = chars.data()[i];
        if (cp >= 0xD800U && cp <= 0xDBFFU) {
            if (i + 1 < length) {
                const std::uint32_t low = chars.data()[i + 1];
                if (low >= 0xDC00U && low <= 0xDFFFU) {
                    cp = 0x10000U + ((cp - 0xD800U) << 10U) + (low - 0xDC00U);
                    ++i;
                } else {
                    cp = 0xFFFDU;
                }
            } else {
                cp = 0xFFFDU;
            }
        } else if (cp >= 0xDC00U && cp <= 0xDFFFU) {
            cp = 0xFFFDU;
        }

        if (cp <= 0x7FU) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFU) {
            out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else if (cp <= 0xFFFFU) {
            out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        } else {
            out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
        }
    }
    return out;
}

// 将标准 UTF-8 解码为 UTF-16，交给 NewString；非法字节序列替换为 U+FFFD。
std::u16string utf8_to_utf16(const std::string& input) {
    std::u16string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        const auto b0 = static_cast<unsigned char>(input[i]);
        std::uint32_t cp = 0xFFFDU;
        std::size_t consumed = 1;
        if (b0 < 0x80U) {
            cp = b0;
        } else if (b0 >= 0xC2U && b0 <= 0xDFU && i + 1 < input.size()) {
            const auto b1 = static_cast<unsigned char>(input[i + 1]);
            if ((b1 & 0xC0U) == 0x80U) {
                cp = (static_cast<std::uint32_t>(b0 & 0x1FU) << 6U) |
                     static_cast<std::uint32_t>(b1 & 0x3FU);
                consumed = 2;
            }
        } else if (b0 >= 0xE0U && b0 <= 0xEFU && i + 2 < input.size()) {
            const auto b1 = static_cast<unsigned char>(input[i + 1]);
            const auto b2 = static_cast<unsigned char>(input[i + 2]);
            if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U) {
                const std::uint32_t candidate =
                    (static_cast<std::uint32_t>(b0 & 0x0FU) << 12U) |
                    (static_cast<std::uint32_t>(b1 & 0x3FU) << 6U) |
                    static_cast<std::uint32_t>(b2 & 0x3FU);
                if (candidate >= 0x800U &&
                    !(candidate >= 0xD800U && candidate <= 0xDFFFU)) {
                    cp = candidate;
                    consumed = 3;
                }
            }
        } else if (b0 >= 0xF0U && b0 <= 0xF4U && i + 3 < input.size()) {
            const auto b1 = static_cast<unsigned char>(input[i + 1]);
            const auto b2 = static_cast<unsigned char>(input[i + 2]);
            const auto b3 = static_cast<unsigned char>(input[i + 3]);
            if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U &&
                (b3 & 0xC0U) == 0x80U) {
                const std::uint32_t candidate =
                    (static_cast<std::uint32_t>(b0 & 0x07U) << 18U) |
                    (static_cast<std::uint32_t>(b1 & 0x3FU) << 12U) |
                    (static_cast<std::uint32_t>(b2 & 0x3FU) << 6U) |
                    static_cast<std::uint32_t>(b3 & 0x3FU);
                if (candidate >= 0x10000U && candidate <= 0x10FFFFU) {
                    cp = candidate;
                    consumed = 4;
                }
            }
        }
        i += consumed;

        if (cp <= 0xFFFFU) {
            out.push_back(static_cast<char16_t>(cp));
        } else {
            const std::uint32_t offset = cp - 0x10000U;
            out.push_back(static_cast<char16_t>(0xD800U + (offset >> 10U)));
            out.push_back(static_cast<char16_t>(0xDC00U + (offset & 0x3FFU)));
        }
    }
    return out;
}

jstring utf8_to_java(JNIEnv* env, const std::string& text) {
    const std::u16string units = utf8_to_utf16(text);
    const jchar* data = units.empty() ? nullptr
                                      : reinterpret_cast<const jchar*>(units.data());
    return env->NewString(data, static_cast<jsize>(units.size()));
}

void throw_java(JNIEnv* env, const char* class_name, const char* message) {
    if (env == nullptr || env->ExceptionCheck()) {
        return;
    }
    jclass cls = env->FindClass(class_name);
    if (cls == nullptr) {
        return;
    }
    env->ThrowNew(cls, message);
    env->DeleteLocalRef(cls);
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_gomoku_NativeBridge_nativeHandleJson(
    JNIEnv* env, jobject /* thiz */, jstring request) {
    if (env == nullptr) {
        return nullptr;
    }
    try {
        const std::string input = utf16_to_utf8(env, request);
        if (env->ExceptionCheck()) {
            return nullptr;
        }
        const std::string output = gomoku::handle_json(input);
        return utf8_to_java(env, output);
    } catch (const std::bad_alloc&) {
        throw_java(env, "java/lang/OutOfMemoryError",
                   "gomoku::handle_json: out of memory");
    } catch (const std::exception& error) {
        throw_java(env, "java/lang/RuntimeException", error.what());
    } catch (...) {
        throw_java(env, "java/lang/RuntimeException",
                   "gomoku::handle_json: unknown exception");
    }
    return nullptr;
}
