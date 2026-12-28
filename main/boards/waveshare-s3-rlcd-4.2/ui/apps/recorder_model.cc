// 录音机纯逻辑（工单 16，宿主可测；断言见 ui/tests/test_framework.cc）。
// WAV 头字节序为 RIFF 规范小端；本实现自写（MITNC-1.0），不来自任何 GPL 项目。
#include "ui/apps/recorder_model.h"

#include <cstdio>
#include <cstring>

#include "ui/apps/wav_format.h"  // 工单 34：WAV 头解析单一实现（与 music_player 统一）

namespace rlcd_ui {

namespace {

void PutU32Le(std::string* out, uint32_t v) {
    out->push_back(static_cast<char>(v & 0xFF));
    out->push_back(static_cast<char>((v >> 8) & 0xFF));
    out->push_back(static_cast<char>((v >> 16) & 0xFF));
    out->push_back(static_cast<char>((v >> 24) & 0xFF));
}

void PutU16Le(std::string* out, uint16_t v) {
    out->push_back(static_cast<char>(v & 0xFF));
    out->push_back(static_cast<char>((v >> 8) & 0xFF));
}

}  // namespace

std::string RecorderModel::BuildWavHeader(uint32_t data_size) {
    // 规范 44 字节 PCM 头：RIFF chunk = 36 + data_size
    std::string h;
    h.reserve(kWavHeaderSize);
    h.append("RIFF", 4);
    PutU32Le(&h, 36u + data_size);
    h.append("WAVE", 4);
    h.append("fmt ", 4);
    PutU32Le(&h, 16);                 // fmt 段长（PCM 固定 16）
    PutU16Le(&h, 1);                  // audio_format = 1（PCM）
    PutU16Le(&h, kChannels);
    PutU32Le(&h, kSampleRate);
    PutU32Le(&h, kBytesPerSecond);    // byte rate
    PutU16Le(&h, kChannels * kBitsPerSample / 8);  // block align = 2
    PutU16Le(&h, kBitsPerSample);
    h.append("data", 4);
    PutU32Le(&h, data_size);
    return h;
}

RecorderModel::WavHeaderInfo RecorderModel::ParseWavHeader(const void* bytes, size_t len) {
    WavHeaderInfo info;
    if (bytes == nullptr || len < kWavHeaderSize) {
        return info;
    }
    // 工单 34：委托 wav_format 单一实现（chunk 链走查）。对规范 44 字节头
    //（本设备录音产物恒为此布局）与原固定偏移解析结果逐字段一致——
    // 宿主断言覆盖往返/坏头/真机 rec_*.wav 样本（TestWavFormatUnified）。
    const WavFormatInfo f = ParseWavHeaderMemory(bytes, len);
    info.valid = f.valid;
    info.channels = f.channels;
    info.sample_rate = f.sample_rate;
    info.bits_per_sample = f.bits_per_sample;
    info.data_size = f.data_size;
    return info;
}

int RecorderModel::NextFileIndex(const std::vector<std::string>& existing_names) {
    int max_index = 0;
    for (const std::string& name : existing_names) {
        int n = 0;
        if (std::sscanf(name.c_str(), "rec_%d.wav", &n) == 1 && n >= 1 && n <= kMaxFileIndex) {
            if (n > max_index) {
                max_index = n;
            }
        }
    }
    if (max_index >= kMaxFileIndex) {
        return -1;  // 序号满员（1..9999 全占）
    }
    return max_index + 1;  // 空列表 → 1
}

std::string RecorderModel::FormatFileName(int index) {
    if (index < 1) index = 1;
    if (index > kMaxFileIndex) index = kMaxFileIndex;
    char buf[24];
    std::snprintf(buf, sizeof(buf), "rec_%04d.wav", index);
    return std::string(buf);
}

uint32_t RecorderModel::DataSizeFromDurationMs(uint64_t ms) {
    return static_cast<uint32_t>(ms * kBytesPerSecond / 1000);
}

uint32_t RecorderModel::DurationMsFromDataSize(uint64_t data_size) {
    return static_cast<uint32_t>(data_size * 1000 / kBytesPerSecond);
}

bool RecorderModel::HasSpace(uint64_t free_bytes) {
    return free_bytes >= kMinFreeBytes;
}

bool RecorderModel::ReachedTimeCap(uint32_t elapsed_ms) {
    return elapsed_ms >= kMaxRecordingMs;
}

std::string RecorderModel::FormatDuration(uint32_t total_seconds) {
    char buf[16];
    const uint32_t h = total_seconds / 3600;
    const uint32_t m = (total_seconds % 3600) / 60;
    const uint32_t s = total_seconds % 60;
    // xtensa 工具链 uint32_t = long unsigned int：统一 cast 到 unsigned 消除
    // -Werror=format 差异（宿主 x86 g++ 与设备端同一份源码两侧都零告警）
    if (h > 0) {
        std::snprintf(buf, sizeof(buf), "%u:%02u:%02u",
                      static_cast<unsigned>(h), static_cast<unsigned>(m),
                      static_cast<unsigned>(s));
    } else {
        std::snprintf(buf, sizeof(buf), "%02u:%02u",
                      static_cast<unsigned>(m), static_cast<unsigned>(s));
    }
    return std::string(buf);
}

std::string RecorderModel::FormatSize(uint32_t bytes) {
    char buf[24];
    constexpr uint32_t kKb = 1024;
    constexpr uint32_t kMb = 1024 * 1024;
    if (bytes < kKb) {
        std::snprintf(buf, sizeof(buf), "%uB", static_cast<unsigned>(bytes));
    } else if (bytes < kMb) {
        std::snprintf(buf, sizeof(buf), "%uKB",
                      static_cast<unsigned>((bytes + kKb / 2) / kKb));  // 四舍五入
    } else if (bytes < 10 * kMb) {
        // 1 位小数四舍五入：x.y MB = round(bytes*10/2^20)
        const uint32_t tenths = static_cast<uint32_t>(
            (static_cast<uint64_t>(bytes) * 10 + kMb / 2) / kMb);
        std::snprintf(buf, sizeof(buf), "%u.%uMB",
                      static_cast<unsigned>(tenths / 10),
                      static_cast<unsigned>(tenths % 10));
    } else {
        std::snprintf(buf, sizeof(buf), "%uMB",
                      static_cast<unsigned>((bytes + kMb / 2) / kMb));
    }
    return std::string(buf);
}

int RecorderModel::LevelSegments(int level, int segments) {
    if (level < 0) level = 0;
    if (level > 100) level = 100;
    if (segments <= 0) return 0;
    return (level * segments + 50) / 100;  // 四舍五入
}

const char* RecorderModel::StateText(RecorderState state) {
    switch (state) {
        case RecorderState::kRecording: return "录音中";
        case RecorderState::kPaused:    return "已暂停（对话中）";
        case RecorderState::kPlaying:   return "播放中";
        case RecorderState::kIdle:
        default:                        return "空闲";
    }
}

}  // namespace rlcd_ui
