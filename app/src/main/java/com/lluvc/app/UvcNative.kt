package com.lluvc.app

/**
 * native 层入口。
 *
 * 通道号一律 0 起（与 C++ 侧 kChannelCount = 3 对齐），
 * 界面上显示时 +1。
 */
object UvcNative {

    const val CHANNEL_COUNT = 3

    /** 原生库是否加载成功。为 false 时所有调用都要跳过。 */
    val isLibLoaded: Boolean = try {
        System.loadLibrary("native-lib")
        true
    } catch (t: Throwable) {
        android.util.Log.e("UvcNative", "原生库加载失败", t)
        false
    }

    // ---- 采集 ----
    external fun nativeOpenDevice(channel: Int, fd: Int, busNum: Int, devAddr: Int): Int
    external fun nativeCloseDevice(channel: Int)
    external fun nativeEnumerateFormats(channel: Int): String
    external fun nativeStartChannel(channel: Int, formatIndex: Int): Int

    /** 按分辨率+帧率+像素格式开流（format: "mjpeg"/"yuyv"/"uyvy"）。 */
    external fun nativeStartChannelByMode(
        channel: Int, width: Int, height: Int, fps: Int, format: String
    ): Int
    external fun nativeStopChannel(channel: Int)
    external fun nativeStopAll()
    external fun nativeIsChannelRunning(channel: Int): Boolean
    external fun nativeActiveFormatText(channel: Int): String
    external fun nativeLastError(channel: Int): String

    // ---- 帧管线 ----
    external fun nativeSetPreviewEnabled(channel: Int, enabled: Boolean)
    external fun nativePreviewEnabled(channel: Int): Boolean
    external fun nativeSubscriberCount(channel: Int): Int
    external fun nativeFrameCount(channel: Int): Int
    external fun nativeExchangeFrameCount(channel: Int): Int
    external fun nativeClearChannel(channel: Int)

    // ---- HTTP ----
    external fun nativeStartHttpServer(port: Int): Int
    external fun nativeStopHttpServer()
    external fun nativeIsHttpServerRunning(): Boolean
    external fun nativeGetHttpServerPort(): Int
    external fun nativeGetHttpClientCount(): Int
    external fun nativeSetChannelOrder(slots: IntArray)

    /**
     * 取一张预览 JPEG。原生侧按 take-and-clear 语义交出最新帧，
     * 返回 null 表示这段时间没有新帧。
     */
    external fun nativeTakePreviewJpeg(channel: Int): ByteArray?

    /**
     * 自测入口：生成一张渐变图并编码为 JPEG，用于在真机上验证
     * jpeg_encoder 的正确性（本机没有设备时无法运行）。
     */
    external fun nativeSelfTestEncodeJpeg(width: Int, height: Int): ByteArray?
}
