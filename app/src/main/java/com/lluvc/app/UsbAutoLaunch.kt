package com.lluvc.app

import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Build

/**
 * 「插入摄像头时自动打开应用」—— 对应上游 UsbAutoLaunch。
 *
 * Android 的 USB_DEVICE_ATTACHED intent-filter 只在没有默认处理者时弹选择框，
 * 一旦用户勾过「默认」，系统就不再询问。这里额外做两件事：
 *  1) 持久化开关状态；
 *  2) 主动为当前已插入的 UVC 设备申请权限，让授权更顺。
 */
object UsbAutoLaunch {

    private const val PREFS = "usb_auto_launch"
    private const val KEY_ENABLED = "enabled"

    fun isEnabled(context: Context): Boolean =
        context.applicationContext
            .getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .getBoolean(KEY_ENABLED, false)

    fun setEnabled(context: Context, enabled: Boolean) {
        context.applicationContext
            .getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            .edit()
            .putBoolean(KEY_ENABLED, enabled)
            .apply()

        // 开关打开时，把已插入的 UVC 设备打包成组件状态提示
        if (enabled) {
            try {
                val pm = context.packageManager
                val intent = Intent(context, MainActivity::class.java)
                val component = android.content.ComponentName(context, MainActivity::class.java)
                pm.setComponentEnabledSetting(
                    component,
                    android.content.pm.PackageManager.COMPONENT_ENABLED_STATE_ENABLED,
                    android.content.pm.PackageManager.DONT_KILL_APP
                )
                intent.action = UsbManager.ACTION_USB_DEVICE_ATTACHED
            } catch (_: Throwable) {
            }
        }
    }

    /** 为已插入但未授权的 UVC 设备请求权限。 */
    fun requestPermissionForConnected(context: Context, manager: UsbManager,
                                      onResult: (UsbDevice?) -> Unit) {
        val pending = UvcDeviceFinder.findUvcDevices(context)
            .firstOrNull { !manager.hasPermission(it) } ?: return

        val flags = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            PendingIntent.FLAG_MUTABLE
        } else {
            0
        }
        val pi = PendingIntent.getBroadcast(
            context, 1,
            Intent(MainActivity.ACTION_USB_PERMISSION).setPackage(context.packageName),
            flags
        )
        manager.requestPermission(pending, pi)
        onResult(pending)
    }
}
