package com.lluvc.app

import android.content.Context
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.util.Log

/**
 * 三路通道编排 —— 对应上游 uvc_engine 的多通道 + http_mjpeg_server::set_channel_order。
 *
 * 语义（与上游/Windows 版一致）：
 *  - 最多三路；每路独立 USB 句柄、独立缓冲、独立订阅计数。
 *  - 切换配置通道只影响界面与预览，不打断其它正在运行的通道。
 *  - 删除第二路后，原第三路继续采集，地址变为 /stream/2.mjpg。
 *  - 同一设备不能同时分配给两路；断开设备保留通道分配。
 */
class ChannelManager(private val context: Context) {

    companion object {
        private const val TAG = "ChannelManager"
        const val MAX_CHANNELS = UvcNative.CHANNEL_COUNT
    }

    private val manager: UsbManager =
        context.getSystemService(Context.USB_SERVICE) as UsbManager

    private val slots = mutableListOf<ChannelSlot>().apply {
        for (i in 0 until MAX_CHANNELS) add(ChannelSlot(i))
    }

    /** 通道分配变化时触发，供 UI 与 HTTP 路由刷新。 */
    var onChanged: (() -> Unit)? = null

    val channelCount: Int get() = slots.count { it.device != null }

    fun slot(index: Int): ChannelSlot = slots[index]

    fun activeSlots(): List<ChannelSlot> = slots.filter { it.device != null }

    /** 已启用通道对应的原生通道号（0 起）。 */
    fun activeChannelIndices(): List<Int> = activeSlots().map { it.index }

    /**
     * 已添加的通道号（0 起），与是否分配了摄像头无关。
     *
     * 对齐上游 visibleChannels：默认就有通道 0。
     * 地址列表用它生成 —— 先添加通道、后插摄像头，地址也能显示。
     */
    fun enabledChannelIndices(): List<Int> {
        val list = slots.filter { it.enabled }.map { it.index }.toMutableList()
        if (list.isEmpty()) {
            // 兜底：界面至少有一路，地址列表不该是空的
            list.add(0)
        }
        return list
    }

    /** 把通道标记为已添加。 */
    fun enableChannel(index: Int) {
        if (index in slots.indices) slots[index].enabled = true
    }

    /** 通道是否已添加。 */
    fun isChannelEnabled(index: Int): Boolean =
        index in slots.indices && (slots[index].enabled || index == 0)

    /** 某设备是否已被别的通道占用。 */
    fun isDeviceInUse(device: UsbDevice, exceptChannel: Int): Boolean =
        slots.any { it.index != exceptChannel && it.device?.deviceName == device.deviceName }

    /**
     * 分配设备到通道，并打开 USB 连接、解析格式。
     * 返回 null 表示成功，否则返回错误文本。
     */
    fun assignDevice(channel: Int, device: UsbDevice?): String? {
        val slot = slots[channel]

        if (device == null) {
            stopChannel(channel)
            slot.clearAssignment()
            notifyChanged()
            return null
        }

        if (isDeviceInUse(device, channel)) {
            return context.getString(R.string.status_channel_in_use)
        }

        // 换设备前先把这一路收掉
        stopChannel(channel)
        slot.clearSession()

        val connection = manager.openDevice(device)
            ?: return context.getString(R.string.status_open_failed, "USB 连接被拒绝")

        // PICO 系列常给出 interfaceCount == 0 的 UsbDevice，Java 侧拿不到接口列表，
        // 但 native 可以从 fd 读配置描述符、自己找出 streaming 接口。
        // 因此这里「拿不到接口」不算失败，只把能拿到的都认领上。
        val streaming = UvcDeviceFinder.streamingInterface(device)
        if (streaming != null) {
            // 认领 streaming 接口（alt 0）；具体 alt 由 native 在开流时切换
            if (!connection.claimInterface(streaming, true)) {
                connection.close()
                return context.getString(R.string.status_open_failed, "无法认领接口")
            }
        } else {
            // 没有接口信息时就认领所有 video class 接口（和原版做法一致）
            UvcDeviceFinder.claimVideoInterfaces(connection, device)
            Log.i(TAG, "ch=$channel 设备未暴露接口列表（interfaceCount=${device.interfaceCount}），交给 native 解析描述符")
        }

        slot.device = device
        slot.deviceTag = UvcDeviceFinder.deviceTag(device)
        slot.connection = connection
        slot.usbInterface = streaming
        slot.running = false

        val fd = connection.fileDescriptor
        val rc = UvcNative.nativeOpenDevice(
            channel, fd, device.deviceId, device.deviceId
        )
        if (rc != 0) {
            val err = UvcNative.nativeLastError(channel)
            Log.w(TAG, "nativeOpenDevice ch=$channel rc=$rc err=$err")
            slot.clearSession()
            slot.device = null
            notifyChanged()
            return if (err.isNullOrBlank())
                context.getString(R.string.status_open_failed, "rc=$rc")
            else err
        }

        slot.modes = StreamMode.parse(UvcNative.nativeEnumerateFormats(channel))
        Log.i(TAG, "ch=$channel 解析到 ${slot.modes.size} 个分辨率分组")
        slot.selectedMode = StreamMode.pickDefault(slot.modes)
        slot.selectedFps = slot.selectedMode?.nearestFps(30) ?: 0
        slot.status = if (slot.modes.isEmpty())
            context.getString(R.string.status_no_stream_format)
        else
            context.getString(R.string.status_resolutions_ready, slot.modes.size)

        notifyChanged()
        return null
    }

