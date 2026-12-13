#include "uvc_engine.h"
#include "log.h"

#include <android/log.h>
#include <cerrno>
#include <chrono>
#include <cstring>
// usbdevice_fs.h 依赖 linux/types.h 的 __u8/__u32，必须先包含
#include <linux/types.h>
#include <linux/usb/ch9.h>
#include <linux/usbdevice_fs.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>

namespace uvc {
namespace {

// ---------------------------------------------------------------
// UVC 常量
// ---------------------------------------------------------------
constexpr uint8_t kUvcClass = 0x0E;
constexpr uint8_t kUvcSubclassVideoControl = 0x01;
constexpr uint8_t kUvcSubclassVideoStreaming = 0x02;

// VideoStreaming 接口控制请求（VS_PROBE / VS_COMMIT）
constexpr uint8_t kVsProbe = 0x01;
constexpr uint8_t kVsCommit = 0x02;

// 请求类型：0x21 = class, interface, host->device；0xA1 = class, interface, device->host
// VS_PROBE / VS_COMMIT 走 interface 类型 + 接口号作为 wIndex
constexpr uint8_t kReqTypeClassInterfaceOut = 0x21;
constexpr uint8_t kReqTypeClassInterfaceIn = 0xA1;
// 标准请求：GET_DESCRIPTOR（0x80 = device->host, standard, device）
constexpr uint8_t kReqTypeStandardIn = 0x80;
constexpr uint8_t kReqGetDescriptor = 0x06;

// 描述符类型
constexpr uint8_t kCsInterface = 0x24;
constexpr uint8_t kVsFormatUncompressed = 0x04;
constexpr uint8_t kVsFormatFrameBased = 0x06;
constexpr uint8_t kVsFrameUncompressed = 0x05;
constexpr uint8_t kVsFrameFrameBased = 0x07;

// 一个 URB 里的等时包数量。相机在高带宽 alt 下每帧包数很多，
// 每个 URB 取 32 包可以在延迟与 syscall 次数之间取平衡。
constexpr int kIsoPacketsPerUrb = 32;
// 同时在飞的 URB 数
constexpr int kIsoUrbCount = 8;

long NowMs() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return tv.tv_sec * 1000L + tv.tv_usec / 1000;
}

}   // namespace

std::string FourccToString(uint32_t fourcc) {
    char s[5];
    s[0] = static_cast<char>(fourcc & 0xFF);
    s[1] = static_cast<char>((fourcc >> 8) & 0xFF);
    s[2] = static_cast<char>((fourcc >> 16) & 0xFF);
    s[3] = static_cast<char>((fourcc >> 24) & 0xFF);
    s[4] = '\0';
    return std::string(s);
}

UvcDevice::UvcDevice() = default;

UvcDevice::~UvcDevice() { Close(); }

// ---------------------------------------------------------------
// 控制传输
// ---------------------------------------------------------------

int UvcDevice::ControlIn(uint8_t requestType, uint8_t request, uint16_t value, uint16_t index,
                         uint8_t *data, uint16_t length) {
    if (fd_ < 0) return -1;

    struct usbdevfs_ctrltransfer ctrl {};
    ctrl.bRequestType = requestType;
    ctrl.bRequest = request;
    ctrl.wValue = value;
    ctrl.wIndex = index;
    ctrl.wLength = length;
    ctrl.timeout = 2000;
    ctrl.data = data;

    int ret = ioctl(fd_, USBDEVFS_CONTROL, &ctrl);
    if (ret < 0) return -errno;
    return ret;
}

int UvcDevice::ControlOut(uint8_t requestType, uint8_t request, uint16_t value, uint16_t index,
                          const uint8_t *data, uint16_t length) {
    if (fd_ < 0) return -1;

    struct usbdevfs_ctrltransfer ctrl {};
    ctrl.bRequestType = requestType;
    ctrl.bRequest = request;
    ctrl.wValue = value;
    ctrl.wIndex = index;
    ctrl.wLength = length;
    ctrl.timeout = 2000;
    ctrl.data = const_cast<uint8_t *>(data);

    int ret = ioctl(fd_, USBDEVFS_CONTROL, &ctrl);
    if (ret < 0) return -errno;
    return ret;
}

