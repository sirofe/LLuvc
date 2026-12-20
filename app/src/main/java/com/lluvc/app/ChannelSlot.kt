package com.lluvc.app

import android.hardware.usb.UsbDevice

/** 从 UVC 描述符解析出来的一路可用格式（按分辨率分组，含帧率列表）。 */
data class StreamFormat(
    val index: Int,
    val width: Int,
    val height: Int,
    val fps: Int,
    val fourcc: String,
) {
    /** 原生就是 JPEG，可直接进 MJPEG 推流，不需要转码。 */
    val isMjpeg: Boolean get() = fourcc == "MJPG"

    val label: String
        get() = "${width}x${height} · ${if (fps > 0) "$fps fps" else "自动"} · $fourcc"
}

/** 三路通道的运行时状态。 */
class ChannelSlot(val index: Int) {

    /**
     * 通道是否已添加（在界面里出现过）。
     * 与 device 无关：先添加通道、后插摄像头，地址也要能显示。
     */
    var enabled: Boolean = false

    /** 当前分配的相机。 */
    var device: UsbDevice? = null

    /** 同一型号靠 USB 地址尾号区分，用于界面显示。 */
    var deviceTag: String = ""

    /** 解析后的分辨率分组（含帧率列表）。 */
    var modes: List<StreamMode> = emptyList()

    /** 当前选中的分辨率。 */
    var selectedMode: StreamMode? = null

    /** 当前选中的帧率。 */
    var selectedFps: Int = 0

    var status: String = ""

    var activeFormat: String = ""

    var running: Boolean = false

    // ---- USB 会话（三路各自独立句柄）----

    var connection: android.hardware.usb.UsbDeviceConnection? = null

    var usbInterface: android.hardware.usb.UsbInterface? = null

    var permissionRequested: Boolean = false

    val displayNumber: Int get() = index + 1

    fun clearSession() {
        try {
            connection?.releaseInterface(usbInterface)
        } catch (_: Throwable) {
        }
        try {
            connection?.close()
        } catch (_: Throwable) {
        }
        connection = null
        usbInterface = null
    }

    fun clearAssignment() {
        clearSession()
        device = null
        deviceTag = ""
        modes = emptyList()
        selectedMode = null
        selectedFps = 0
        activeFormat = ""
        running = false
        status = ""
    }
}
