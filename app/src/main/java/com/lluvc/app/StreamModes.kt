package com.lluvc.app

/**
 * 一个可推流的分辨率，以及它支持的帧率列表。
 *
 * native 侧 wire 格式（与上游 StreamModes 一致）：
 *   `WxH|fps1,fps2|defaultFps|isDeviceDefault|format;...`
 *   format = mjpeg | yuyv | uyvy
 */
data class StreamMode(
    val width: Int,
    val height: Int,
    val fpsList: List<Int>,
    val defaultFps: Int,
    val isDeviceDefault: Boolean,
    val format: PixelFormat = PixelFormat.MJPEG,
) {
    /** 分辨率标签；未压缩模式额外标注「YUV」。 */
    val sizeLabel: String
        get() {
            val suffix = if (format == PixelFormat.MJPEG) "" else " · YUV"
            return "${width}x${height}$suffix"
        }

    fun fpsLabels(): List<String> = fpsList.map { "$it fps" }

    /** 选最接近目标帧率的可用值。 */
    fun nearestFps(prefer: Int): Int {
        if (fpsList.isEmpty()) return 0
        if (prefer <= 0) return defaultFps
        return fpsList.minByOrNull { kotlin.math.abs(it - prefer) } ?: defaultFps
    }

    enum class PixelFormat(val wire: String) {
        MJPEG("mjpeg"),
        YUYV("yuyv"),
        UYVY("uyvy");

        companion object {
            fun fromWire(raw: String?): PixelFormat = when (raw?.trim()?.lowercase()) {
                "yuyv" -> YUYV
                "uyvy" -> UYVY
                else -> MJPEG
            }
        }
    }

    companion object {
        /** 解析 native 返回的整串。 */
        fun parse(raw: String?): List<StreamMode> {
            if (raw.isNullOrBlank()) return emptyList()

            return raw.split(';')
                .mapNotNull { parseOne(it) }
                .sortedWith(
                    compareByDescending<StreamMode> { it.format == PixelFormat.MJPEG }
                        .thenByDescending { it.width * it.height }
                )
        }

        private fun parseOne(line: String): StreamMode? {
            val parts = line.split('|')
            if (parts.size < 5) return null

            val size = parts[0].split('x')
            if (size.size != 2) return null
            val w = size[0].toIntOrNull() ?: return null
            val h = size[1].toIntOrNull() ?: return null
            if (w <= 0 || h <= 0) return null

            val fpsList = parts[1].split(',')
                .mapNotNull { it.trim().toIntOrNull() }
                .filter { it > 0 }
                .distinct()

            val defaultFps = parts[2].toIntOrNull() ?: fpsList.firstOrNull() ?: 0
            val isDeviceDefault = parts[3].trim() == "1"
            val format = PixelFormat.fromWire(parts[4])

            return StreamMode(w, h, fpsList, defaultFps, isDeviceDefault, format)
        }

        /**
         * 默认选择：优先 MJPG、分辨率不超过 1080p 的最大者，帧率取最接近 30。
         */
        fun pickDefault(modes: List<StreamMode>): StreamMode? {
            if (modes.isEmpty()) return null
            return modes.firstOrNull {
                it.format == PixelFormat.MJPEG && it.width <= 1920 && it.height <= 1080
            } ?: modes.firstOrNull { it.format == PixelFormat.MJPEG } ?: modes.first()
        }
    }
}
