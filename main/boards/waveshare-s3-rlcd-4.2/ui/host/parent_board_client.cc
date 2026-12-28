// 家长留言板设备客户端实现（架构与契约见 parent_board_client.h）。
#include "ui/host/parent_board_client.h"

#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <cJSON.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "application.h"             // 语音会话/推流音乐让路
#include "custom_lcd_display.h"      // NotifyUserActivity
#include "ui/apps/home_page.h"       // HomePage::InvalidateData 即时刷新
#include "ui/apps/memo_model.h"      // kMaxItems / kMaxContentBytes
#include "ui/apps/webcfg_model.h"    // 文本 key 读取（parent.*）
#include "ui/framework/page.h"
#include "ui/framework/page_registry.h"
#include "ui/framework/services.h"
#include "ui/framework/ui_router.h"
#include "ui/host/device_services.h"  // DeviceSettings / DeviceMemo / LogHeapProbe

#define TAG "ParentBoard"

namespace rlcd_ui {
namespace host {
namespace {

constexpr UBaseType_t kTaskPriority = 2;
constexpr uint32_t kTaskStackBytes = 8192;  // 与 qweather（TLS+cJSON 链）同档
constexpr uint32_t kNetworkRetryMs = 30u * 1000u;
constexpr double kMaxSeqValue = 9007199254740991.0;  // 2^53-1，JSON 安全整数

bool JsonNumberToSeq(const cJSON* item, long long* out) {
    if (item == nullptr || !cJSON_IsNumber(item)) {
        return false;
    }
    const double v = item->valuedouble;
    if (!(v > 0.0) || v > kMaxSeqValue || static_cast<double>(static_cast<long long>(v)) != v) {
        return false;
    }
    *out = static_cast<long long>(v);
    return true;
}

}  // namespace

ParentBoardClient& ParentBoardClient::Instance() {
    static ParentBoardClient instance;
    return instance;
}

ParentBoardClient::ParentBoardClient() {
    wake_ = xSemaphoreCreateBinary();
    if (wake_ == nullptr) {
        ESP_LOGE(TAG, "信号量创建失败，家长留言轮询不可用");
        return;
    }
    if (xTaskCreate(TaskMain, "parent_board", kTaskStackBytes, this, kTaskPriority, &task_) !=
        pdPASS) {
        ESP_LOGE(TAG, "后台任务创建失败，家长留言轮询不可用");
        task_ = nullptr;
    }
}

void ParentBoardClient::BindUi(UiRouter* router, PageRegistry* registry,
                               CustomLcdDisplay* display) {
    std::lock_guard<std::mutex> lock(mutex_);
    router_ = router;
    registry_ = registry;
    display_ = display;
}

void ParentBoardClient::RequestRefresh() {
    if (wake_ != nullptr) {
        xSemaphoreGive(wake_);
    }
}

ParentBoardClient::Config ParentBoardClient::LoadConfig() {
    Config cfg;
    SettingsStore* store = DeviceSettings();
    if (store == nullptr) {
        return cfg;
    }
    cfg.enabled = WebConfigModel::GetTextValue(store, ParentBoardModel::kWebKeyEnabled) == "1";
    const std::string raw_url = WebConfigModel::GetTextValue(store, ParentBoardModel::kWebKeyUrl);
    const std::string raw_token =
        WebConfigModel::GetTextValue(store, ParentBoardModel::kWebKeyToken);
    if (!raw_url.empty()) {
        std::string normalized;
        std::string reason;
        if (ParentBoardModel::NormalizeBaseUrl(raw_url, &normalized, &reason)) {
            cfg.base_url = normalized;
        }
    }
    if (ParentBoardModel::ValidateToken(raw_token)) {
        cfg.token = raw_token;
    }
    const std::string raw_cursor =
        store->GetString(ParentBoardModel::kStoreNs, ParentBoardModel::kNvsKeyCursor, "");
    if (!ParentBoardModel::ParseCursor(raw_cursor, &cfg.cursor)) {
        cfg.cursor = 0;  // 脏游标按 0 处理；幂等由服务端返回窗口保证
    }
    cfg.configured = !cfg.base_url.empty() && !cfg.token.empty();
    return cfg;
}

bool ParentBoardClient::Fetch(const Config& cfg, std::string* body, std::string* error) {
    const std::string url = ParentBoardModel::BuildMessagesUrl(cfg.base_url, cfg.cursor);
    esp_http_client_config_t http_cfg = {};
    http_cfg.url = url.c_str();
    http_cfg.timeout_ms = ParentBoardModel::kHttpTimeoutMs;
    http_cfg.buffer_size = 2048;
    http_cfg.crt_bundle_attach = esp_crt_bundle_attach;  // HTTPS 证书链（http 忽略）
    esp_http_client_handle_t client = esp_http_client_init(&http_cfg);
    if (client == nullptr) {
        *error = "HTTP 客户端初始化失败";
        return false;
    }
    const std::string auth = "Bearer " + cfg.token;
    esp_http_client_set_header(client, "Authorization", auth.c_str());
    esp_http_client_set_header(client, "Accept", "application/json");
    esp_http_client_set_header(client, "User-Agent", "inkslate-parent/1.0");
    bool ok = false;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        const int content_length = esp_http_client_fetch_headers(client);
        if (content_length >= 0) {
            const int status = esp_http_client_get_status_code(client);
            if (status == 200) {
                std::string raw;
                char buf[512];
                int n = 0;
                bool read_error = false;
                bool oversize = false;
                while ((n = esp_http_client_read(client, buf, static_cast<int>(sizeof(buf)))) >
                       0) {
                    if (raw.size() + static_cast<size_t>(n) >
                        ParentBoardModel::kMaxResponseBytes) {
                        oversize = true;
                        break;
                    }
                    raw.append(buf, static_cast<size_t>(n));
                }
                if (n < 0) {
                    read_error = true;
                }
                if (!read_error && !oversize && content_length > 0 &&
                    raw.size() != static_cast<size_t>(content_length)) {
                    read_error = true;  // 截断/协议异常，不当作成功响应
                }
                if (read_error || oversize || raw.empty()) {
                    *error = oversize ? "响应超限(>16KiB)"
                                       : (read_error ? "响应读取错误/截断" : "空响应");
                } else {
                    *body = std::move(raw);
                    ok = true;
                }
            } else {
                *error = "HTTP " + std::to_string(status);
            }
        } else {
            *error = "响应头读取失败";
        }
    } else {
        *error = "网络/TLS 连接失败";
    }
    esp_http_client_cleanup(client);
    return ok;
}

void ParentBoardClient::SaveCursor(long long cursor) {
    if (DeviceSettings() == nullptr) {
        return;
    }
    DeviceSettings()->SetString(ParentBoardModel::kStoreNs, ParentBoardModel::kNvsKeyCursor,
                                std::to_string(cursor));
}

bool ParentBoardClient::ApplyResponse(const std::string& body, const Config& cfg,
                                      std::string* error, int* accepted, int* skipped,
                                      int* overwritten, long long* new_cursor, bool* changed) {
    *accepted = 0;
    *skipped = 0;
    *overwritten = 0;
    *new_cursor = cfg.cursor;
    *changed = false;
    cJSON* root = cJSON_Parse(body.c_str());
    if (root == nullptr || !cJSON_IsObject(root)) {
        if (root != nullptr) {
            cJSON_Delete(root);
        }
        *error = "JSON 解析失败";
        return false;
    }
    const cJSON* ok_item = cJSON_GetObjectItemCaseSensitive(root, "ok");
    if (!cJSON_IsTrue(ok_item)) {
        cJSON_Delete(root);
        *error = "中转返回 ok=false";
        return false;
    }
    long long latest = 0;
    const cJSON* latest_item = cJSON_GetObjectItemCaseSensitive(root, "latest");
    if (latest_item != nullptr) {
        if (!JsonNumberToSeq(latest_item, &latest)) {
            if (cJSON_IsNumber(latest_item) && latest_item->valuedouble == 0.0) {
                latest = 0;  // 尚无留言：latest=0 合法
            } else {
                cJSON_Delete(root);
                *error = "latest 字段无效";
                return false;
            }
        }
    }
    const cJSON* msg_arr = cJSON_GetObjectItemCaseSensitive(root, "messages");
    if (msg_arr == nullptr || !cJSON_IsArray(msg_arr)) {
        cJSON_Delete(root);
        *error = "messages 字段缺失/非数组";
        return false;
    }
    std::vector<ParentBoardModel::ParentMessage> messages;
    const int count = cJSON_GetArraySize(msg_arr);
    for (int i = 0; i < count; ++i) {
        const cJSON* el = cJSON_GetArrayItem(msg_arr, i);
        if (!cJSON_IsObject(el)) {
            continue;
        }
        const cJSON* seq_item = cJSON_GetObjectItemCaseSensitive(el, "seq");
        long long seq = 0;
        if (!JsonNumberToSeq(seq_item, &seq)) {
            continue;  // 坏条目按 seq 缺失丢弃；不能安全跳过未知 seq
        }
        const cJSON* content_item = cJSON_GetObjectItemCaseSensitive(el, "content");
        const std::string content =
            (cJSON_IsString(content_item) && content_item->valuestring != nullptr)
                ? content_item->valuestring
                : "";
        messages.push_back(ParentBoardModel::ParentMessage{seq, content});
    }
    cJSON_Delete(root);

    MemoStore* memo = DeviceMemo();
    if (memo == nullptr || !memo->Ready()) {
        *error = "备忘存储未就绪";
        return false;
    }
    const std::vector<MemoItem> items = memo->List();
    const size_t free_slots =
        items.size() < MemoModel::kMaxItems ? MemoModel::kMaxItems - items.size() : 0;
    const ParentBoardModel::IngestPlan plan =
        ParentBoardModel::PlanIngest(std::move(messages), cfg.cursor, free_slots, latest);
    long long cur = cfg.cursor;
    int added = 0;
    int replaced = 0;
    for (const auto& msg : plan.accepted) {
        MemoItem evicted;  // 空 content = 未发生覆盖（有效备忘内容必非空）
        // 策略 A（满 8 覆盖旧留言堆栈）在 MemoStore 内原子完成；失败不推进游标。
        if (!memo->AddParentMessage(msg.content, &evicted)) {
            SaveCursor(cur);
            *accepted = added;
            *skipped = 0;
            *overwritten = replaced;
            *new_cursor = cur;
            *changed = added > 0;
            *error = "写入备忘失败（存储异常）";
            return false;
        }
        if (!evicted.content.empty()) {
            ++replaced;
        }
        cur = msg.seq;
        ++added;
    }
    if (added == static_cast<int>(plan.accepted.size())) {
        cur = plan.next_cursor;  // 合法项全部写入（或无需写入）：含跳过无效/推进 latest
        *skipped = static_cast<int>(plan.skipped_invalid);
    }
    if (cur != cfg.cursor) {
        SaveCursor(cur);
    }
    *accepted = added;
    *overwritten = replaced;
    *new_cursor = cur;
    *changed = added > 0;
    if (added > 0 || plan.skipped_invalid > 0 || replaced > 0) {
        // 日志只记计数/游标，不记留言正文
        ESP_LOGI(TAG, "家长留言拉取：accepted=%d overwritten=%d skipped=%u cursor=%lld",
                 added, replaced, static_cast<unsigned>(plan.skipped_invalid), cur);
    }
    return true;
}

void ParentBoardClient::NotifyHomeChanged() {
    UiRouter* router = nullptr;
    PageRegistry* registry = nullptr;
    CustomLcdDisplay* display = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        router = router_;
        registry = registry_;
        display = display_;
    }
    if (display != nullptr) {
        display->NotifyUserActivity();
    }
    if (router != nullptr && registry != nullptr) {
        Page* page = registry->Find(HomePage::kPageId);
        if (page != nullptr) {
            auto* home = static_cast<HomePage*>(page);
            router->PostTask([home] { home->InvalidateData(); });
        }
    }
}

