// Web 配置页纯逻辑实现（工单 08）。契约见 webcfg_model.h 头注释。
#include "ui/apps/webcfg_model.h"

#include <cstring>

#include "ui/apps/parent_board_model.h"  // 家长留言板 URL/令牌校验（三通道同一闸门）

#include "ui/apps/settings_model.h"  // 值类 key 分类的单一事实来源（同一校验路径）
#include "ui/apps/weather_model.h"   // 工单 60 S-06：和风 host 官方域白名单（写入闸）

namespace rlcd_ui {
namespace {

// 去首尾空白（不改动中间内容：SSID/Key 可能含内部空格）
std::string Trim(const std::string& s) {
    size_t begin = 0;
    size_t end = s.size();
    while (begin < end && (s[begin] == ' ' || s[begin] == '\t' || s[begin] == '\r' ||
                           s[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (s[end - 1] == ' ' || s[end - 1] == '\t' ||
                           s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(begin, end - begin);
}

// 文本类配置 key 契约表（工单 11/12 消费同名 ns/key；ui/README §2.12 记录）。
// 与工单 11 已落地实现一致：ns="ui"（设置默认命名空间）+ 点分 key。
// max_len：QWeather Key 通常 ~32 字符、Host ~40；城市名 UTF-8 中文 3 字节/字，
// 64 字节 ≈ 21 个汉字，足够且防呆。
// 注意（工单 12 修正）：NVS key 上限 15 字符（NVS_KEY_NAME_MAX_SIZE-1）。
// "weather.api_host"（16）超限——真机 nvs_set_str 返回 KEY_TOO_LONG，
// Settings::SetString 的 ESP_ERROR_CHECK 会 abort。故 Web/REST key 保持
// "weather.api_host"（配置页 HTML/REST 契约零改动），NVS 落盘 key 用
// "weather.apihost"（15）。消费方一律经 WebConfigModel::Get/SetTextValue
// 以 web_key 访问，物理 key 不外泄。
const WebConfigModel::TextKey kTextKeys[] = {
    // secret=true（工单 60 S-05）：GET 只回掩码形 + configured，原值不出设备。
    {"weather.api_key", "ui", "weather.api_key", 64, true},
    // api_host 属半敏感（官方文档：API Host 本身是身份认证的一部分）——不掩码，
    // 但写入受官方域白名单闸（ weather_model.h IsOfficialWeatherHost），且只对
    // 持会话 token 的请求可见。
    {"weather.api_host", "ui", "weather.apihost", 128, false},
    {"weather.city", "ui", "weather.city", 64, false},
    {"clock.city1", "ui", "clock.city1", 64, false},
    {"clock.city2", "ui", "clock.city2", 64, false},
    {"clock.city3", "ui", "clock.city3", 64, false},
    // 家长留言板（ns="parent" 独立命名空间；token 秘密类，只回掩码）：
    //   parent.url     中转基址（归一化落盘：scheme/host 小写、去尾 '/'）
    //   parent.token   设备轮询令牌（8..64 可打印 ASCII）
    //   parent.enabled "1"/"0"（空=关闭）
    {"parent.url", "parent", "url", 160, false},
    {"parent.token", "parent", "token", 64, true},
    {"parent.enabled", "parent", "enabled", 1, false},
};

constexpr size_t kTextKeyCount = sizeof(kTextKeys) / sizeof(kTextKeys[0]);

// QR byte 模式容量（ECC M，ISO/IEC 18004 表 7 摘 v1..v6）——QrGeometryFor 用
// 最小可容版本，与 lv_qrcode 的 qrcodegen_getMinFitVersion(Ecc_MEDIUM, len) 同判据。
// v6 上限 134B 远超本设备 URL 包络（≤42B），扩表需求出现即说明 URL 设计跑偏。
constexpr int kQrByteCapM[] = {14, 26, 42, 62, 84, 106};
// 同版本各 ECC 档 byte 容量（boostEcl：版本不变前提下 H→Q→M 取第一个装得下的），
// 仅用于 ecc_boost 诊断字段（矩阵正确性由 sim/tests/verify_qr.py 独立基准核）。
constexpr int kQrByteCapH[] = {7, 14, 24, 34, 44, 58};
constexpr int kQrByteCapQ[] = {11, 20, 32, 46, 60, 74};

}  // namespace

std::string WebConfigModel::BuildUrl(const std::string& ip, uint16_t port) {
    const std::string trimmed = Trim(ip);
    if (trimmed.empty()) {
        return "";
    }
    std::string url = "http://" + trimmed + "/";
    if (port != 80) {
        url = "http://" + trimmed + ":" + std::to_string(port) + "/";
    }
    return url;
}

// ---------- 会话 token（工单 60 S-07） ----------

std::string WebConfigModel::BuildScanUrl(const std::string& base_url, const std::string& token) {
    if (base_url.empty()) {
        return "";  // 未连 WiFi：无地址可扫（页面显示"URL 不可用"）
    }
    if (!IsTokenWellFormed(token)) {
        return base_url;  // 降级窗口：裸地址（/api/* 全拒，页面据 403 提示重新扫码）
    }
    // base_url 形如 "http://ip/" 或 "http://ip:port/"（恒以 '/' 结尾）→ 直接接 query
    const bool has_query = base_url.find('?') != std::string::npos;
    return base_url + (has_query ? "&t=" : "?t=") + token;
}

bool WebConfigModel::IsTokenWellFormed(const std::string& token) {
    if (token.size() != kTokenHexChars) {
        return false;
    }
    for (const char c : token) {
        const bool hex_lower = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!hex_lower) {
            return false;  // 大写/非 hex 一律不合法（生成侧只产小写，收紧判据）
        }
    }
    return true;
}

bool WebConfigModel::TokensEqual(const std::string& expected, const std::string& presented) {
    if (expected.empty()) {
        return false;  // 空 token 永不放行（纵深防御：调用方漏判空也不会开门）
    }
    if (expected.size() != presented.size()) {
        return false;  // 长度不等即拒（长度本身非秘密：token 恒 kTokenHexChars）
    }
    unsigned diff = 0;
    for (size_t i = 0; i < expected.size(); ++i) {
        diff |= static_cast<unsigned>(static_cast<unsigned char>(expected[i]) ^
                                      static_cast<unsigned char>(presented[i]));
    }
    return diff == 0;  // 无短路：逐字符恒定时间比较
}

// ---------- 秘密类掩码（工单 60 S-05） ----------

bool WebConfigModel::IsSecretTextKey(const char* web_key) {
    const TextKey* tk = FindTextKey(web_key);
    return tk != nullptr && tk->secret;
}

std::string WebConfigModel::MaskSecret(const std::string& value) {
    if (value.empty()) {
        return "";  // 未配置：空串（configured=false 由端点另给，不以 "***" 冒充已配置）
    }
    if (value.size() <= kSecretVisiblePrefix) {
        return kSecretMaskTail;  // 短值全掩（前缀就会泄露全部内容）
    }
    return value.substr(0, kSecretVisiblePrefix) + kSecretMaskTail;
}

bool WebConfigModel::LooksMasked(const std::string& value) {
    const std::string tail = kSecretMaskTail;
    return value.size() >= tail.size() &&
           value.compare(value.size() - tail.size(), tail.size(), tail) == 0;
}

// ---------- QR 几何形态（工单 60：token URL 版本/模块/静区包络断言） ----------

WebConfigModel::QrGeometry WebConfigModel::QrGeometryFor(size_t url_bytes, int canvas_px,
                                                         int ring_px) {
    QrGeometry geo;
    const int cap_count = static_cast<int>(sizeof(kQrByteCapM) / sizeof(kQrByteCapM[0]));
    const int n = static_cast<int>(url_bytes);
    int version = 0;
    for (int i = 0; i < cap_count; ++i) {
        if (kQrByteCapM[i] >= n) {
            version = i + 1;  // 最小可容版本（ECC M 判据，同 qrcodegen_getMinFitVersion）
            break;
        }
    }
    if (version == 0) {
        return geo;  // 超容量表：全 0（调用方断言"不该发生"）
    }
    geo.version = version;
    geo.grid = version * 4 + 17;
    // boostEcl：同版本下 H→Q→M 取第一个装得下的（镜像 lv_qrcode/qrcodegen 行为）
    const int idx = version - 1;
    geo.ecc_boost = (kQrByteCapH[idx] >= n) ? 3 : ((kQrByteCapQ[idx] >= n) ? 2 : 1);
    if (canvas_px > 0 && geo.grid > 0) {
        geo.module_px = canvas_px / geo.grid;          // 整数除法：模块恒整数像素
        const int scaled = geo.module_px * geo.grid;
        geo.margin_px = (canvas_px - scaled) / 2;      // 余量居中（画布内留白）
    }
    if (geo.module_px > 0) {
        // 静区 = 白底环 + 画布内余量（lv_qrcode 未画满画布时该余量是亮色）
        geo.quiet_modules = (ring_px + geo.margin_px) / geo.module_px;
    }
    return geo;
}

bool WebConfigModel::Open(uint32_t now_ms) {
    return Open(now_ms, "");  // 降级窗口：空 token = /api/* 全拒
}

bool WebConfigModel::Open(uint32_t now_ms, const std::string& token) {
    running_ = true;
    last_request_ms_ = now_ms;
    request_count_ = 0;
    // 形态不合法（含空）→ 记空 token：服务仍开（页面/静态 HTML 可达），但闸门全拒。
    session_token_ = IsTokenWellFormed(token) ? token : std::string();
    return true;
}

bool WebConfigModel::Authorize(const std::string& presented_token) const {
    if (!running_ || session_token_.empty()) {
        return false;  // 窗口外（未开/已关/空闲超时）或降级窗口 → 一律拒
    }
    return TokensEqual(session_token_, presented_token);
}

void WebConfigModel::NotifyRequest(uint32_t now_ms) {
    if (!running_) {
        return;
    }
    last_request_ms_ = now_ms;
    ++request_count_;
}

bool WebConfigModel::Tick(uint32_t now_ms) {
    if (!running_) {
        return false;
    }
    // 无符号减法：uint32 回绕时差值依旧正确（~49.7 天周期内至多误判一次）
    const uint32_t elapsed = now_ms - last_request_ms_;
    if (elapsed < kIdleTimeoutMs) {
        return false;
    }
    Close();  // 超时 = 窗口结束：token 同步失效（工单 60：生命周期=服务窗口）
    return true;
}

void WebConfigModel::Close() {
    running_ = false;
    session_token_.clear();  // 工单 60：token 不跨窗口存活（重开必换新）
}

uint32_t WebConfigModel::IdleRemainingMs(uint32_t now_ms) const {
    if (!running_) {
        return 0;
    }
    const uint32_t elapsed = now_ms - last_request_ms_;
    return elapsed >= kIdleTimeoutMs ? 0 : kIdleTimeoutMs - elapsed;
}

// ---------- 配置项 → 命令分发的映射表 ----------

const WebConfigModel::TextKey* WebConfigModel::FindTextKey(const char* web_key) {
    if (web_key == nullptr || web_key[0] == '\0') {
        return nullptr;
    }
    for (size_t i = 0; i < kTextKeyCount; ++i) {
        if (std::strcmp(kTextKeys[i].web_key, web_key) == 0) {
            return &kTextKeys[i];
        }
    }
    return nullptr;
}

std::string WebConfigModel::TextKeysList() {
    std::string keys;
    for (size_t i = 0; i < kTextKeyCount; ++i) {
        if (!keys.empty()) {
            keys += ", ";
        }
        keys += kTextKeys[i].web_key;
    }
    return keys;
}

WebConfigModel::KeyKind WebConfigModel::ClassifyKey(const char* web_key) {
    if (web_key == nullptr || web_key[0] == '\0') {
        return KeyKind::kUnknown;
    }
    if (FindTextKey(web_key) != nullptr) {
        return KeyKind::kText;
    }
    if (std::strcmp(web_key, "wifi.ssid") == 0 || std::strcmp(web_key, "wifi.password") == 0) {
        return KeyKind::kWifi;
    }
    if (std::strncmp(web_key, "calendar.", 9) == 0) {
        const char* sub = web_key + 9;
        if (std::strcmp(sub, "list") == 0 || std::strcmp(sub, "add") == 0 ||
            std::strcmp(sub, "remove") == 0 || std::strcmp(sub, "clear") == 0) {
            return KeyKind::kCalendar;
        }
        return KeyKind::kUnknown;
    }
    if (std::strcmp(web_key, "system.reboot") == 0) {
        return KeyKind::kReboot;
    }
    // 值类设置 key：与设置页/MCP/串口同一张条目表（单一事实来源，防契约漂移）。
    // 动作/信息类 key（wifi/sdcard/sysinfo/version/textcfg）不走 Web 分发。
    const SettingsModel::Entry* entry = SettingsModel::FindEntry(web_key);
    if (entry != nullptr &&
        (entry->kind == SettingsModel::Kind::kInt || entry->kind == SettingsModel::Kind::kChoice)) {
        return KeyKind::kSettings;
    }
    return KeyKind::kUnknown;
}

bool WebConfigModel::SetTextValue(SettingsStore* store, const char* web_key,
                                  const std::string& value, std::string* error) {
    auto fail = [error](const std::string& msg) {
        if (error != nullptr) {
            *error = msg;
        }
        return false;
    };
    const TextKey* tk = FindTextKey(web_key);
    if (tk == nullptr) {
        return fail(std::string("未知文本配置项 '") + (web_key != nullptr ? web_key : "") +
                    "'。可用: " + TextKeysList());
    }
    if (store == nullptr) {
        return fail("设置存储不可用");
    }
    const std::string trimmed = Trim(value);
    if (trimmed.size() > tk->max_len) {
        return fail(std::string(tk->web_key) + " 超长（最大 " +
                    std::to_string(tk->max_len) + " 字节，收到 " +
                    std::to_string(trimmed.size()) + "）");
    }
    // 工单 60 S-05：秘密类拒绝掩码形写回——前端"留空=不修改"，若把 GET 读到的
    // 掩码再存回来会毁掉真实 Key；显式清除仍走空值路径（语义不变）。
    if (tk->secret && LooksMasked(trimmed)) {
        return fail(std::string(tk->web_key) + " 收到掩码形值（" + trimmed +
                    "），已拒绝：留空 = 清除，重填 = 覆盖为完整新值");
    }
    std::string stored = trimmed;
    // 工单 60 S-06：weather.api_host 官方域白名单 = 配置面写入闸（客户端执行闸在
    // qweather_client LoadConfig；双闸断"改 host → X-QW-Api-Key 外带自签域"链）。
    // 空值放行 = 清除（设备侧回退编译期出厂默认，见 weather_model.h）。
    if (std::strcmp(tk->web_key, "weather.api_host") == 0 && !trimmed.empty()) {
        const std::string normalized = NormalizeWeatherHost(trimmed);
        if (!IsOfficialWeatherHost(normalized)) {
            return fail(std::string("weather.api_host 非和风官方域名，已拒绝写入：'") +
                        trimmed + "'。" + WeatherHostAllowedHint());
        }
        stored = normalized;  // 落盘归一化形（剥 scheme/路径 + 小写），消费方零解析
    }
    // 家长留言板写入闸（Web/串口/MCP 三通道同一函数）：URL 归一化 + 令牌/开关校验。
    // 空值一律放行 = 清除对应配置；非法值拒绝且不触碰旧值。
    if (std::strcmp(tk->web_key, ParentBoardModel::kWebKeyUrl) == 0 && !trimmed.empty()) {
        std::string normalized;
        std::string reason;
        if (!ParentBoardModel::NormalizeBaseUrl(trimmed, &normalized, &reason)) {
            return fail(std::string("parent.url 无效，已拒绝写入：") + reason);
        }
        stored = normalized;
    } else if (std::strcmp(tk->web_key, ParentBoardModel::kWebKeyToken) == 0 &&
               !trimmed.empty()) {
        if (!ParentBoardModel::ValidateToken(trimmed)) {
            return fail("parent.token 无效：需 8..64 位可打印 ASCII 且不含空白");
        }
    } else if (std::strcmp(tk->web_key, ParentBoardModel::kWebKeyEnabled) == 0 &&
               !trimmed.empty()) {
        if (trimmed != "0" && trimmed != "1") {
            return fail("parent.enabled 仅接受 1（启用）/0（关闭）或空（清除）");
        }
    }
    store->SetString(tk->ns, tk->nvs_key, stored);
    return true;
}

std::string WebConfigModel::GetTextValue(SettingsStore* store, const char* web_key) {
    const TextKey* tk = FindTextKey(web_key);
    if (tk == nullptr || store == nullptr) {
        return "";
    }
    return store->GetString(tk->ns, tk->nvs_key, "");
}

}  // namespace rlcd_ui
