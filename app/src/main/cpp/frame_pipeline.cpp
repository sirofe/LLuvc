#include "frame_pipeline.h"
#include "log.h"

#include <atomic>
#include <mutex>

namespace pipeline {
namespace {

struct Slot {
    std::mutex mu;
    std::vector<uint8_t> httpFrame;
    uint64_t httpSeq = 0;
    std::vector<uint8_t> previewFrame;
    bool hasPreview = false;
    bool previewOn = false;
    int subscribers = 0;
    std::atomic<int> frames{0};
};

Slot g_slots[kChannelCount];

inline bool valid(int ch) { return ch >= 0 && ch < kChannelCount; }

}   // namespace

void on_frame(int channel, const uint8_t *data, size_t length) {
    if (!valid(channel) || data == nullptr || length == 0) return;

    Slot &slot = g_slots[channel];
    slot.frames.fetch_add(1, std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(slot.mu);

    // 没有消费者时直接返回：等价于上游「无订阅不额外拷贝」的快路径。
    const bool wantHttp = slot.subscribers > 0;
    const bool wantPreview = slot.previewOn;
    if (!wantHttp && !wantPreview) return;

    if (wantHttp) {
        slot.httpFrame.assign(data, data + length);   // drop-old
        ++slot.httpSeq;
    }
    if (wantPreview) {
        slot.previewFrame.assign(data, data + length);
        slot.hasPreview = true;
    }
}

void set_preview_enabled(int channel, bool enabled) {
    if (!valid(channel)) return;
    Slot &slot = g_slots[channel];
    std::lock_guard<std::mutex> lock(slot.mu);
    slot.previewOn = enabled;
    if (!enabled) {
        slot.previewFrame.clear();
        slot.hasPreview = false;
    }
}

bool preview_enabled(int channel) {
    if (!valid(channel)) return false;
    Slot &slot = g_slots[channel];
    std::lock_guard<std::mutex> lock(slot.mu);
    return slot.previewOn;
}

bool take_preview_frame(int channel, std::vector<uint8_t> &out) {
    if (!valid(channel)) return false;
    Slot &slot = g_slots[channel];
    std::lock_guard<std::mutex> lock(slot.mu);
    if (!slot.hasPreview) return false;
    out.swap(slot.previewFrame);
    slot.previewFrame.clear();
    slot.hasPreview = false;
    return !out.empty();
}

void subscriber_add(int channel) {
    if (!valid(channel)) return;
    Slot &slot = g_slots[channel];
    std::lock_guard<std::mutex> lock(slot.mu);
    ++slot.subscribers;
}

void subscriber_remove(int channel) {
    if (!valid(channel)) return;
    Slot &slot = g_slots[channel];
    std::lock_guard<std::mutex> lock(slot.mu);
    if (slot.subscribers > 0) --slot.subscribers;
}

int subscriber_count(int channel) {
    if (!valid(channel)) return 0;
    Slot &slot = g_slots[channel];
    std::lock_guard<std::mutex> lock(slot.mu);
    return slot.subscribers;
}

bool copy_http_frame_if_newer(int channel, uint64_t &last_seq, std::vector<uint8_t> &out) {
    if (!valid(channel)) return false;
    Slot &slot = g_slots[channel];
    std::lock_guard<std::mutex> lock(slot.mu);
    if (slot.httpSeq > last_seq && !slot.httpFrame.empty()) {
        last_seq = slot.httpSeq;
        out = slot.httpFrame;   // 拷贝：调用方在锁外写 socket
        return true;
    }
    return false;
}

void clear(int channel) {
    if (!valid(channel)) return;
    Slot &slot = g_slots[channel];
    std::lock_guard<std::mutex> lock(slot.mu);
    slot.httpFrame.clear();
    slot.previewFrame.clear();
    slot.hasPreview = false;
    slot.subscribers = 0;
    slot.previewOn = false;
    ++slot.httpSeq;
}

void reset_counters(int channel) {
    if (!valid(channel)) return;
    g_slots[channel].frames.store(0, std::memory_order_relaxed);
}

int exchange_frame_count(int channel) {
    if (!valid(channel)) return 0;
    return g_slots[channel].frames.exchange(0, std::memory_order_relaxed);
}

int frame_count(int channel) {
    if (!valid(channel)) return 0;
    return g_slots[channel].frames.load(std::memory_order_relaxed);
}

}   // namespace pipeline