// ---------------------------------------------------------------
// 描述符解析
// ---------------------------------------------------------------

bool UvcDevice::ParseStreamingInterface() {
    const uint8_t *p = configDescriptors_.data();
    const uint8_t *end = p + configDescriptors_.size();

    uint8_t curInterface = 0xFF;
    bool foundStreaming = false;

    while (p + 2 <= end) {
        uint8_t len = p[0];
        uint8_t type = p[1];
        if (len < 2 || p + len > end) break;

        if (type == USB_DT_INTERFACE && len >= 9) {
            curInterface = p[2];
            uint8_t ifClass = p[5];
            uint8_t ifSubClass = p[6];

            if (ifClass == kUvcClass && ifSubClass == kUvcSubclassVideoStreaming) {
                if (!foundStreaming) {
                    streamingInterface_ = curInterface;
                    foundStreaming = true;
                }
            }
        } else if (type == USB_DT_ENDPOINT && len >= 7 && foundStreaming &&
                   curInterface == streamingInterface_) {
            uint8_t epAddr = p[2];
            uint8_t epAttr = p[3] & 0x03;
            uint16_t maxPacket = static_cast<uint16_t>(p[4] | (p[5] << 8));

            if (epAttr == 0x01) {          // Isochronous
                if (isoEndpoint_ == 0) isoEndpoint_ = epAddr;
                if (maxPacket > endpointMaxPacket_) endpointMaxPacket_ = maxPacket;
            } else if (epAttr == 0x02) {   // Bulk
                if (bulkEndpoint_ == 0) bulkEndpoint_ = epAddr;
                if (maxPacket > endpointMaxPacket_) endpointMaxPacket_ = maxPacket;
            }
        }
        p += len;
    }

    if (bulkEndpoint_ == 0 && isoEndpoint_ == 0) {
        lastError_ = "该设备没有可用的视频端点";
        return false;
    }
    return foundStreaming;
}

std::vector<StreamFormat> UvcDevice::ParseFormats() {
    std::vector<StreamFormat> list;

    const uint8_t *p = configDescriptors_.data();
    const uint8_t *end = p + configDescriptors_.size();

    bool inStreaming = false;
    StreamFormat current;
    bool haveFormat = false;

    while (p + 2 <= end) {
        uint8_t len = p[0];
        uint8_t type = p[1];
        if (len < 2 || p + len > end) break;

        if (type == USB_DT_INTERFACE && len >= 9) {
            inStreaming = (p[5] == kUvcClass && p[6] == kUvcSubclassVideoStreaming);
        } else if (type == kCsInterface && inStreaming && len >= 3) {
            uint8_t subtype = p[2];
            if (subtype == kVsFormatUncompressed && len >= 27) {
                uint8_t fmtIndex = p[3];
                uint32_t fourcc = p[5] | (p[6] << 8) | (p[7] << 16) | (p[8] << 24);
                current = StreamFormat();
                current.formatIndex = fmtIndex;
                current.fourcc = FourccToString(fourcc);
                haveFormat = true;
            } else if (subtype == kVsFormatFrameBased && len >= 4) {
                current = StreamFormat();
                current.formatIndex = p[3];
                current.fourcc = "MJPG";   // Frame-based 即 MJPEG
                haveFormat = true;
            } else if (haveFormat && len >= 26 &&
                       (subtype == kVsFrameUncompressed || subtype == kVsFrameFrameBased)) {
                StreamFormat f = current;
                f.frameIndex = p[3];
                f.width = p[5] | (p[6] << 8);
                f.height = p[7] | (p[8] << 8);
                f.maxFrameSize = p[17] | (p[18] << 8) | (p[19] << 16) | (p[20] << 24);
                f.maxPayload = p[21] | (p[22] << 8) | (p[23] << 16) | (p[24] << 24);

                uint8_t intervals = p[25];
                int base = 26;
                if (intervals > 0 && base + intervals * 4 <= len) {
                    uint32_t best = 0;
                    int bestFps = 0;
                    for (int i = 0; i < intervals; i++) {
                        const uint8_t *q = p + base + i * 4;
                        uint32_t iv = q[0] | (q[1] << 8) | (q[2] << 16) | (q[3] << 24);
                        if (iv == 0) continue;
                        int fps = static_cast<int>(10000000.0 / iv + 0.5);
                        if (fps > bestFps) {
                            bestFps = fps;
                            best = iv;
                        }
                    }
                    f.frameInterval = best;
                    f.fps = bestFps;
                }
                if (f.width > 0 && f.height > 0) list.push_back(f);
            }
        }

        p += len;
    }

    return list;
}

