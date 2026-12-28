#ifndef RLCD_UI_APPS_MEMO_MODEL_H
#define RLCD_UI_APPS_MEMO_MODEL_H

#include <cstddef>
#include <string>
#include <vector>

#include "ui/framework/services.h"

namespace rlcd_ui {

// 备忘（轻量待办）纯逻辑模型（工单 43，Q7 定稿语义）。
//
// 与日程（CalendarStore：带日期时间 + 到点提醒）职责分离——备忘是**无日期、
// 无提醒**的纯待办清单：内容 + 顺序（插入序）+ 完成标记。存储契约：
// - 真机 = host/device_services.cc 的 NvsMemoStore（NVS ns="memo" key="items"，
//   JSON 数组 [{"c":"内容","d":0|1}]；旧 memo 数据已在工单 10 一次性迁移并清 key，
//   本模型按工单 43 新规格重写，不复用旧格式语义）；
// - 模拟器 = sim/core MockMemo（内存注入）。
//
// 工具面（同一套校验/格式化，spec 用户故事 43 多入口同一分发）：
// MCP self.memo.add/list/done/clear + 串口 memo 命令 + Web 配置页备忘区块 +
// 备忘 App（占用 listdemo 菜单槽位；完整列表 + 完成勾选 + 删除节奏）。
// 两键打不了字：新增走语音/Web，App 内只做勾选/删除。
//
// 无 LVGL / 硬件依赖（纯标准库），宿主断言见 ui/tests/test_framework.cc。
class MemoModel {
public:
    // 存储契约：单设备最多 8 条（工单 43 Q7："上限 ~8 条"定稿为 8）；
    // 内容与日程同上限 48 字节（16px 字体屏显约 16 个汉字，超长 LONG_CLIP 裁剪）。
    static constexpr size_t kMaxItems = 8;
    static constexpr size_t kMaxContentBytes = 48;

    // 主页右列显示预算（组合 1 右列：日程 3 条下方剩余空间）——
    // 空闲态 2 行 / 对话态 5 行（时钟带收缩让出的空间，几何见 home_model.h）。
    static constexpr size_t kHomeRowsIdle = 2;
    static constexpr size_t kHomeRowsChat = 5;

    // NVS 契约（NvsMemoStore / Web 配置页 / 备忘 App 共用）
    static constexpr const char* kStoreNs = "memo";    // <=15 字符
    static constexpr const char* kStoreKey = "items";  // <=15 字符

    // ---- 校验（MCP / 串口 / Web / App 四入口同一判据） ----
    // 非空（去首尾空白后）且 <= kMaxContentBytes 字节。
    static bool ValidateContent(const char* content);
    // 追加闸门：校验通过且未满（items.size() < kMaxItems）。
    static bool CanAdd(const std::vector<MemoItem>& items, const char* content);

    // ---- 主页右列显示选择 ----
    // 未完成条目的下标（按 List() 插入序）——主页只显示未完成项
    //（已勾选的从主页消失，备忘 App 内仍可见可取消；工单 43 决策记录）。
    static std::vector<size_t> UndoneIndices(const std::vector<MemoItem>& items);
    // 主页显示窗口：家长来源（source=MemoItem::kSourceParent）未完成项优先、
    // 多条时最新在前；其后普通未完成项按插入序；总行数不超过 max_rows。
    static std::vector<size_t> HomeDisplayIndices(const std::vector<MemoItem>& items,
                                                   size_t max_rows);
    // 溢出条数（未完成总数 - max_rows，负值归 0）：主页显示 "+N" 汇总。
    static size_t HomeOverflowCount(const std::vector<MemoItem>& items, size_t max_rows);

    // 家长留言板满 8 覆盖策略 A（2026-12-28 用户批准）：返回应被覆盖的条目下标
    // （List 插入序），空列表返回 -1。优先级：
    //   ① 最旧的家长来源条目（含已勾选——家长留言堆栈优先清理）；
    //   ② 最旧的已完成普通备忘；
    //   ③ 最旧的未完成普通备忘。
    static int SelectParentOverwriteVictim(const std::vector<MemoItem>& items);

    // ---- 行格式化 ----
    // 主页右列行：普通 "· 买牛奶"，家长留言 "家· 买牛奶"（UTF-8 前缀）；
    // 内容超 budget 时按 UTF-8 边界截尾（不切半字），无省略号（窄列空间优先）。
    static std::string FormatHomeLine(const MemoItem& item, size_t budget_bytes);
    // 备忘 App 行："[x] 买牛奶" / "[ ] 买牛奶"（家长留言前缀 "家· "）；
    // 截尾同款 UTF-8 边界纪律。
    static std::string FormatAppLine(const MemoItem& item, size_t budget_bytes);

    // ---- MCP/串口 list 输出（1 起始编号，done 标记内嵌）----
    // "1. [ ] 买牛奶\n2. [x] 给妈打电话\n"；空列表返回 "暂无备忘"。
    static std::string FormatListText(const std::vector<MemoItem>& items);

    // 首尾空白清理（Web/串口输入两端清理，与 WebConfigModel::SetTextValue 同款纪律）
    static std::string TrimContent(const std::string& raw);
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_MEMO_MODEL_H
