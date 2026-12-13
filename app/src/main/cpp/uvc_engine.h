#pragma once

#include <cstdint>
#include <string>
#include <vector>

// usbdevfs_urb 在头文件里以指针形式出现，需要完整定义可见
#include <linux/types.h>
#include <linux/usbdevice_fs.h>

namespace uvc {

// ---------------------------------------------------------------
// UVC 设备描述与格式
// ---------------------------------------------------------------

struct StreamFormat {
    int width = 0;
    int height = 0;
    int fps = 0;
    uint8_t formatIndex = 0;
    uint8_t frameIndex = 0;
    uint32_t frameInterval = 0;   // 100ns 单位，UVC 帧间隔
    std::string fourcc;           // "MJPG" / "YUY2" / "NV12"
    int maxFrameSize = 0;         // dwMaxVideoFrameSize
    int maxPayload = 0;           // dwMaxPayloadTransferSize
};

// 单路采集器：一个 USB 句柄 + 一条流
class UvcDevice {
public:
    UvcDevice();
    ~UvcDevice();

    UvcDevice(const UvcDevice &) = delete;
    UvcDevice &operator=(const UvcDevice &) = delete;

    // fd      : Android UsbDeviceConnection 的文件描述符
    // busNum/devAddr : 仅用于日志
    // 返回 0 表示成功
    int Open(int fd, int busNum, int devAddr);

    void Close();

    bool IsOpen() const { return fd_ >= 0; }

    // 枚举该设备所有 MJPEG / 未压缩格式
    std::vector<StreamFormat> EnumerateFormats();

    // 选择格式并发起流
    int StartStream(const StreamFormat &fmt);

    void StopStream();

    // 阻塞读取一帧；成功返回 true，data 为整帧数据（MJPEG 时是完整 JPEG）
    bool ReadFrame(std::vector<uint8_t> &data, int timeoutMs);

    const StreamFormat &ActiveFormat() const { return active_; }
    std::string LastError() const { return lastError_; }

    // 设备是否已断开（读取连续失败 / 端点停机）
    bool IsDisconnected() const { return disconnected_; }

private:
    int ControlIn(uint8_t requestType, uint8_t request, uint16_t value, uint16_t index,
                  uint8_t *data, uint16_t length);
    int ControlOut(uint8_t requestType, uint8_t request, uint16_t value, uint16_t index,
                   const uint8_t *data, uint16_t length);

    bool ParseStreamingInterface();
    std::vector<StreamFormat> ParseFormats();

    /** 批量端点：同步 ioctl 读，按 UVC 头装配帧。 */
    bool ReadFrameBulk(std::vector<uint8_t> &data);

    /** 等时端点：提交一批 URB，按完成顺序装配帧。 */
    bool ReadFrameIso(std::vector<uint8_t> &data);

    /** 从一段 payload 里装配帧；返回 true 表示凑齐一整帧。 */
    bool ConsumePayload(const uint8_t *buf, int len, std::vector<uint8_t> &data);

    int fd_ = -1;
    int busNum_ = 0;
    int devAddr_ = 0;

    uint8_t streamingInterface_ = 0;
    uint8_t streamingAltSetting_ = 0;
    uint8_t streamingAltMax_ = 0;
    uint8_t bulkEndpoint_ = 0;
    uint8_t isoEndpoint_ = 0;
    uint16_t endpointMaxPacket_ = 0;
    bool useIso_ = false;

    StreamFormat active_;
    std::string lastError_;
    bool disconnected_ = false;

    // 帧装配缓冲
    std::vector<uint8_t> assembly_;
    int pendingFid_ = -1;

    // 等时传输状态
    std::vector<uint8_t> isoBuffer_;
    std::vector<struct usbdevfs_urb *> isoUrbs_;
    int isoPacketSize_ = 0;
    int isoPacketsPerUrb_ = 0;
    bool isoPrimed_ = false;
    // 原始配置描述符缓存
    std::vector<uint8_t> configDescriptors_;
};

// 枚举库里注册的设备（Android 侧用 UsbManager，这里只提供字符串工具）
std::string FourccToString(uint32_t fourcc);

}   // namespace uvc
