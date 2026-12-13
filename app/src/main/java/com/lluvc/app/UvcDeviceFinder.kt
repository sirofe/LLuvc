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
        }
        return hasControl && hasStreaming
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
}
