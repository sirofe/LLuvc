#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

/**
 * 极简基线 JPEG 编码器（YCbCr 4:4:4，标准 Huffman 表）。
 *
 * 用途：相机只提供 YUY2 / NV12 等未压缩格式时，把它编码成 JPEG 再进 MJPEG 推流。
 * 上游用 turbojpeg 做同一件事；这里自带实现，保持「零第三方 native 依赖」。
 *
 * 画质与体积不如 turbojpeg，但足够做预览与推流。
 */
namespace jpegenc {

/** 把 YUY2 (Y0 U Y1 V) 编码为 JPEG。质量 1..100。 */
bool EncodeYuy2(const uint8_t *src, int width, int height,
                int quality, std::vector<uint8_t> &out);

/** 把 NV12 (Y 平面 + 交错 UV) 编码为 JPEG。 */
bool EncodeNv12(const uint8_t *src, int width, int height,
                int quality, std::vector<uint8_t> &out);

/** 把 NV21 (Y 平面 + 交错 VU) 编码为 JPEG。 */
bool EncodeNv21(const uint8_t *src, int width, int height,
                int quality, std::vector<uint8_t> &out);

/** 通用入口：已转成 YCbCr 平面后编码。 */
bool EncodeYCbCr(const uint8_t *y, const uint8_t *cb, const uint8_t *cr,
                 int width, int height, int quality, std::vector<uint8_t> &out);

}   // namespace jpegenc
