package com.lluvc.app

import android.content.Context
import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager

/**
 * UVC 设备识别。
 *
 * 判断依据与 libuvc 一致：存在一个 VideoControl 接口
 * （bInterfaceClass = 0x0E / bInterfaceSubClass = 0x01），
 * 并且存在 VideoStreaming 接口（subclass = 0x02）。
 */
object UvcDeviceFinder {

    fun usbManager(context: Context): UsbManager =
        context.getSystemService(Context.USB_SERVICE) as UsbManager

    fun isUvcDevice(device: UsbDevice): Boolean {
        // PICO 系列（Neo / 3 / 4）经常把 UsbDevice 暴露成 interfaceCount == 0，
        // Java 侧拿不到接口列表，但 native 仍能从 fd 读出完整配置描述符。
        // 这种设备必须放行，否则接入后直接看不到设备。
        if (device.interfaceCount == 0) return true

        // 设备级 class：一些模组把 class 报在设备上而不是接口上
        if (device.deviceClass == UsbConstants.USB_CLASS_VIDEO) return true
        if (device.deviceClass == USB_CLASS_MISC &&
            device.deviceSubclass == USB_MISC_SUBCLASS_IAD &&
            device.deviceProtocol == USB_MISC_PROTOCOL_UVC
        ) return true

        var hasControl = false
        var hasStreaming = false

        for (i in 0 until device.interfaceCount) {
            val intf = device.getInterface(i) ?: continue
            if (intf.interfaceClass == UsbConstants.USB_CLASS_VIDEO) {
                when (intf.interfaceSubclass) {
                    UVC_SUBCLASS_VIDEO_CONTROL -> hasControl = true
                    UVC_SUBCLASS_VIDEO_STREAMING -> hasStreaming = true
                }
            }
            // UVC 的 IAD 组合接口（class 239 / subclass 2 / protocol 1）
            if (intf.interfaceClass == USB_CLASS_MISC &&
                intf.interfaceSubclass == USB_MISC_SUBCLASS_IAD &&
                intf.interfaceProtocol == USB_MISC_PROTOCOL_UVC
            ) return true
        }

        // 只要看到任一视频接口就认（有些设备不同时暴露 control + streaming）
        return hasControl || hasStreaming
    }

    /** 列出所有 UVC 设备。 */
    fun findUvcDevices(context: Context): List<UsbDevice> {
        val manager = usbManager(context)
        return manager.deviceList.values.filter { isUvcDevice(it) }
    }

    /** 所有 USB 设备数量（用于「有 USB 但没有 UVC」的提示）。 */
    fun usbDeviceCount(context: Context): Int = usbManager(context).deviceList.size

    /**
     * 取第一组 VideoStreaming 接口。
     * UVC 的三路相机各自是独立设备，所以每个设备只有一个 streaming 接口组。
     */
    fun streamingInterface(device: UsbDevice): android.hardware.usb.UsbInterface? {
        for (i in 0 until device.interfaceCount) {
            val intf = device.getInterface(i) ?: continue
            if (intf.interfaceClass == UsbConstants.USB_CLASS_VIDEO &&
                intf.interfaceSubclass == UVC_SUBCLASS_VIDEO_STREAMING
            ) {
                return intf
            }
        }
        return null
    }

    fun controlInterface(device: UsbDevice): android.hardware.usb.UsbInterface? {
        for (i in 0 until device.interfaceCount) {
            val intf = device.getInterface(i) ?: continue
            if (intf.interfaceClass == UsbConstants.USB_CLASS_VIDEO &&
                intf.interfaceSubclass == UVC_SUBCLASS_VIDEO_CONTROL
            ) {
                return intf
            }
        }
        return null
    }

    /** 认领设备上所有 video class 接口（按 id 去重）。 */
    fun claimVideoInterfaces(
        connection: android.hardware.usb.UsbDeviceConnection,
        device: UsbDevice,
    ) {
        val claimed = mutableSetOf<Int>()
        for (i in 0 until device.interfaceCount) {
            val intf = device.getInterface(i) ?: continue
            if (intf.interfaceClass != UsbConstants.USB_CLASS_VIDEO) continue
            if (!claimed.add(intf.id)) continue
            try {
                connection.claimInterface(intf, true)
            } catch (_: Throwable) {
            }
        }
    }

    /** 同型号相机靠地址尾号区分。 */
    fun deviceTag(device: UsbDevice): String {
        val name = device.deviceName ?: return "?"
        val tail = name.substringAfterLast('/')
        return tail.takeLast(4)
    }

    fun displayName(device: UsbDevice): String {
        val product = device.productName?.takeIf { it.isNotBlank() } ?: "UVC 摄像头"
        return "$product (${device.vendorId.toString(16)}:${device.productId.toString(16)})"
    }

    const val UVC_SUBCLASS_VIDEO_CONTROL = 1
    const val UVC_SUBCLASS_VIDEO_STREAMING = 2
    const val USB_CLASS_MISC = 239
    const val USB_MISC_SUBCLASS_IAD = 2
    const val USB_MISC_PROTOCOL_UVC = 1
}
