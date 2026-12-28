// 设置页实现（工单 07）。布局/键位/生效路径契约见 settings_page.h 头注释。
// 工单 47 R0 试点页：全文本换 GNU Unifont 16 子集 1bpp 字体 font_uni16_set
// （ASCII+增补+设置页 CJK 闭集 114 字；47 R3 B6 起缺字回退链收尾 NULL——lv_font.c
// 回退链源码核实；assets/unifont/README.md 许可与来源）。行高栅格规则（票 47
// 决策 d）：16px 交换 label h=16、y+2 保墨迹中心（PuHui line20/base5 墨迹中心
// ≈ y+10 vs Unifont line16/base0 ≈ y+8）。
#include "ui/apps/settings_page.h"

#include <cstdio>
#include <cstring>
#include <ctime>

#include "ui/apps/webcfg_page.h"  // textcfg 动作跳转目标（工单 08）

LV_FONT_DECLARE(font_uni16_global);  // 工单 47 R1：闭集资产退役，换全局 3500 资产

namespace rlcd_ui {
namespace {

constexpr int kRowTop = 52;    // 列表首行 y（工单 46：让位反色状态栏 + 标题行）
constexpr int kRowPitch = 27;  // 行距（行高 26）
constexpr int kRowX = 30;
constexpr int kRowW = 340;

int IndexOfKey(const char* key) {
    for (size_t i = 0; i < SettingsModel::kEntryCount; ++i) {
        if (std::strcmp(SettingsModel::kEntries[i].key, key) == 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

}  // namespace

void SettingsPage::Build(lv_obj_t* parent) {
    root_ = lv_obj_create(parent);
    lv_obj_set_size(root_, 400, 300);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    title_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(title_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(title_label_, lv_color_white(), 0);
    lv_obj_set_pos(title_label_, 30, 30);  // 工单 46 让位 + 47 R0 行高栅格 y+2
    lv_label_set_text(title_label_, "设置");

    // 标题右侧时钟：时区/小时制修改的即时可视反馈（1Hz OnRedraw 刷新，变化才写）。
    // 工单 46：保留本页专属时钟——它反映 hour_format(12/24) 设置，是工单 07 的即时
    // 反馈面（chrome 状态栏左区恒 24h，两者互补：栏=绝对时间基准，此处=用户小时制）。
    clock_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(clock_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(clock_label_, lv_color_white(), 0);
    lv_obj_set_size(clock_label_, 120, 16);
    lv_obj_set_pos(clock_label_, 270, 30);
    lv_obj_set_style_text_align(clock_label_, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_text(clock_label_, "");

    // 列表行：行容器（反白整体切换）+ 名称/值两 label（值右对齐）
    for (int i = 0; i < kRows; ++i) {
        lv_obj_t* row = lv_obj_create(root_);
        lv_obj_set_size(row, kRowW, 26);
        lv_obj_set_pos(row, kRowX, kRowTop + kRowPitch * i);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_radius(row, 4, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        row_objs_[i] = row;

        lv_obj_t* name = lv_label_create(row);
        lv_obj_set_style_text_font(name, &font_uni16_global, 0);
        lv_obj_set_style_text_color(name, lv_color_white(), 0);
        lv_obj_set_size(name, 170, 16);
        lv_obj_set_pos(name, 8, 4);
        lv_label_set_long_mode(name, LV_LABEL_LONG_CLIP);
        row_names_[i] = name;

        lv_obj_t* value = lv_label_create(row);
        lv_obj_set_style_text_font(value, &font_uni16_global, 0);
        lv_obj_set_style_text_color(value, lv_color_white(), 0);
        lv_obj_set_size(value, 150, 16);
        lv_obj_set_pos(value, 182, 4);
        lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(value, LV_LABEL_LONG_CLIP);
        row_values_[i] = value;
    }

    status_label_ = lv_label_create(root_);
    lv_obj_set_style_text_font(status_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(status_label_, lv_color_white(), 0);
    lv_obj_set_size(status_label_, 380, 16);
    lv_obj_set_pos(status_label_, 10, 246);  // 工单 46 下移 + 47 R0 行高栅格
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_CLIP);
    lv_label_set_text(status_label_, " ");

    // 工单 46：底部键位提示行由 PageChrome 承载（随列表/编辑/信息态切换文案）。

    // 信息视图（系统信息/版本）：整屏覆盖，进入条目时才显示
    info_root_ = lv_obj_create(root_);
    lv_obj_set_size(info_root_, 400, 300);
    lv_obj_set_pos(info_root_, 0, 0);
    lv_obj_set_style_bg_opa(info_root_, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(info_root_, lv_color_black(), 0);
    lv_obj_set_style_border_width(info_root_, 0, 0);
    lv_obj_set_style_pad_all(info_root_, 0, 0);
    lv_obj_remove_flag(info_root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(info_root_, LV_OBJ_FLAG_HIDDEN);

    info_title_label_ = lv_label_create(info_root_);
    lv_obj_set_style_text_font(info_title_label_, &font_uni16_global, 0);
    lv_obj_set_style_text_color(info_title_label_, lv_color_white(), 0);
    lv_obj_set_pos(info_title_label_, 30, 32);  // 工单 46 让位 + 47 R0 行高栅格 y+2
    lv_label_set_text(info_title_label_, "");

    for (int i = 0; i < kInfoLines; ++i) {
        lv_obj_t* line = lv_label_create(info_root_);
        lv_obj_set_style_text_font(line, &font_uni16_global, 0);
        lv_obj_set_style_text_color(line, lv_color_white(), 0);
        lv_obj_set_size(line, 360, 16);
        lv_obj_set_pos(line, 20, 58 + 26 * i);  // 工单 46 下移 + 47 R0 行高栅格
        lv_label_set_long_mode(line, LV_LABEL_LONG_CLIP);
        lv_label_set_text(line, "");
        info_line_labels_[i] = line;
    }

    model_.set_visible_rows(kRows);

    // 工单 46：反色状态栏（默认中区=温湿度）+ 5×7 提示行（最后构建盖在内容/信息视图上）
    chrome_.Build(root_, kPageId, kSemList);
}

void SettingsPage::OnEnter() {
    if (root_ == nullptr) {
        return;  // 框架保证 Build 先于 OnEnter；防御式判空
    }
    // 重进页面：退出残留的编辑/信息态（外部可能已经 MCP/串口改过值，
    // ValueText 每次现读存储，无需显式 reload）
    model_.Cancel();
    info_visible_ = false;
    if (info_root_ != nullptr) {
        lv_obj_add_flag(info_root_, LV_OBJ_FLAG_HIDDEN);
    }
    status_text_.clear();
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
    Refresh();
}

void SettingsPage::OnLeave() {
    if (root_ != nullptr) {
        lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
    }
}

// 工单 23 常驻内存预算：销毁对象树（列表/信息两套视图同树级联释放）。
// "变化才写"缓存（时钟文本/列表签名）必须清空——否则重建后 UpdateClockLabel
// 与 1Hz 签名检测跳过写入，新 label 停留在 Build 初始文本。
// 模型编辑态由 OnEnter 的 model_.Cancel() 复位（既有契约），此处不重复。
bool SettingsPage::Destroy() {
    if (root_ != nullptr) {
        lv_obj_delete(root_);
        root_ = nullptr;
    }
    title_label_ = nullptr;
    clock_label_ = nullptr;
    for (int i = 0; i < kRows; ++i) {
        row_objs_[i] = nullptr;
        row_names_[i] = nullptr;
        row_values_[i] = nullptr;
    }
    status_label_ = nullptr;
    info_root_ = nullptr;
    info_title_label_ = nullptr;
    for (int i = 0; i < kInfoLines; ++i) {
        info_line_labels_[i] = nullptr;
    }
    chrome_.Destroy();
    last_clock_text_.clear();
    last_list_sig_.clear();
    return true;
}

bool SettingsPage::OnKey(const KeyEvent& key) {
    if (key.action == KeyAction::kShortPress) {
        switch (model_.state()) {
            case SettingsModel::State::kList:
                if (key.key == Key::kBoot) { model_.Next(); Refresh(); return true; }
                if (key.key == Key::kUser) { model_.Prev(); Refresh(); return true; }
                return false;
            case SettingsModel::State::kEdit:
                if (key.key == Key::kBoot) { model_.Adjust(-1); Refresh(); return true; }
                if (key.key == Key::kUser) { model_.Adjust(+1); Refresh(); return true; }
                return false;
            case SettingsModel::State::kInfo:
            default:
                return true;  // 信息态短按无动作（消费防误解）
        }
    }

    if (key.action == KeyAction::kLongPress) {
        if (key.key == Key::kUser) {
            switch (model_.state()) {
                case SettingsModel::State::kList:
                    if (model_.Enter()) {
                        status_text_.clear();  // 进条目清掉上一条动作提示
                        Refresh();
                    }
                    return true;
                case SettingsModel::State::kEdit:
                    ConfirmEdit();
                    return true;
                case SettingsModel::State::kInfo:
                default:
                    model_.Cancel();  // 信息态 KEY 长按 = 返回列表
                    Refresh();
                    return true;
            }
        }
        if (key.key == Key::kBoot) {
            if (model_.state() == SettingsModel::State::kEdit ||
                model_.state() == SettingsModel::State::kInfo) {
                model_.Cancel();  // 编辑/信息态 BOOT 长按 = 取消返回（优先于全局兜底）
                SetStatus("已取消");
                Refresh();
                return true;
            }
            return false;  // 列表态 → 全局兜底返回上一级（永不迷路）
        }
    }

    // 双击/原始事件不消费：BOOT 双击 → 全局兜底 ToggleChat
    return false;
}

void SettingsPage::OnRedraw() {
    chrome_.Refresh();  // 工单 46：状态栏三区刷新（时间/温湿度/WiFi+电量）
    UpdateClockLabel();
    // 系统信息视图：运行时长等活数据 1Hz 跟随刷新（其余视图静态）
    if (info_visible_ && model_.state() == SettingsModel::State::kInfo &&
        std::strcmp(model_.At(static_cast<size_t>(model_.selected())).key,
                    "sysinfo") == 0) {
        ShowInfoView();
        return;
    }
    // 列表态：外部通道（Web 配置页/MCP/串口）改值后 1Hz 内同步刷新（工单 08）。
    // 签名比较防无谓重绘：文本不变不写 label（1-bit 屏每次写都触发整屏推送）。
    if (!info_visible_ && model_.state() != SettingsModel::State::kInfo &&
        ListSignature() != last_list_sig_) {
        RefreshList();
    }
}

// ---------- 刷新 ----------

void SettingsPage::Refresh() {
    if (root_ == nullptr) {
        return;
    }
    if (model_.state() == SettingsModel::State::kInfo) {
        ShowInfoView();
        return;
    }
    HideInfoView();
    RefreshList();
    RefreshHints();
}

void SettingsPage::RefreshList() {
    char buf[160];
    const bool editing = model_.state() == SettingsModel::State::kEdit;
    const int start = model_.window_start();

    for (int i = 0; i < kRows; ++i) {
        const int index = start + i;
        lv_obj_t* row = row_objs_[i];
        if (row == nullptr) continue;
        if (index >= static_cast<int>(model_.count())) {
            lv_label_set_text(row_names_[i], "");
            lv_label_set_text(row_values_[i], "");
            lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
            continue;
        }
        const auto& entry = model_.At(static_cast<size_t>(index));
        const bool sel = (index == model_.selected());
        std::snprintf(buf, sizeof(buf), "%s%s", sel ? ">" : "  ", entry.title);
        lv_label_set_text(row_names_[i], buf);
        // 编辑态的选中行显示候选值（<> 提示可循环/增减），其余显示当前值
        const std::string value =
            (editing && sel) ? "<" + model_.EditValueText() + ">"
                             : model_.ValueText(static_cast<size_t>(index));
        lv_label_set_text(row_values_[i], value.c_str());
        // 选中行反白（1-bit 屏：白底黑字）
        lv_obj_set_style_bg_opa(row, sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row, lv_color_white(), 0);
        lv_obj_set_style_text_color(row_names_[i],
                                    sel ? lv_color_black() : lv_color_white(), 0);
        lv_obj_set_style_text_color(row_values_[i],
                                    sel ? lv_color_black() : lv_color_white(), 0);
    }

    lv_label_set_text(status_label_, status_text_.empty() ? " " : status_text_.c_str());
    UpdateClockLabel();
    last_list_sig_ = ListSignature();  // 外部改值检测基准（OnRedraw 签名比较）
}

// 列表可视内容签名：选中位 + 窗口 + 各行当前值（1Hz 与上次渲染比较，
// 变化才整页刷新——Web/MCP/串口外部改值在 1 秒内上屏，且无变化零重绘）
std::string SettingsPage::ListSignature() const {
    std::string sig = std::to_string(model_.selected()) + "|" +
                      std::to_string(model_.window_start());
    const int start = model_.window_start();
    for (int i = 0; i < kRows; ++i) {
        const int index = start + i;
        if (index >= static_cast<int>(model_.count())) {
            break;
        }
        sig += "|";
        sig += model_.ValueText(static_cast<size_t>(index));
    }
    return sig;
}

void SettingsPage::RefreshHints() {
    // 工单 46/54：提示行 + 文字牌语义随状态切换（单一事实源，SetKeySemantics）
    chrome_.SetKeySemantics(kPageId,
                            model_.state() == SettingsModel::State::kEdit ? kSemEdit
                                                                        : kSemList);
}

void SettingsPage::ShowInfoView() {
    if (info_root_ == nullptr) return;
    const auto& entry = model_.At(static_cast<size_t>(model_.selected()));
    info_title_ = entry.title;
    lv_label_set_text(info_title_label_, info_title_.c_str());

    // 组装行内容（快照活数据 / 静态引导文案）
    for (int i = 0; i < kInfoLines; ++i) info_lines_[i].clear();
    char buf[160];
    if (std::strcmp(entry.key, "sysinfo") == 0) {
        if (ctx_.system != nullptr) {
            const SystemInfoSnapshot s = ctx_.system->GetSystemInfo();
            std::snprintf(buf, sizeof(buf), "CPU %uMHz  运行 %uh%02umin",
                          static_cast<unsigned>(s.cpu_freq_mhz),
                          static_cast<unsigned>(s.uptime_seconds / 3600),
                          static_cast<unsigned>((s.uptime_seconds % 3600) / 60));
            info_lines_[0] = buf;
            const int heap_pct = s.heap_total_kb > 0
                                     ? static_cast<int>(s.heap_used_kb * 100 / s.heap_total_kb)
                                     : 0;
            std::snprintf(buf, sizeof(buf), "SRAM %d/%dKB (%d%%)",
                          static_cast<int>(s.heap_used_kb),
                          static_cast<int>(s.heap_total_kb), heap_pct);
            info_lines_[1] = buf;
            const int psram_pct = s.psram_total_kb > 0
                                      ? static_cast<int>(s.psram_used_kb * 100 / s.psram_total_kb)
                                      : 0;
            std::snprintf(buf, sizeof(buf), "PSRAM %d/%dKB (%d%%)",
                          static_cast<int>(s.psram_used_kb),
                          static_cast<int>(s.psram_total_kb), psram_pct);
            info_lines_[2] = buf;
            if (s.battery_percent >= 0) {
                std::snprintf(buf, sizeof(buf), "电池 %d%% (%s)", s.battery_percent,
                              s.battery_charging ? "充电中" : "放电中");
            } else {
                std::snprintf(buf, sizeof(buf), "电池 未知");
            }
            info_lines_[3] = buf;
            info_lines_[4] = "WiFi " + s.wifi_status;
        } else {
            info_lines_[0] = "系统服务不可用";
        }
    } else if (std::strcmp(entry.key, "version") == 0) {
        std::string ver = "未知";
        if (ctx_.system != nullptr) {
            const SystemInfoSnapshot s = ctx_.system->GetSystemInfo();
            if (!s.firmware_version.empty()) ver = s.firmware_version;
        }
        info_lines_[0] = "固件版本 v" + ver;
        info_lines_[1] = "Waveshare ESP32-S3-RLCD-4.2";
        info_lines_[2] = "400x300 1-bit 反射屏";
        info_lines_[3] = "xiaozhi-esp32 fork (MITNC-1.0)";
    }

    for (int i = 0; i < kInfoLines; ++i) {
        lv_label_set_text(info_line_labels_[i],
                          info_lines_[i].empty() ? " " : info_lines_[i].c_str());
    }
    info_visible_ = true;
    lv_obj_remove_flag(info_root_, LV_OBJ_FLAG_HIDDEN);
    chrome_.SetKeySemantics(kPageId, kSemInfo);  // 工单 46/54：信息态语义（牌=LIST）
}

void SettingsPage::HideInfoView() {
    if (info_root_ != nullptr && info_visible_) {
        lv_obj_add_flag(info_root_, LV_OBJ_FLAG_HIDDEN);
    }
    info_visible_ = false;
}

void SettingsPage::SetStatus(const std::string& text) {
    status_text_ = text;
    if (status_label_ != nullptr) {
        lv_label_set_text(status_label_, status_text_.empty() ? " " : status_text_.c_str());
    }
}

void SettingsPage::UpdateClockLabel() {
    if (clock_label_ == nullptr) return;
    char buf[24];
    buf[0] = '\0';
    if (ctx_.clock != nullptr) {
        struct tm t {};
        if (ctx_.clock->GetLocalTime(&t)) {
            if (model_.GetValueAsString(SettingsModel::kHourFormatKey) == "12") {
                int h12 = t.tm_hour % 12;
                if (h12 == 0) h12 = 12;
                std::snprintf(buf, sizeof(buf), "%2d:%02d%s", h12, t.tm_min,
                              t.tm_hour < 12 ? "AM" : "PM");
            } else {
                std::snprintf(buf, sizeof(buf), "%02d:%02d", t.tm_hour, t.tm_min);
            }
        }
    }
    const std::string text = buf;
    if (text == last_clock_text_) return;  // 文本不变不写 label（避免无谓整屏刷新）
    last_clock_text_ = text;
    lv_label_set_text(clock_label_, text.c_str());
}

// ---------- 确认 / 动作 ----------

void SettingsPage::ConfirmEdit() {
    const std::string key = model_.EditedKey();
    const std::string value = model_.EditedValue();
    const bool is_action = SettingsModel::IsActionKey(key.c_str());
    if (!model_.Confirm()) {
        SetStatus("保存失败（存储服务不可用）");
        Refresh();
        return;
    }
    if (is_action) {
        ExecuteAction(key, value);
    } else {
        // 即时生效（工单 07 交付物 3）：对比度/排布/时区等由宿主 SystemControl
        // 分发（真机经 PostTask 投递 UI 线程；音量已由模型经 AudioControl 落定）
        if (ctx_.system != nullptr) {
            ctx_.system->ApplySetting(key.c_str());
        }
        const int idx = IndexOfKey(key.c_str());
        const std::string shown =
            idx >= 0 ? model_.ValueText(static_cast<size_t>(idx)) : value;
        const auto* entry = SettingsModel::FindEntry(key.c_str());
        SetStatus(std::string(entry != nullptr ? entry->title : key.c_str()) +
                  "已改为 " + shown);
    }
    Refresh();
}

void SettingsPage::ExecuteAction(const std::string& key, const std::string& value) {
    // 工单 08：设置页"打开 Web 配置"入口——与串口 webcfg on / MCP
    // self.webconfig.open 同一宿主实现（WebConfigControl 服务，不依赖 SystemControl）
    if (key == "textcfg" && value == "open") {
        if (ctx_.webcfg == nullptr) {
            SetStatus("Web 配置服务不可用");
            return;
        }
        std::string message;
        if (ctx_.webcfg->Open(&message)) {
            SetStatus(message.empty() ? "Web 配置已开启" : message);
            if (ctx_.nav != nullptr) {
                ctx_.nav->NavigateTo(WebConfigPage::kPageId);  // 跳 QR 框架页
            }
        } else {
            SetStatus(message.empty() ? "Web 配置开启失败" : message);
        }
        return;
    }
    if (ctx_.system == nullptr) {
        SetStatus("系统服务不可用");
        return;
    }
    if (key == "wifi" && value == "reconfig") {
        ctx_.system->WifiReconfigure();  // 现有热点配网机制（WifiBoard 同款入口）
        SetStatus("配网热点已开启，请用手机连接");
    } else if (key == "wifi" && value == "disconnect") {
        ctx_.system->WifiDisconnect();  // 停连接不删凭据
        SetStatus("WiFi 已断开（凭据保留）");
    } else if (key == "sdcard" && value == "remount") {
        std::string message;
        ctx_.system->RemountSdcard(&message);  // 成功/失败（含无卡）都回屏显文案
        SetStatus(message);
    } else {
        SetStatus("未知动作");
    }
}

}  // namespace rlcd_ui
