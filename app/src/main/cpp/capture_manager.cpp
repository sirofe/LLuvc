#include "capture_manager.h"
#include "frame_pipeline.h"
#include "jpeg_encoder.h"
#include "log.h"
#include "uvc_engine.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace capture {
namespace {

struct ChannelRuntime {
    std::unique_ptr<uvc::UvcDevice> device;
    uvc::StreamFormat format;
    std::thread worker;
    std::atomic<bool> stop{false};
    std::atomic<bool> running{false};
    std::atomic<int> frames{0};
    std::string lastError;

    // 目标帧率：相机实际输出高于它时隔帧丢弃
    int targetFps = 0;
};

ChannelRuntime g_channels[kChannelCount];
std::mutex g_mu;

/**
 * 采集线程。
 *
 * MJPEG：原始字节直接进 pipeline（零转码，与上游主线一致）。
 * YUV  ：每帧经 jpeg_encoder 编成 JPEG 再进 pipeline（对应上游 turbojpeg 路径）。
 */
void capture_loop(int channel) {
    ChannelRuntime &rt = g_channels[channel];
    std::vector<uint8_t> frame;
    frame.reserve(512 * 1024);

    std::vector<uint8_t> encoded;
    encoded.reserve(256 * 1024);

    const bool needsEncode = !rt.format.fourcc.empty() && rt.format.fourcc != "MJPG";

    int consecutiveErrors = 0;
    long lastFrameMs = 0;

    const int targetFps = rt.targetFps > 0 ? rt.targetFps : rt.format.fps;
    const long minIntervalMs = targetFps > 0 ? (1000 / targetFps) : 0;

    while (!rt.stop.load()) {
        if (!rt.device || !rt.device->IsOpen()) break;

        bool ok = rt.device->ReadFrame(frame, 1000);
        if (!ok) {
            rt.lastError = rt.device->LastError();
            if (rt.device->IsDisconnected()) {
                LOGE("通道%d 设备断开: %s", channel + 1, rt.lastError.c_str());
                break;
            }
            if (++consecutiveErrors > 200) {
                LOGE("通道%d 连续读取失败，停止", channel + 1);
                break;
            }
            continue;
        }
        consecutiveErrors = 0;

        if (frame.empty()) continue;

        // 按目标帧率限速
        if (minIntervalMs > 0) {
            const long now = static_cast<long>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
            if (lastFrameMs != 0 && (now - lastFrameMs) < minIntervalMs) continue;
            lastFrameMs = now;
        }

        if (!needsEncode) {
            rt.frames.fetch_add(1, std::memory_order_relaxed);
            pipeline::on_frame(channel, frame.data(), frame.size());
            continue;
        }

        // ---- YUV → JPEG ----
        encoded.clear();
        bool encodedOk = false;

        if (rt.format.fourcc == "YUY2" || rt.format.fourcc == "YUYV") {
            encodedOk = jpegenc::EncodeYuy2(frame.data(), rt.format.width, rt.format.height,
                                            80, encoded);
        } else if (rt.format.fourcc == "NV12") {
            encodedOk = jpegenc::EncodeNv12(frame.data(), rt.format.width, rt.format.height,
                                            80, encoded);
        } else if (rt.format.fourcc == "NV21") {
            encodedOk = jpegenc::EncodeNv21(frame.data(), rt.format.width, rt.format.height,
                                            80, encoded);
        }

        if (encodedOk && !encoded.empty()) {
            rt.frames.fetch_add(1, std::memory_order_relaxed);
            pipeline::on_frame(channel, encoded.data(), encoded.size());
        }
    }

    rt.running.store(false);
    LOGI("通道%d 采集线程结束，共 %d 帧", channel + 1, rt.frames.exchange(0));
}

inline bool valid(int channel) { return channel >= 0 && channel < kChannelCount; }

}   // namespace

