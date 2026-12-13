#include "capture_manager.h"
#include "frame_pipeline.h"
#include "http_server.h"
#include "jpeg_encoder.h"
#include "log.h"

#include <android/bitmap.h>
#include <jni.h>
#include <string>
#include <vector>

namespace {

std::string ToString(JNIEnv *env, jstring value) {
    if (value == nullptr) return {};
    const char *chars = env->GetStringUTFChars(value, nullptr);
    std::string result = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(value, chars);
    return result;
}

}   // namespace

// ============================================================
// 帧管线（与上游 frame_pipeline 一一对应）
// ============================================================

extern "C" JNIEXPORT void JNICALL
Java_com_lluvc_app_UvcNative_nativeSetPreviewEnabled(JNIEnv *, jclass,
                                                          jint channel, jboolean enabled) {
    pipeline::set_preview_enabled(channel, enabled == JNI_TRUE);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_lluvc_app_UvcNative_nativePreviewEnabled(JNIEnv *, jclass, jint channel) {
    return pipeline::preview_enabled(channel) ? JNI_TRUE : JNI_FALSE;
}

/**
 * 取一张预览 JPEG（take-and-clear）。返回 null 表示没有新帧。
 * Java 侧用 BitmapFactory 解码，native 不引入 libjpeg 依赖。
 */
extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_lluvc_app_UvcNative_nativeTakePreviewJpeg(JNIEnv *env, jclass, jint channel) {
    std::vector<uint8_t> jpeg;
    if (!pipeline::take_preview_frame(channel, jpeg) || jpeg.empty()) {
        return nullptr;
    }

    auto array = env->NewByteArray(static_cast<jsize>(jpeg.size()));
    if (array != nullptr) {
        env->SetByteArrayRegion(array, 0, static_cast<jsize>(jpeg.size()),
                                reinterpret_cast<const jbyte *>(jpeg.data()));
    }
    return array;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeSubscriberCount(JNIEnv *, jclass, jint channel) {
    return pipeline::subscriber_count(channel);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeFrameCount(JNIEnv *, jclass, jint channel) {
    return pipeline::frame_count(channel);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeExchangeFrameCount(JNIEnv *, jclass, jint channel) {
    return pipeline::exchange_frame_count(channel);
}

extern "C" JNIEXPORT void JNICALL
Java_com_lluvc_app_UvcNative_nativeClearChannel(JNIEnv *, jclass, jint channel) {
    pipeline::clear(channel);
}

// ============================================================
// 采集
// ============================================================

extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeOpenDevice(JNIEnv *, jclass,
                                                   jint channel, jint fd,
                                                   jint busNum, jint devAddr) {
    return capture::OpenDevice(channel, fd, busNum, devAddr);
}

extern "C" JNIEXPORT void JNICALL
Java_com_lluvc_app_UvcNative_nativeCloseDevice(JNIEnv *, jclass, jint channel) {
    capture::CloseDevice(channel);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_lluvc_app_UvcNative_nativeEnumerateFormats(JNIEnv *env, jclass, jint channel) {
    std::string out;
    capture::EnumerateFormats(channel, out);
    return env->NewStringUTF(out.c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeStartChannel(JNIEnv *, jclass,
                                                     jint channel, jint formatIndex) {
    return capture::StartChannel(channel, formatIndex);
}

/**
 * 按分辨率+帧率+像素格式开流。
 * format: "mjpeg" / "yuyv" / "uyvy"，与上游 startStream(w,h,fps,format) 对齐。
 */
extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeStartChannelByMode(JNIEnv *env, jclass,
                                                           jint channel, jint width, jint height,
                                                           jint fps, jstring format) {
    std::string fmt = "mjpeg";
    if (format != nullptr) {
        const char *chars = env->GetStringUTFChars(format, nullptr);
        if (chars) {
            fmt = chars;
            env->ReleaseStringUTFChars(format, chars);
        }
    }
    return capture::StartChannelByMode(channel, width, height, fps, fmt);
}

extern "C" JNIEXPORT void JNICALL
Java_com_lluvc_app_UvcNative_nativeStopChannel(JNIEnv *, jclass, jint channel) {
    capture::StopChannel(channel);
}

extern "C" JNIEXPORT void JNICALL
Java_com_lluvc_app_UvcNative_nativeStopAll(JNIEnv *, jclass) {
    capture::StopAll();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_lluvc_app_UvcNative_nativeIsChannelRunning(JNIEnv *, jclass, jint channel) {
    return capture::IsRunning(channel) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_lluvc_app_UvcNative_nativeActiveFormatText(JNIEnv *env, jclass, jint channel) {
    return env->NewStringUTF(capture::ActiveFormatText(channel).c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_lluvc_app_UvcNative_nativeLastError(JNIEnv *env, jclass, jint channel) {
    return env->NewStringUTF(capture::LastError(channel).c_str());
}

// ============================================================
// HTTP 服务
// ============================================================

extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeStartHttpServer(JNIEnv *, jclass, jint port) {
    return http_server::start(port);
}

extern "C" JNIEXPORT void JNICALL
Java_com_lluvc_app_UvcNative_nativeStopHttpServer(JNIEnv *, jclass) {
    http_server::stop();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_lluvc_app_UvcNative_nativeIsHttpServerRunning(JNIEnv *, jclass) {
    return http_server::is_running() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeGetHttpServerPort(JNIEnv *, jclass) {
    return http_server::port();
}

extern "C" JNIEXPORT jint JNICALL
Java_com_lluvc_app_UvcNative_nativeGetHttpClientCount(JNIEnv *, jclass) {
    return http_server::client_count();
}

extern "C" JNIEXPORT void JNICALL
Java_com_lluvc_app_UvcNative_nativeSetChannelOrder(JNIEnv *env, jclass, jintArray slots) {
    if (slots == nullptr) {
        http_server::set_channel_order(nullptr, 0);
        return;
    }

    jsize len = env->GetArrayLength(slots);
    std::vector<int> values(static_cast<size_t>(len));
    if (len > 0) {
        env->GetIntArrayRegion(slots, 0, len, values.data());
    }
    http_server::set_channel_order(values.data(), static_cast<int>(values.size()));
}

// ============================================================
// 自测入口：让 Java 单元测试能验证 JPEG 编码器产出合法图像
// ============================================================

/**
 * 生成一张渐变 YUY2 并编码成 JPEG，返回字节。
 * 用于在真机/模拟器上验证 jpeg_encoder 的正确性。
 */
extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_lluvc_app_UvcNative_nativeSelfTestEncodeJpeg(JNIEnv *env, jclass,
                                                           jint width, jint height) {
    if (width <= 0 || height <= 0 || width % 2 != 0) return nullptr;

    // 生成渐变 YUY2
    std::vector<uint8_t> yuy2(static_cast<size_t>(width) * height * 2);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; x += 2) {
            const uint8_t y0 = static_cast<uint8_t>(80 + (x * 120) / (width > 0 ? width : 1));
            const uint8_t y1 = static_cast<uint8_t>(80 + ((x + 1) * 120) / (width > 0 ? width : 1));
            const uint8_t u = static_cast<uint8_t>(128 + (y * 100) / (height > 0 ? height : 1) - 50);
            const uint8_t v = static_cast<uint8_t>(128 + (x * 60) / (width > 0 ? width : 1) - 30);

            const size_t idx = (static_cast<size_t>(y) * width + x) * 2;
            yuy2[idx + 0] = y0;
            yuy2[idx + 1] = u;
            yuy2[idx + 2] = y1;
            yuy2[idx + 3] = v;
        }
    }

    std::vector<uint8_t> jpeg;
    if (!jpegenc::EncodeYuy2(yuy2.data(), width, height, 82, jpeg) || jpeg.empty()) {
        return nullptr;
    }

    auto array = env->NewByteArray(static_cast<jsize>(jpeg.size()));
    if (array != nullptr) {
        env->SetByteArrayRegion(array, 0, static_cast<jsize>(jpeg.size()),
                                reinterpret_cast<const jbyte *>(jpeg.data()));
    }
    return array;
}