// ---------------------------------------------------------------
// 打开 / 关闭
// ---------------------------------------------------------------

int UvcDevice::Open(int fd, int busNum, int devAddr) {
    if (fd < 0) {
        lastError_ = "无效的文件描述符";
        return -1;
    }

    fd_ = fd;
    busNum_ = busNum;
    devAddr_ = devAddr;

    // 读配置描述符（先读 9 字节拿 wTotalLength，再读全量）
    uint8_t head[9] {};
    int ret = ControlIn(kReqTypeStandardIn, kReqGetDescriptor,
                        static_cast<uint16_t>(USB_DT_CONFIG << 8), 0, head, sizeof(head));
    if (ret < 0) {
        lastError_ = std::string("读取配置描述符头失败: ") + strerror(-ret);
        LOGE("%s", lastError_.c_str());
        return -2;
    }

    int total = head[2] | (head[3] << 8);
    if (total < 9 || total > 4096) total = 4096;

    configDescriptors_.resize(static_cast<size_t>(total));
    ret = ControlIn(kReqTypeStandardIn, kReqGetDescriptor,
                    static_cast<uint16_t>(USB_DT_CONFIG << 8), 0,
                    configDescriptors_.data(), static_cast<uint16_t>(total));
    if (ret < 0) {
        lastError_ = std::string("读取配置描述符失败: ") + strerror(-ret);
        LOGE("%s", lastError_.c_str());
        return -2;
    }
    configDescriptors_.resize(static_cast<size_t>(ret));

    LOGI("设备打开 bus=%d addr=%d 描述符 %zu 字节", busNum_, devAddr_, configDescriptors_.size());

    if (!ParseStreamingInterface()) return -4;

    // 有 bulk 端点优先用 bulk（更省 CPU、Android 上更稳）
    useIso_ = (bulkEndpoint_ == 0 && isoEndpoint_ != 0);

    LOGI("Streaming 接口=%d altMax=%d isoEp=0x%02x bulkEp=0x%02x mps=%d 传输=%s",
         streamingInterface_, streamingAltMax_, isoEndpoint_, bulkEndpoint_, endpointMaxPacket_,
         useIso_ ? "ISO" : "BULK");
    return 0;
}

std::vector<StreamFormat> UvcDevice::EnumerateFormats() {
    return ParseFormats();
}

void UvcDevice::Close() {
    // 释放等时 URB（iso_frame_desc 与 URB 是同一块内存，整块 free）
    for (auto *urb : isoUrbs_) {
        if (urb == nullptr) continue;
        ioctl(fd_, USBDEVFS_DISCARDURB, urb);
        struct usbdevfs_urb *reaped = nullptr;
        ioctl(fd_, USBDEVFS_REAPURBNDELAY, &reaped);
        free(urb);
    }
    isoUrbs_.clear();
    isoBuffer_.clear();
    isoPrimed_ = false;

    fd_ = -1;
    assembly_.clear();
    pendingFid_ = -1;
}

// ---------------------------------------------------------------
// 帧装配
// ---------------------------------------------------------------

/**
 * 从一段 payload 里解出 UVC 头并装配。
 * 返回 true 表示凑齐了一整帧（data 已 swap）。
 */
bool UvcDevice::ConsumePayload(const uint8_t *buf, int len, std::vector<uint8_t> &data) {
    if (len < 2) return false;

    uint8_t headerLength = buf[0];
    uint8_t headerInfo = buf[1];

    const bool fid = (headerInfo & 0x01) != 0;
    const bool eof = (headerInfo & 0x02) != 0;
    const bool err = (headerInfo & 0x40) != 0;

    // 头长度非法时按 2 处理（多数相机的最小头）
    int payloadOffset = headerLength;
    if (payloadOffset < 2 || payloadOffset > len) payloadOffset = 2;

    if (err) {
        assembly_.clear();
        pendingFid_ = -1;
        return false;
    }

    // FID 翻转 = 新帧开始
    if (pendingFid_ != -1 && fid != pendingFid_) {
        assembly_.clear();
    }
    pendingFid_ = fid;

    const int payloadLength = len - payloadOffset;
    if (payloadLength > 0) {
        assembly_.insert(assembly_.end(), buf + payloadOffset, buf + payloadOffset + payloadLength);
    }

    if (eof) {
        if (!assembly_.empty()) {
            data.swap(assembly_);
            assembly_.clear();
            pendingFid_ = -1;
            return true;
        }
        assembly_.clear();
    }
    return false;
}

