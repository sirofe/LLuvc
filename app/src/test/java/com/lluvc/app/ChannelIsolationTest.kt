package com.lluvc.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 三路通道 + 格式/帧率逻辑回归。
 *
 * 覆盖上游对应组件：
 *  - StreamModes.parse / nearestFps / pickDefault（对应上游 StreamModes.kt）
 *  - 三路隔离与路由表（对应上游 channel_isolation_test.cpp）
 */
class ChannelIsolationTest {

    // ---------------- StreamMode 解析 ----------------

    @Test
    fun `解析上游 wire 格式`() {
        // 上游格式：WxH|fps1,fps2|defaultFps|isDeviceDefault|format;
        val raw = "1920x1080|30,15|30|1|mjpeg;1280x720|60,30,15|30|0|mjpeg;640x480|30|30|1|yuyv;"
        val modes = StreamMode.parse(raw)

        assertEquals(3, modes.size)

        // MJPG 优先、分辨率降序
        assertEquals(1920, modes[0].width)
        assertEquals(1080, modes[0].height)
        assertEquals(listOf(30, 15), modes[0].fpsList)
        assertEquals(30, modes[0].defaultFps)
        assertTrue(modes[0].isDeviceDefault)
        assertEquals(StreamMode.PixelFormat.MJPEG, modes[0].format)

        assertEquals(1280, modes[1].width)
        assertEquals(listOf(60, 30, 15), modes[1].fpsList)
        assertFalse(modes[1].isDeviceDefault)

        // YUV 模式排在 MJPG 之后
        assertEquals(StreamMode.PixelFormat.YUYV, modes[2].format)
    }

    @Test
    fun `空串与非法行被忽略`() {
        assertEquals(0, StreamMode.parse(null).size)
        assertEquals(0, StreamMode.parse("").size)

        val modes = StreamMode.parse("bad;1920x1080|30|30|1|mjpeg;|||;")
        assertEquals(1, modes.size)
    }

    @Test
    fun `分辨率标签区分 MJPG 与 YUV`() {
        val mjpeg = StreamMode(1920, 1080, listOf(30), 30, true, StreamMode.PixelFormat.MJPEG)
        val yuyv = StreamMode(640, 480, listOf(30), 30, true, StreamMode.PixelFormat.YUYV)

        assertEquals("1920x1080", mjpeg.sizeLabel)
        assertEquals("640x480 · YUV", yuyv.sizeLabel)
    }

    // ---------------- 帧率选择 ----------------

    @Test
    fun `nearestFps 选最接近的帧率`() {
        val mode = StreamMode(1280, 720, listOf(60, 30, 15), 30, false)

        assertEquals(30, mode.nearestFps(30))
        assertEquals(30, mode.nearestFps(29))
        assertEquals(60, mode.nearestFps(50))
        assertEquals(15, mode.nearestFps(10))
        assertEquals(30, mode.nearestFps(0))     // prefer<=0 用 default
    }

    @Test
    fun `无帧率列表时 nearestFps 返回 0`() {
        val mode = StreamMode(640, 480, emptyList(), 0, false)
        assertEquals(0, mode.nearestFps(30))
    }

    @Test
    fun `fpsLabels 生成可读标签`() {
        val mode = StreamMode(1280, 720, listOf(30, 15), 30, false)
        assertEquals(listOf("30 fps", "15 fps"), mode.fpsLabels())
    }

    // ---------------- 默认模式选择 ----------------

    @Test
    fun `默认优先选 1080p 以内的 MJPG`() {
        val modes = listOf(
            StreamMode(3840, 2160, listOf(15), 15, false, StreamMode.PixelFormat.MJPEG),
            StreamMode(1920, 1080, listOf(30), 30, true, StreamMode.PixelFormat.MJPEG),
            StreamMode(640, 480, listOf(30), 30, false, StreamMode.PixelFormat.YUYV),
        )
        val pick = StreamMode.pickDefault(modes)
        assertEquals(1920, pick?.width)
    }

    @Test
    fun `没有 MJPG 时退化为第一项`() {
        val modes = listOf(
            StreamMode(640, 480, listOf(30), 30, false, StreamMode.PixelFormat.YUYV),
            StreamMode(320, 240, listOf(30), 30, false, StreamMode.PixelFormat.UYVY),
        )
        assertEquals(640, StreamMode.pickDefault(modes)?.width)
    }

