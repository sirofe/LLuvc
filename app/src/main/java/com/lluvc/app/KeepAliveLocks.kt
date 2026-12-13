package com.lluvc.app

import android.content.Context
import android.net.wifi.WifiManager
import android.os.PowerManager
import android.util.Log

/**
 * 采集期间的 CPU / Wi-Fi 锁 —— 对应上游 KeepAliveLocks。
 *
 * USB 等时采集对调度敏感：CPU 休眠会直接丢帧，
 * Wi-Fi 省电模式会让推流卡顿。这里在采集期间持有两把锁。
 */
class KeepAliveLocks(private val context: Context) {

    companion object {
        private const val TAG = "KeepAliveLocks"
    }

    private var wakeLock: PowerManager.WakeLock? = null
    private var wifiLock: WifiManager.WifiLock? = null

    fun acquire() {
        if (wakeLock == null) {
            try {
                val pm = context.getSystemService(Context.POWER_SERVICE) as PowerManager
                wakeLock = pm.newWakeLock(
                    PowerManager.PARTIAL_WAKE_LOCK,
                    "LLuvc::capture"
                ).apply {
                    setReferenceCounted(false)
                    acquire(12 * 60 * 60 * 1000L)   // 上限 12 小时，避免泄漏
                }
            } catch (t: Throwable) {
                Log.w(TAG, "获取 CPU 锁失败", t)
            }
        }

        if (wifiLock == null) {
            try {
                val wm = context.applicationContext
                    .getSystemService(Context.WIFI_SERVICE) as WifiManager
                wifiLock = wm.createWifiLock(
                    WifiManager.WIFI_MODE_FULL_HIGH_PERF,
                    "LLuvc::wifi"
                ).apply {
                    setReferenceCounted(false)
                    acquire()
                }
            } catch (t: Throwable) {
                Log.w(TAG, "获取 Wi-Fi 锁失败", t)
            }
        }
    }

    fun release() {
        try {
            wakeLock?.takeIf { it.isHeld }?.release()
        } catch (_: Throwable) {
        }
        wakeLock = null

        try {
            wifiLock?.takeIf { it.isHeld }?.release()
        } catch (_: Throwable) {
        }
        wifiLock = null
    }
}