int OpenDevice(int channel, int fd, int busNum, int devAddr) {
    if (!valid(channel)) return -1;
    std::lock_guard<std::mutex> lock(g_mu);

    ChannelRuntime &rt = g_channels[channel];
    if (rt.running.load()) return -2;

    rt.device = std::make_unique<uvc::UvcDevice>();
    int rc = rt.device->Open(fd, busNum, devAddr);
    if (rc != 0) {
        rt.lastError = rt.device->LastError();
        rt.device.reset();
        LOGE("通道%d 打开设备失败 rc=%d %s", channel + 1, rc, rt.lastError.c_str());
        return rc;
    }
    return 0;
}

void CloseDevice(int channel) {
    if (!valid(channel)) return;
    std::lock_guard<std::mutex> lock(g_mu);
    ChannelRuntime &rt = g_channels[channel];
    if (rt.device) {
        rt.device->Close();
        rt.device.reset();
    }
    pipeline::clear(channel);
    rt.lastError.clear();
}

/**
 * 枚举格式，按分辨率分组编码（对齐上游 StreamModes 的 wire 格式）：
 *
 *   WxH|fps1,fps2,...|defaultFps|isDeviceDefault|format;
 *
 * 这样 Java 侧可以先选分辨率、再选帧率。
 */
int EnumerateFormats(int channel, std::string &out) {
    if (!valid(channel)) return 0;
    std::lock_guard<std::mutex> lock(g_mu);

    ChannelRuntime &rt = g_channels[channel];
    if (!rt.device) return 0;

    auto formats = rt.device->EnumerateFormats();

    struct Group {
        int width = 0;
        int height = 0;
        std::string fourcc;
        std::vector<int> fpsList;
    };

    std::vector<Group> groups;
    for (const auto &f : formats) {
        if (f.width <= 0 || f.height <= 0) continue;

        auto it = std::find_if(groups.begin(), groups.end(), [&](const Group &g) {
            return g.width == f.width && g.height == f.height && g.fourcc == f.fourcc;
        });

        if (it == groups.end()) {
            Group g;
            g.width = f.width;
            g.height = f.height;
            g.fourcc = f.fourcc;
            if (f.fps > 0) g.fpsList.push_back(f.fps);
            groups.push_back(g);
        } else if (f.fps > 0) {
            if (std::find(it->fpsList.begin(), it->fpsList.end(), f.fps) == it->fpsList.end()) {
                it->fpsList.push_back(f.fps);
            }
        }
    }

    for (auto &g : groups) {
        std::sort(g.fpsList.begin(), g.fpsList.end(), std::greater<int>());
    }

    // MJPG 优先，其次分辨率降序
    std::sort(groups.begin(), groups.end(), [](const Group &a, const Group &b) {
        const bool am = (a.fourcc == "MJPG");
        const bool bm = (b.fourcc == "MJPG");
        if (am != bm) return am;
        const long areaA = static_cast<long>(a.width) * a.height;
        const long areaB = static_cast<long>(b.width) * b.height;
        return areaA > areaB;
    });

    out.clear();
    for (size_t i = 0; i < groups.size(); ++i) {
        const Group &g = groups[i];
        if (i > 0) out.push_back(';');

        out += std::to_string(g.width) + "x" + std::to_string(g.height);
        out += "|";

        if (g.fpsList.empty()) {
            out += "0";
        } else {
            for (size_t k = 0; k < g.fpsList.size(); ++k) {
                if (k > 0) out += ",";
                out += std::to_string(g.fpsList[k]);
            }
        }

        const int defaultFps = g.fpsList.empty() ? 0 : g.fpsList.front();
        out += "|" + std::to_string(defaultFps);
        out += "|1";

        std::string fmt = "mjpeg";
        if (g.fourcc == "YUY2" || g.fourcc == "YUYV") fmt = "yuyv";
        else if (g.fourcc == "NV12" || g.fourcc == "NV21") fmt = "uyvy";
        else if (g.fourcc != "MJPG") fmt = "yuyv";
        out += "|" + fmt;
    }

    return static_cast<int>(groups.size());
}

