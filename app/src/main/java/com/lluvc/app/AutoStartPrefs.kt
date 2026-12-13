package com.lluvc.app

import android.content.Context

/**
 * 「打开应用后自动开始传画面」开关 —— 对应上游 AutoStartPrefs。
 * 默认关闭。
 */
object AutoStartPrefs {

    private const val PREFS = "auto_start"
    private const val KEY_ENABLED = "enabled"
    private const val DEFAULT_ENABLED = false

    fun isEnabled(context: Context): Boolean =
        context.applicationContext
            .getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getBoolean(KEY_ENABLED, DEFAULT_ENABLED)

    fun setEnabled(context: Context, enabled: Boolean) {
        context.applicationContext
            .getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .edit()
            .putBoolean(KEY_ENABLED, enabled)
            .apply()
    }
}