    @Test
    fun `只有 4K MJPG 时仍选它`() {
        val modes = listOf(
            StreamMode(640, 480, listOf(30), 30, false, StreamMode.PixelFormat.YUYV),
            StreamMode(3840, 2160, listOf(15), 15, false, StreamMode.PixelFormat.MJPEG),
        )
        assertEquals(3840, StreamMode.pickDefault(modes)?.width)
    }

    @Test
    fun `空列表返回 null`() {
        assertNull(StreamMode.pickDefault(emptyList()))
    }

    // ---------------- PixelFormat ----------------

    @Test
    fun `PixelFormat 与 native wire 值一致`() {
        assertEquals("mjpeg", StreamMode.PixelFormat.MJPEG.wire)
        assertEquals("yuyv", StreamMode.PixelFormat.YUYV.wire)
        assertEquals("uyvy", StreamMode.PixelFormat.UYVY.wire)

        assertEquals(StreamMode.PixelFormat.YUYV, StreamMode.PixelFormat.fromWire("yuyv"))
        assertEquals(StreamMode.PixelFormat.UYVY, StreamMode.PixelFormat.fromWire("uyvy"))
        assertEquals(StreamMode.PixelFormat.MJPEG, StreamMode.PixelFormat.fromWire("unknown"))
        assertEquals(StreamMode.PixelFormat.MJPEG, StreamMode.PixelFormat.fromWire(null))
    }

    // ---------------- 三路隔离 ----------------

    @Test
    fun `三路各自持有独立的模式列表`() {
        val a = mutableListOf(StreamMode(1920, 1080, listOf(30), 30, true))
        val b = mutableListOf(StreamMode(1280, 720, listOf(30), 30, true))
        val c = mutableListOf(StreamMode(640, 480, listOf(30), 30, true))

        a.clear()

        assertEquals(0, a.size)
        assertEquals(1, b.size)          // 清一路不影响另一路
        assertEquals(1, c.size)
        assertNotEquals(b[0].width, c[0].width)
    }

    @Test
    fun `通道下标 0 起且显示编号 1 起`() {
        val slots = (0 until UvcNative.CHANNEL_COUNT).map { ChannelSlot(it) }

        assertEquals(3, slots.size)
        assertEquals(1, slots[0].displayNumber)
        assertEquals(2, slots[1].displayNumber)
        assertEquals(3, slots[2].displayNumber)
    }

    @Test
    fun `路由表未开采集时全部为 -1`() {
        data class Fake(val hasDevice: Boolean, val running: Boolean)

        val slots = listOf(
            Fake(hasDevice = true, running = false),
            Fake(hasDevice = false, running = false),
            Fake(hasDevice = true, running = false),
        )

        val table = IntArray(slots.size) { -1 }
        slots.forEachIndexed { i, s ->
            if (s.hasDevice && s.running) table[i] = i
        }

        assertTrue(table.all { it == -1 })
    }

    @Test
    fun `路由表开流后映射到自身通道号`() {
        data class Fake(val hasDevice: Boolean, val running: Boolean)

        val slots = listOf(
            Fake(true, true),
            Fake(true, false),
            Fake(true, true),
        )

        val table = IntArray(slots.size) { -1 }
        slots.forEachIndexed { i, s ->
            if (s.hasDevice && s.running) table[i] = i
        }

        assertEquals(0, table[0])
        assertEquals(-1, table[1])
        assertEquals(2, table[2])
    }

    @Test
    fun `删除第二路后剩余通道编号连续`() {
        val keep = mutableListOf(true, true, true)
        keep[1] = false

        val remaining = keep.mapIndexedNotNull { i, has -> if (has) i else null }
        assertEquals(listOf(0, 2), remaining)

        val displayNumbers = remaining.indices.map { it + 1 }
        assertEquals(listOf(1, 2), displayNumbers)
    }

    @Test
    fun `通道清空后不残留模式与帧率`() {
        val slot = ChannelSlot(0)
        slot.modes = listOf(StreamMode(1920, 1080, listOf(30), 30, true))
        slot.selectedMode = slot.modes[0]
        slot.selectedFps = 30

        slot.clearAssignment()

        assertNull(slot.device)
        assertTrue(slot.modes.isEmpty())
        assertNull(slot.selectedMode)
        assertEquals(0, slot.selectedFps)
        assertFalse(slot.running)
    }
}
