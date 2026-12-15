// Android JNI 适配：与 gomoku-service 共用同一个 gomoku::handle_json 接口。
// Kotlin 侧约定（android/.../NativeBridge.kt）：
//   object NativeBridge {
//       private external fun nativeHandleJson(request: String): String
//   }
#include "bridge.hpp"

#include <jni.h>
#include <string>

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_gomoku_NativeBridge_nativeHandleJson(JNIEnv* env, jobject, jstring request) {
    if (request == nullptr) {
        const std::string response = gomoku::handle_json("");
        return env->NewStringUTF(response.c_str());
    }
    const char* utf8 = env->GetStringUTFChars(request, nullptr);
    if (utf8 == nullptr) return nullptr;
    const std::string input(utf8);
    env->ReleaseStringUTFChars(request, utf8);
    const std::string response = gomoku::handle_json(input);
    return env->NewStringUTF(response.c_str());

}
