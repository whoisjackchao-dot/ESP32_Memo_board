#ifndef RLCD_UI_HOST_PARENT_BOARD_CLIENT_H
#define RLCD_UI_HOST_PARENT_BOARD_CLIENT_H

// 家长留言板设备客户端（host 层，允许依赖 ESP-IDF/xiaozhi 核心头）。
//
// 架构（契约 docs/parent-board/contracts/M1-parent-board-contract.md）：
// - 后台 FreeRTOS 任务按周期 `GET {base}/api/messages?since=<cursor>`（Bearer
//   device token，头里带令牌，不放 URL）；HTTP 200 + JSON ok=true 才处理；
// - 拉取结果经 ParentBoardModel::PlanIngest（v2 策略 A）生成接收计划：合法留言
//   写 MemoStore::AddParentMessage（NVS "s":1；满 8 时单锁原子覆盖一条旧项：
//   ① 最旧家长留言（含已勾选）② 最旧已完成普通 ③ 最旧未完成普通），非法跳过；
//   写入失败不推进该条游标；全部处理后游标推进到 max(最后 seq, server latest)；
//   游标持久化 NVS ns="parent" key="cursor"；
// - 有新留言写入时经 BindUi 注入的 Router 投递 HomePage::InvalidateData（任意
//   线程安全），待机主页即时刷新；
// - 配置每次轮询从 NVS 重读（parent.enabled/url/token），Web/串口写入后调
//   RequestRefresh 唤醒；不做常驻 HTTP 服务（不占 esp_http_server 资源）；
// - 语音会话/推流音乐/启动期让路（与 QWeatherClient 同款避让纪律），失败退避。
//
// 线程：Start 在构造时创建任务；BindUi/RequestRefresh/StatusText/IsRefreshing
// 任意线程可调。状态字段由互斥锁保护；不记录留言正文或令牌到日志。
#include <atomic>
#include <mutex>
#include <string>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "ui/apps/parent_board_model.h"

class CustomLcdDisplay;

namespace rlcd_ui {

class PageRegistry;
class UiRouter;

namespace host {

class ParentBoardClient {
public:
    static ParentBoardClient& Instance();

    // ui_host::Initialize 注入（主页即时失效/用户活动提示用）；Bind 前调用安全。
    void BindUi(UiRouter* router, PageRegistry* registry, CustomLcdDisplay* display);
    // 任意线程：唤醒后台任务立即拉取一轮（手动刷新/配置变更后调用）。
    void RequestRefresh();
    bool IsRefreshing() const { return refreshing_.load(); }
    // 串口/MCP/Web 状态摘要（单行；不含令牌/留言正文）。
    std::string StatusText();

private:
    ParentBoardClient();
    ~ParentBoardClient() = default;
    ParentBoardClient(const ParentBoardClient&) = delete;
    ParentBoardClient& operator=(const ParentBoardClient&) = delete;

    struct Config {
        bool enabled = false;
        bool configured = false;
        std::string base_url;
        std::string token;
        long long cursor = 0;
    };

    static void TaskMain(void* arg);
    Config LoadConfig();
    // HTTP GET；成功（200 且 body 非空）返回 true，error 收可读原因。
    bool Fetch(const Config& cfg, std::string* body, std::string* error);
    // 解析 JSON → PlanIngest → 写 MemoStore/游标。返回 false 表示本轮失败/部分失败。
    bool ApplyResponse(const std::string& body, const Config& cfg, std::string* error,
                       int* accepted, int* skipped, int* overwritten, long long* new_cursor,
                       bool* changed);
    void SaveCursor(long long cursor);
    void NotifyHomeChanged();
    void SetState(bool enabled, bool configured, const std::string& base_url,
                  long long cursor, const std::string& state, const std::string& error,
                  int accepted, int skipped, int overwritten);

    std::mutex mutex_;
    UiRouter* router_ = nullptr;
    PageRegistry* registry_ = nullptr;
    CustomLcdDisplay* display_ = nullptr;
    SemaphoreHandle_t wake_ = nullptr;
    TaskHandle_t task_ = nullptr;
    std::atomic<bool> refreshing_{false};

    // 状态（mutex_ 保护）
    std::string state_ = "等待首次轮询";
    std::string last_error_;
    std::string base_url_;
    long long cursor_ = 0;
    bool enabled_ = false;
    bool configured_ = false;
    int accepted_total_ = 0;
    int skipped_total_ = 0;
    int overwritten_ = 0;
};

}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_PARENT_BOARD_CLIENT_H