void ParentBoardClient::SetState(bool enabled, bool configured, const std::string& base_url,
                                 long long cursor, const std::string& state,
                                 const std::string& error, int accepted, int skipped,
                                 int overwritten) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = enabled;
    configured_ = configured;
    base_url_ = base_url;
    cursor_ = cursor;
    state_ = state;
    last_error_ = error;
    accepted_total_ += accepted;
    skipped_total_ += skipped;
    overwritten_ = overwritten;
}

void ParentBoardClient::TaskMain(void* arg) {
    auto* self = static_cast<ParentBoardClient*>(arg);
    uint32_t wait_ms = ParentBoardModel::kInitialDelayMs;  // 开机错峰，避开激活/TLS burst
    int failures = 0;
    for (;;) {
        if (self->wake_ != nullptr) {
            xSemaphoreTake(self->wake_, pdMS_TO_TICKS(wait_ms));
        } else {
            vTaskDelay(pdMS_TO_TICKS(wait_ms));
        }
        Config cfg = self->LoadConfig();
        if (!cfg.enabled) {
            failures = 0;
            self->SetState(cfg.enabled, cfg.configured, cfg.base_url, cfg.cursor, "已关闭", "",
                           0, 0, 0);
            wait_ms = ParentBoardModel::kPollIntervalMs;
            continue;
        }
        if (!cfg.configured) {
            failures = 0;
            self->SetState(cfg.enabled, cfg.configured, cfg.base_url, cfg.cursor,
                           "未配置（需 parent.url 与 parent.token）", "", 0, 0, 0);
            wait_ms = ParentBoardModel::kPollIntervalMs;
            continue;
        }
        // 语音会话/推流音乐/启动配网期让路（与 QWeatherClient 同款避让纪律）
        const DeviceState ds = Application::GetInstance().GetDeviceState();
        if (ds == kDeviceStateConnecting || ds == kDeviceStateListening ||
            ds == kDeviceStateSpeaking || Application::GetInstance().IsMusicPlaying()) {
            self->SetState(cfg.enabled, cfg.configured, cfg.base_url, cfg.cursor,
                           "语音/音乐中，推迟", "", 0, 0, 0);
            wait_ms = ParentBoardModel::kAudioDeferMs;
            continue;
        }
        if (ds == kDeviceStateStarting || ds == kDeviceStateWifiConfiguring ||
            ds == kDeviceStateUnknown) {
            self->SetState(cfg.enabled, cfg.configured, cfg.base_url, cfg.cursor,
                           "等待启动/网络就绪", "", 0, 0, 0);
            wait_ms = kNetworkRetryMs;
            continue;
        }

        self->refreshing_ = true;
        LogHeapProbe("parent_fetch_begin");
        std::string body;
        std::string error;
        bool ok = self->Fetch(cfg, &body, &error);
        int accepted = 0;
        int skipped = 0;
        int overwritten = 0;
        long long new_cursor = cfg.cursor;
        bool changed = false;
        if (ok) {
            ok = self->ApplyResponse(body, cfg, &error, &accepted, &skipped, &overwritten,
                                     &new_cursor, &changed);
        }
        LogHeapProbe("parent_fetch_end");
        self->refreshing_ = false;
        if (ok) {
            failures = 0;
            const std::string state =
                overwritten > 0 ? "正常（已覆盖旧留言）" : "正常";
            self->SetState(cfg.enabled, cfg.configured, cfg.base_url, new_cursor, state, "",
                           accepted, skipped, overwritten);
            wait_ms = ParentBoardModel::NextDelayMs(true, 0);
        } else {
            ++failures;
            self->SetState(cfg.enabled, cfg.configured, cfg.base_url, new_cursor, "拉取失败",
                           error, accepted, skipped, overwritten);
            wait_ms = ParentBoardModel::NextDelayMs(false, failures);
            ESP_LOGW(TAG, "家长留言拉取失败：%s（%lu 秒后重试）", error.c_str(),
                     static_cast<unsigned long>(wait_ms / 1000));
        }
        if (changed) {
            self->NotifyHomeChanged();
        }
    }
}

std::string ParentBoardClient::StatusText() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string out = "家长留言板: " + state_ + "（";
    out += enabled_ ? "已启用" : "已关闭";
    out += "，";
    out += configured_ ? "已配置" : "未配置";
    out += "）";
    if (!base_url_.empty()) {
        out += " 中转=" + base_url_;
    }
    out += " 游标=" + std::to_string(cursor_);
    out += " 累计接收=" + std::to_string(accepted_total_);
    out += " 跳过无效=" + std::to_string(skipped_total_);
    out += " 覆盖旧留言=" + std::to_string(overwritten_);
    if (!last_error_.empty()) {
        out += " 最近错误=" + last_error_;
    }
    return out;
}

}  // namespace host
}  // namespace rlcd_ui