    /** 选择分辨率（会同时把帧率重置为该模式下的合理值）。 */
    fun selectMode(channel: Int, mode: StreamMode?) {
        val slot = slots[channel]
        slot.selectedMode = mode
        slot.selectedFps = mode?.nearestFps(slot.selectedFps.takeIf { it > 0 } ?: 30) ?: 0
        notifyChanged()
    }

    /** 单独切换帧率。 */
    fun selectFps(channel: Int, fps: Int) {
        slots[channel].selectedFps = fps
        notifyChanged()
    }

    /** 开流。返回 null 表示成功。 */
    fun startChannel(channel: Int): String? {
        val slot = slots[channel]
        val device = slot.device ?: return context.getString(R.string.status_select_device)
        if (slot.running) return null

        if (slot.connection == null) {
            val err = assignDevice(channel, device)
            if (err != null) return err
        }

        val mode = slot.selectedMode
        if (mode == null) return context.getString(R.string.status_no_stream_format)

        // 按「分辨率 + 帧率 + 像素格式」开流（对应上游 startStream）
        val fps = if (slot.selectedFps > 0) slot.selectedFps else mode.defaultFps
        val rc = UvcNative.nativeStartChannelByMode(
            channel, mode.width, mode.height, fps, mode.format.wire
        )
        if (rc != 0) {
            val err = UvcNative.nativeLastError(channel)
            return if (err.isNullOrBlank())
                context.getString(R.string.status_open_failed, "rc=$rc")
            else err
        }

        slot.running = true
        slot.activeFormat = UvcNative.nativeActiveFormatText(channel)
        val isYuv = mode.format != StreamMode.PixelFormat.MJPEG
        slot.status = if (isYuv)
            context.getString(
                R.string.status_streaming_yuv,
                mode.width, mode.height, fps
            )
        else
            context.getString(
                R.string.status_streaming,
                mode.width, mode.height, fps
            )
        notifyChanged()
        return null
    }

    fun stopChannel(channel: Int) {
        val slot = slots[channel]
        if (UvcNative.isLibLoaded) {
            UvcNative.nativeStopChannel(channel)
        }
        slot.running = false
        slot.activeFormat = ""
        if (slot.device != null) {
            slot.status = context.getString(R.string.status_idle)
        }
        notifyChanged()
    }

    /** 通知栏「停止」：停掉全部通道。 */
    fun stopAll() {
        if (UvcNative.isLibLoaded) UvcNative.nativeStopAll()
        slots.forEach {
            it.running = false
            it.activeFormat = ""
            if (it.device != null) it.status = context.getString(R.string.status_idle)
        }
        notifyChanged()
    }

    /** 设备被拔出：保留分配，只标记状态。 */
    fun onDeviceDetached(deviceName: String) {
        slots.filter { it.device?.deviceName == deviceName }.forEach {
            it.clearSession()
            it.running = false
            it.activeFormat = ""
            it.status = context.getString(R.string.status_no_device)
        }
        notifyChanged()
    }

    /**
     * 生成给 native 的路由表：位置 i 对应通道号 i，不可用时为 -1。
     * 与上游 set_channel_order 语义一致。
     */
    fun routeTable(): IntArray {
        val table = IntArray(MAX_CHANNELS) { -1 }
        for (i in 0 until MAX_CHANNELS) {
            val slot = slots[i]
            if (slot.device != null && slot.running) table[i] = i
        }
        return table
    }

    fun applyRouteTable() {
        if (UvcNative.isLibLoaded) {
            UvcNative.nativeSetChannelOrder(routeTable())
        }
    }

    private fun notifyChanged() {
        applyRouteTable()
        onChanged?.invoke()
    }
}
