#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// 通道数固定为 3（与上游 channel_config.h 一致）
constexpr int kChannelCount = 3;

namespace pipeline {

/**
 * 每通道帧槽 —— 严格对应上游 frame_pipeline 语义：
 *
 *  - 没有 HTTP 订阅、也没开预览时：只累加计数，不做任何 JPEG 拷贝。
 *  - 有 HTTP 订阅时：替换「最新帧槽」（drop-old，宁可丢帧也不排队）。
 *  - 开预览时：替换独立的预览槽，与 HTTP 槽互不影响。
 *
 * 每路独占一份，因此清空一路不会影响其它两路。
 */
void on_frame(int channel, const uint8_t *data, size_t length);

void set_preview_enabled(int channel, bool enabled);
bool preview_enabled(int channel);

/** 取走预览帧（take-and-clear）。返回 false 表示没有新帧。 */
bool take_preview_frame(int channel, std::vector<uint8_t> &out);

void subscriber_add(int channel);
void subscriber_remove(int channel);
int subscriber_count(int channel);

/** 若 seq 比 last_seq 新，则拷贝最新 HTTP 帧并更新 last_seq。 */
bool copy_http_frame_if_newer(int channel, uint64_t &last_seq, std::vector<uint8_t> &out);

void clear(int channel);
void reset_counters(int channel);

/** 读取并清零帧计数。 */
int exchange_frame_count(int channel);
int frame_count(int channel);

}   // namespace pipeline
