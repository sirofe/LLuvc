package com.lluvc.app

import android.content.Context

/**
 * HTTP MJPEG 服务生命周期 —— 对应上游 HttpStreamController。
 * 默认在 [ensureStarted] 时按持久化端口自动开启。
 */
class HttpStreamController(context: Context) {

    companion object {
        const val DEFAULT_PORT = 8080
        const val STREAM_PATH = "/stream.mjpg"
        private const val PREFS = "http_stream"
        private const val KEY_PORT = "port"
    }

    private val prefs = context.applicationContext
        .getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    var port: Int
        get() = prefs.getInt(KEY_PORT, DEFAULT_PORT).coerceIn(1, 65535)
        private set(value) = prefs.edit().putInt(KEY_PORT, value.coerceIn(1, 65535)).apply()

    val isRunning: Boolean
        get() = UvcNative.isLibLoaded && UvcNative.nativeIsHttpServerRunning()

    val clientCount: Int
        get() = if (UvcNative.isLibLoaded) UvcNative.nativeGetHttpClientCount() else 0

    fun ensureStarted(portOverride: Int? = null): Boolean {
        if (!UvcNative.isLibLoaded) return false
        val p = (portOverride ?: port).coerceIn(1, 65535)
        port = p
        val res = UvcNative.nativeStartHttpServer(p)
        return res == 0 && UvcNative.nativeIsHttpServerRunning()
    }

    fun applyPort(newPort: Int): Boolean {
        val p = newPort.coerceIn(1, 65535)
        if (isRunning && UvcNative.nativeGetHttpServerPort() == p) {
            port = p
            return true
        }
        stop()
        return ensureStarted(p)
    }

    fun stop() {
        if (!UvcNative.isLibLoaded) return
        UvcNative.nativeStopHttpServer()
    }

    /** 只返回流的地址，按访问层级排序。 */
    fun accessEndpoints(channels: List<Int>): List<NetworkAddresses.Endpoint> {
        val p = if (isRunning) UvcNative.nativeGetHttpServerPort() else port
        if (p !in 1..65535) return emptyList()
        return NetworkAddresses.enumerate(p, channels)
    }
}
