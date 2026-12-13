#pragma once

#include <string>

// 三路采集编排：每路一个 uvc::UvcDevice + 一个采集线程
namespace capture {

/** 用 Android 的 USB 文件描述符打开设备。返回 0 表示成功。 */
int OpenDevice(int channel, int fd, int busNum, int devAddr);

void CloseDevice(int channel);

/**
 * 枚举格式，按分辨率分组编码（对齐上游 StreamModes 的 wire 格式）：
 *   "WxH|fps1,fps2|defaultFps|isDeviceDefault|format;"
 * 返回分组数量。
 */
int EnumerateFormats(int channel, std::string &out);

/** 开流。formatIndex < 0 表示自动选（优先 MJPG）。 */
int StartChannel(int channel, int formatIndex);

/** 按分辨率+帧率+像素格式开流（对应上游 startStream(w,h,fps,format)）。 */
int StartChannelByMode(int channel, int width, int height, int fps, const std::string &format);

void StopChannel(int channel);

void StopAll();

bool IsRunning(int channel);

std::string ActiveFormatText(int channel);

std::string LastError(int channel);

}   // namespace capture
