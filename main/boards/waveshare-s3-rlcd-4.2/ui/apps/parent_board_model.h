#ifndef RLCD_UI_APPS_PARENT_BOARD_MODEL_H
#define RLCD_UI_APPS_PARENT_BOARD_MODEL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace rlcd_ui {

// 家长留言板纯逻辑模型（硬件无关，宿主可测）。
//
// 数据流：微信侧 → 自托管中转（tools/parent_board_bridge）→ 设备后台任务轮询
// `GET {base}/api/messages?since=<cursor>` → 本模型给出接收计划 → 写 MemoStore
// （source=1 家长来源）→ 待机主页优先显示。
//
// 契约：docs/parent-board/contracts/M1-parent-board-contract.md（C-PB-01/02/03）。
class ParentBoardModel {
public:
    // 轮询调度（内部可逆工程参数，见 Q03）
    static constexpr uint32_t kPollIntervalMs = 20u * 1000u;
    static constexpr uint32_t kInitialDelayMs = 30u * 1000u;
    static constexpr uint32_t kMaxBackoffMs = 300u * 1000u;
    static constexpr int kMaxBackoffExponent = 4;  // 20s * 2^4 = 320s → 夹 300s
    static constexpr uint32_t kAudioDeferMs = 60u * 1000u;
    static constexpr int kHttpTimeoutMs = 8000;
    static constexpr size_t kMaxResponseBytes = 16u * 1024u;
    static constexpr size_t kMaxContentBytes = 48;  // 与 MemoModel::kMaxContentBytes 同口径
    static constexpr size_t kTokenMinLen = 8;
    static constexpr size_t kTokenMaxLen = 64;
    static constexpr size_t kMaxUrlBytes = 160;

    // Web/REST 文本 key 与 NVS ns/key（WebConfigModel::kTextKeys 消费）
    static constexpr const char* kWebKeyUrl = "parent.url";
    static constexpr const char* kWebKeyToken = "parent.token";
    static constexpr const char* kWebKeyEnabled = "parent.enabled";
    static constexpr const char* kStoreNs = "parent";
    static constexpr const char* kNvsKeyCursor = "cursor";

    struct ParentMessage {
        long long seq = 0;
        std::string content;
    };

    struct IngestPlan {
        std::vector<ParentMessage> accepted;  // 已 trim 内容，seq 升序
        long long next_cursor = 0;
        size_t skipped_invalid = 0;  // 空/超 48 字节，已跳过并消耗游标
        size_t deferred = 0;  // v2 策略 A 恒为 0（保留字段兼容；满 8 由 MemoStore 覆盖）
    };

    // URL：空输入合法（out 清空=清除配置）；非空仅接受 http(s)://host[:port][/path]，
    // 拒绝 userinfo/query/fragment/空白/控制符/超长；输出去尾部 '/'。
    static bool NormalizeBaseUrl(const std::string& raw, std::string* out, std::string* error);
    // 设备轮询令牌：8..64 位可打印 ASCII（0x21..0x7e），无空白/控制符。
    static bool ValidateToken(const std::string& token);
    // 中转轮询 URL：{base}/api/messages?since={cursor}。
    static std::string BuildMessagesUrl(const std::string& base_url, long long since);
    // 游标（NVS 字符串）：空串=0；否则必须是非负十进制且不超 int64 范围。
    static bool ParseCursor(const std::string& raw, long long* out);
    // 失败退避：成功→kPollIntervalMs；第 n 次失败→min(20s*2^(n-1), 300s)。
    static uint32_t NextDelayMs(bool success, int failures);
    // 接收计划（v2 策略 A）：按 seq 升序处理，跳过无效内容；所有合法留言进入
    // accepted（满 8 的旧项覆盖由 MemoStore::AddParentMessage 原子完成）；
    // 游标推进到 max(最后处理 seq, server latest)；free_slots 仅保留兼容不再限制。
    static IngestPlan PlanIngest(std::vector<ParentMessage> messages, long long cursor,
                                 size_t free_slots, long long server_latest);
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_PARENT_BOARD_MODEL_H