// ---------------------------------------------------------------
// 批量传输读取
// ---------------------------------------------------------------

bool UvcDevice::ReadFrameBulk(std::vector<uint8_t> &data) {
    const int packet = endpointMaxPacket_ > 0 ? endpointMaxPacket_ : 4096;
    const int readSize = packet * 32;

    std::vector<uint8_t> buf(static_cast<size_t>(readSize));
    const uint8_t epNum = bulkEndpoint_ & 0x7F;

    while (true) {
        struct usbdevfs_bulktransfer bulk {};
        bulk.ep = epNum;
        bulk.len = static_cast<unsigned int>(readSize);
        bulk.timeout = 2000;
        bulk.data = buf.data();

        int ret = ioctl(fd_, USBDEVFS_BULK, &bulk);
        if (ret < 0) {
            int err = errno;
            if (err == ETIMEDOUT || err == EAGAIN) continue;
            if (err == EINTR) continue;
            lastError_ = std::string("bulk 读取失败: ") + strerror(err);
            disconnected_ = true;
            return false;
        }
        if (ret < 2) continue;

        int pos = 0;
        while (pos + 2 <= ret) {
            int headerLength = buf[pos];
            if (headerLength < 2 || pos + headerLength > ret) break;

            int segmentLen = ret - pos;
            // 一段 payload 理论上不超过 maxPayload
            if (active_.maxPayload > 0 && segmentLen > active_.maxPayload) {
                segmentLen = active_.maxPayload;
            }

            if (ConsumePayload(buf.data() + pos, segmentLen, data)) return true;
            pos += segmentLen;
        }
    }
}

// ---------------------------------------------------------------
// 等时传输读取
// ---------------------------------------------------------------