int StartChannel(int channel, int formatIndex) {
    if (!valid(channel)) return -1;
    std::lock_guard<std::mutex> lock(g_mu);

    ChannelRuntime &rt = g_channels[channel];
    if (!rt.device) return -2;
    if (rt.running.load()) return 0;

    auto formats = rt.device->EnumerateFormats();
    if (formats.empty()) {
        rt.lastError = "该设备没有可用的 MJPEG / YUV 格式";
        return -3;
    }
    if (formatIndex < 0 || formatIndex >= static_cast<int>(formats.size())) {
        formatIndex = 0;
    }

    // 优先 MJPG
    int pick = formatIndex;
    for (size_t i = 0; i < formats.size(); ++i) {
        if (formats[i].fourcc == "MJPG") { pick = static_cast<int>(i); break; }
    }

    const uvc::StreamFormat &fmt = formats[pick];
    int rc = rt.device->StartStream(fmt);
    if (rc != 0) {
        rt.lastError = "开流失败";
        return rc;
    }

    rt.format = fmt;
    rt.targetFps = fmt.fps;
    rt.stop.store(false);
    rt.running.store(true);
    rt.frames.store(0);
    pipeline::reset_counters(channel);

    rt.worker = std::thread(capture_loop, channel);
    LOGI("通道%d 开流 %dx%d %s %dfps", channel + 1, fmt.width, fmt.height,
         fmt.fourcc.c_str(), fmt.fps);
    return 0;
}

int StartChannelByMode(int channel, int width, int height, int fps, const std::string &format) {
    if (!valid(channel)) return -1;

    int chosenIndex = -1;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        ChannelRuntime &rt = g_channels[channel];
        if (!rt.device) return -2;

        auto formats = rt.device->EnumerateFormats();
        if (formats.empty()) return -3;

        const bool wantMjpeg = (format == "mjpeg");
        int bestScore = -1;

        for (size_t i = 0; i < formats.size(); ++i) {
            const auto &f = formats[i];
            if (f.width != width || f.height != height) continue;

            const bool isMjpeg = (f.fourcc == "MJPG");
            if (wantMjpeg && !isMjpeg) continue;
            if (!wantMjpeg && isMjpeg) continue;

            int diff = (fps > 0 && f.fps > 0) ? std::abs(f.fps - fps) : 0;
            int score = 1000 - diff;
            if (score > bestScore) {
                bestScore = score;
                chosenIndex = static_cast<int>(i);
            }
        }

        if (chosenIndex < 0) {
            for (size_t i = 0; i < formats.size(); ++i) {
                if (formats[i].fourcc == "MJPG") { chosenIndex = static_cast<int>(i); break; }
            }
        }
        if (chosenIndex < 0) chosenIndex = 0;
    }

    int rc = StartChannel(channel, chosenIndex);
    if (rc == 0 && fps > 0) {
        std::lock_guard<std::mutex> lock(g_mu);
        g_channels[channel].targetFps = fps;
    }
    return rc;
}

void StopChannel(int channel) {
    if (!valid(channel)) return;

    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        ChannelRuntime &rt = g_channels[channel];
        rt.stop.store(true);
        if (rt.worker.joinable()) worker = std::move(rt.worker);
    }

    if (worker.joinable()) worker.join();

    std::lock_guard<std::mutex> lock(g_mu);
    ChannelRuntime &rt = g_channels[channel];
    if (rt.device) rt.device->StopStream();
    rt.running.store(false);
    pipeline::clear(channel);
}

void StopAll() {
    for (int i = 0; i < kChannelCount; ++i) StopChannel(i);
}

bool IsRunning(int channel) {
    if (!valid(channel)) return false;
    return g_channels[channel].running.load();
}

std::string ActiveFormatText(int channel) {
    if (!valid(channel)) return "";
    std::lock_guard<std::mutex> lock(g_mu);
    const auto &rt = g_channels[channel];
    if (!rt.running.load()) return "";
    char buf[80];
    snprintf(buf, sizeof(buf), "%dx%d %s %dfps", rt.format.width, rt.format.height,
             rt.format.fourcc.c_str(), rt.format.fps);
    return std::string(buf);
}

std::string LastError(int channel) {
    if (!valid(channel)) return "";
    std::lock_guard<std::mutex> lock(g_mu);
    return g_channels[channel].lastError;
}

}   // namespace capture
