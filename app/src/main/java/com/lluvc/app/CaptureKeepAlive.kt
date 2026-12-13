package com.lluvc.app

import android.content.Context

/**
 * 「锁屏 / 切到别的应用后继续传画面」的意图持久化 —— 对应上游 CaptureKeepAlive。
 * 进程被杀后，前台服务的 STICKY 重启可以据此恢复采集。
 */
object CaptureKeepAlive {

    private const val PREFS = "capture_keep_alive"
    private const val KEY_WANT = "want_streaming"

    fun wantStreaming(context: Context): Boolean =
        context.applicationContext
            .getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getBoolean(KEY_WANT, false)

    fun setWantStreaming(context: Context, want: Boolean) {
        context.applicationContext
            .getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .edit()
            .putBoolean(KEY_WANT, want)
            .apply()
    }
}