bool UvcDevice::ReadFrameIso(std::vector<uint8_t> &data) {
    const int packetSize = endpointMaxPacket_ > 0 ? endpointMaxPacket_ : 1024;
    const uint8_t epNum = isoEndpoint_ & 0x7F;

    // 首次进入：分配并提交一批 URB
    if (!isoPrimed_) {
        isoPacketSize_ = packetSize;
        isoPacketsPerUrb_ = kIsoPacketsPerUrb;

        const int urbBufferSize = isoPacketSize_ * isoPacketsPerUrb_;
        isoBuffer_.assign(static_cast<size_t>(urbBufferSize) * kIsoUrbCount, 0);

        for (int i = 0; i < kIsoUrbCount; ++i) {
            // iso_frame_desc 是柔性数组，必须一次性分配「URB 头 + N 个包描述符」
            const size_t descBytes = sizeof(struct usbdevfs_iso_packet_desc) * isoPacketsPerUrb_;
            auto *urb = static_cast<struct usbdevfs_urb *>(
                calloc(1, sizeof(struct usbdevfs_urb) + descBytes));
            if (urb == nullptr) break;

            urb->type = USBDEVFS_URB_TYPE_ISO;
            urb->endpoint = epNum;
            urb->flags = USBDEVFS_URB_ISO_ASAP;
            urb->buffer = isoBuffer_.data() + static_cast<size_t>(i) * urbBufferSize;
            urb->buffer_length = urbBufferSize;
            urb->number_of_packets = isoPacketsPerUrb_;

            for (int k = 0; k < isoPacketsPerUrb_; ++k) {
                urb->iso_frame_desc[k].length = static_cast<unsigned int>(isoPacketSize_);
            }

            if (ioctl(fd_, USBDEVFS_SUBMITURB, urb) < 0) {
                LOGW("SUBMITURB 失败: %s", strerror(errno));
                free(urb);
                break;
            }
            isoUrbs_.push_back(urb);
        }

        if (isoUrbs_.empty()) {
            lastError_ = "等时 URB 提交失败";
            return false;
        }
        isoPrimed_ = true;
        LOGI("等时传输启动：包大小=%d 每URB包数=%d URB数=%zu",
             isoPacketSize_, isoPacketsPerUrb_, isoUrbs_.size());
    }

    // 回收已完成的 URB
    while (true) {
        struct usbdevfs_urb *completed = nullptr;
        int ret = ioctl(fd_, USBDEVFS_REAPURB, &completed);
        if (ret < 0) {
            int err = errno;
            if (err == EAGAIN) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            lastError_ = std::string("REAPURB 失败: ") + strerror(err);
            disconnected_ = true;
            return false;
        }
        if (completed == nullptr) continue;

        // 逐包装配。iso_frame_desc 没有 offset 字段，包数据在 buffer 里按 length 累加排列。
        if (completed->status == 0) {
            const uint8_t *base = static_cast<const uint8_t *>(completed->buffer);
            size_t offset = 0;

            for (int i = 0; i < completed->number_of_packets; ++i) {
                const auto &pkt = completed->iso_frame_desc[i];
                const size_t packetLen = pkt.actual_length;

                if (pkt.status == 0 && packetLen > 0 &&
                    offset + packetLen <= static_cast<size_t>(completed->buffer_length)) {
                    if (ConsumePayload(base + offset, static_cast<int>(packetLen), data)) {
                        // 拿帧之前也要把 URB 重新提交，否则会丢后续数据
                        if (ioctl(fd_, USBDEVFS_SUBMITURB, completed) < 0) {
                            LOGW("重新提交 URB 失败: %s", strerror(errno));
                        }
                        return true;
                    }
                }
                offset += packetLen;
            }
        }

        // 重置并重新提交
        completed->status = 0;
        completed->actual_length = 0;
        completed->error_count = 0;
        completed->start_frame = 0;
        for (int i = 0; i < completed->number_of_packets; ++i) {
            completed->iso_frame_desc[i].status = 0;
            completed->iso_frame_desc[i].actual_length = 0;
            completed->iso_frame_desc[i].length = static_cast<unsigned int>(isoPacketSize_);
        }

        if (ioctl(fd_, USBDEVFS_SUBMITURB, completed) < 0) {
            LOGW("重新提交 URB 失败: %s", strerror(errno));
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
}

bool UvcDevice::ReadFrame(std::vector<uint8_t> &data, int /*timeoutMs*/) {
    if (fd_ < 0) return false;
    return useIso_ ? ReadFrameIso(data) : ReadFrameBulk(data);
}

// ---------------------------------------------------------------
// 开流 / 停流
// ---------------------------------------------------------------

int UvcDevice::StartStream(const StreamFormat &fmt) {
    if (fd_ < 0) return -1;

    active_ = fmt;
    assembly_.clear();
    pendingFid_ = -1;
    disconnected_ = false;

    // 1) 认领 VideoStreaming 接口
    unsigned int iface = streamingInterface_;
    if (ioctl(fd_, USBDEVFS_CLAIMINTERFACE, &iface) < 0) {
        if (errno != EBUSY) {
            LOGI("claim interface %u: %s", streamingInterface_, strerror(errno));
        }
    }

    // 2) 选 alt setting：等时必须有带宽，bulk 用 alt 0
    uint8_t targetAlt = 0;
    if (useIso_) {
        targetAlt = streamingAltMax_ > 0 ? streamingAltMax_ : streamingAltSetting_;
    } else if (streamingAltSetting_ > 0) {
        targetAlt = streamingAltSetting_;
    }

    struct usbdevfs_setinterface si {};
    si.interface = streamingInterface_;
    si.altsetting = targetAlt;
    if (ioctl(fd_, USBDEVFS_SETINTERFACE, &si) < 0) {
        LOGI("SETINTERFACE alt=%u: %s", targetAlt, strerror(errno));
    }
    streamingAltSetting_ = targetAlt;

    // 3) VS_PROBE / VS_COMMIT（34 字节 UVC 1.0/1.1 probe 结构）
    constexpr int kProbeSize = 34;
    uint8_t probe[kProbeSize] {};

    const uint32_t interval = fmt.frameInterval ? fmt.frameInterval : 333333;
    probe[0] = 0x01;   // bmHint bit0 = dwFrameInterval
    probe[1] = 0x00;
    probe[2] = fmt.formatIndex;
    probe[3] = fmt.frameIndex;
    probe[4] = static_cast<uint8_t>(interval & 0xFF);
    probe[5] = static_cast<uint8_t>((interval >> 8) & 0xFF);
    probe[6] = static_cast<uint8_t>((interval >> 16) & 0xFF);
    probe[7] = static_cast<uint8_t>((interval >> 24) & 0xFF);
    // 8-11 dwMaxVideoFrameSize
    probe[8] = static_cast<uint8_t>(fmt.maxFrameSize & 0xFF);
    probe[9] = static_cast<uint8_t>((fmt.maxFrameSize >> 8) & 0xFF);
    probe[10] = static_cast<uint8_t>((fmt.maxFrameSize >> 16) & 0xFF);
    probe[11] = static_cast<uint8_t>((fmt.maxFrameSize >> 24) & 0xFF);
    // 12-15 dwMaxPayloadTransferSize
    probe[12] = static_cast<uint8_t>(fmt.maxPayload & 0xFF);
    probe[13] = static_cast<uint8_t>((fmt.maxPayload >> 8) & 0xFF);
    probe[14] = static_cast<uint8_t>((fmt.maxPayload >> 16) & 0xFF);
    probe[15] = static_cast<uint8_t>((fmt.maxPayload >> 24) & 0xFF);

    // 先用 SET_CUR 写 probe，再把固件回填的结果用于 commit
    int rc = ControlOut(kReqTypeClassInterfaceOut, kVsProbe, 0x0100, streamingInterface_,
                        probe, kProbeSize);
    if (rc < 0) {
        LOGW("VS_PROBE 失败 rc=%d（继续尝试 COMMIT）", rc);
    } else {
        // 读回协商结果（GET_CUR 0x81）
        uint8_t negotiated[kProbeSize] {};
        int got = ControlIn(kReqTypeClassInterfaceIn, 0x81, 0x0100, streamingInterface_,
                            negotiated, kProbeSize);
        if (got > 0) {
            // 用固件实际接受的帧间隔/尺寸做 commit，更稳
            std::memcpy(probe, negotiated, kProbeSize);
        }
    }

    rc = ControlOut(kReqTypeClassInterfaceOut, kVsCommit, 0x0200, streamingInterface_,
                    probe, kProbeSize);
    if (rc < 0) {
        lastError_ = "VS_COMMIT 失败";
        LOGW("VS_COMMIT 失败 rc=%d", rc);
        return -5;
    }

    LOGI("开流 %dx%d %s fps=%d fmt=%d frame=%d alt=%d",
         fmt.width, fmt.height, fmt.fourcc.c_str(), fmt.fps,
         fmt.formatIndex, fmt.frameIndex, targetAlt);
    return 0;
}

void UvcDevice::StopStream() {
    if (fd_ < 0) return;

    // 清 commit（wLength = 0 表示停止）
    ControlOut(kReqTypeClassInterfaceOut, kVsCommit, 0x0000, streamingInterface_, nullptr, 0);

    // 丢弃并释放等时 URB（URB 与 iso_frame_desc 同一块内存）
    for (auto *urb : isoUrbs_) {
        if (urb == nullptr) continue;
        ioctl(fd_, USBDEVFS_DISCARDURB, urb);
        struct usbdevfs_urb *reaped = nullptr;
        ioctl(fd_, USBDEVFS_REAPURBNDELAY, &reaped);
        free(urb);
    }
    isoUrbs_.clear();
    isoBuffer_.clear();
    isoPrimed_ = false;

    // 回到 alt 0 再释放接口
    struct usbdevfs_setinterface si {};
    si.interface = streamingInterface_;
    si.altsetting = 0;
    ioctl(fd_, USBDEVFS_SETINTERFACE, &si);

    unsigned int iface = streamingInterface_;
    ioctl(fd_, USBDEVFS_RELEASEINTERFACE, &iface);

    assembly_.clear();
    pendingFid_ = -1;
}

}   // namespace uvc
