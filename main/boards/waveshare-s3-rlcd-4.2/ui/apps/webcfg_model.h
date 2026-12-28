#ifndef RLCD_UI_APPS_WEBCFG_MODEL_H
#define RLCD_UI_APPS_WEBCFG_MODEL_H

#include <cstdint>
#include <string>

#include "ui/framework/services.h"

namespace rlcd_ui {

// Web 配置页纯逻辑模型（工单 08）。宿主可测、回绕安全。
//
// 职责（HTTP 服务本体在 host/web_config_server.cc，页面渲染在 apps/webcfg_page.cc）：
// - URL 组装：设备局域网 IP → 手机直达地址（屏显与二维码同一数据源）；工单 60
//   起分两串——裸地址（屏显文本/串口 status）与扫码地址（BuildScanUrl，含会话
//   token，仅进 QR）；
// - 空闲超时状态机：开启/请求刷新/周期 Tick，10 分钟无请求自动关闭
//   （spec 用户故事 40"不留安全尾巴"）；
// - 会话 token 生命周期（工单 60 S-07）：token 与服务窗口同生共死，Authorize
//   是全部 /api/* 端点的唯一放行判据（宿主层映射 403）；
// - 秘密类 key 掩码（工单 60 S-05）与 QR 几何形态（工单 60：token 使 URL 变长）；
// - 配置项→命令分发的映射表：Web REST key 分类到 settings（与 MCP/串口同一
//   SetValueFromString 路径）/ text（weather.*、clock.* NVS key 契约，工单
//   11/12 消费同名 key）/ wifi / calendar / reboot 五条分发路径。
class WebConfigModel {
public:
    // 10 分钟无请求自动关闭（spec 用户故事 40）
    static constexpr uint32_t kIdleTimeoutMs = 10u * 60u * 1000u;

    // ===== URL 组装 =====
    // ip = 设备局域网 IP（如 "10.0.0.23"），port = HTTP 服务端口（缺省 80 省略）。
    // → "http://10.0.0.23/" 或 "http://10.0.0.23:8080/"。
    // 空/纯空白 ip（未连 WiFi）→ ""（页面显示"URL 不可用"而非坏链接）。
    static std::string BuildUrl(const std::string& ip, uint16_t port = 80);

    // ===== 空闲超时状态机（now_ms = 单调毫秒，uint32 回绕安全） =====
    // 开启服务（幂等：已运行时仅刷新活动时间；WiFi 可用性等前置检查在宿主层）。
    // 无 token 重载 = 降级/测试用**全拒窗口**（session_token 空 → Authorize 恒
    // false），生产路径一律用下面的带 token 重载。
    bool Open(uint32_t now_ms);
    // 工单 60：带会话 token 开启——token 生命周期 = 服务窗口（Close/空闲超时
    // 即失效，重开必须换新 token）。token 形态不合法（非 12 位小写 hex）时
    // 仍开启服务但记为空 token = 全拒（安全默认，不因坏入参放开闸门）。
    bool Open(uint32_t now_ms, const std::string& token);
    // HTTP 请求到达：刷新活动时间（任意线程调用，宿主层负责串行化）。
    void NotifyRequest(uint32_t now_ms);
    // 周期检查：空闲达到 kIdleTimeoutMs 时自动关闭并返回 true（恰好一次）。
    bool Tick(uint32_t now_ms);
    // 手动关闭（webcfg off / 页面动作；未运行时安全无副作用）。token 一并清空。
    void Close();
    bool IsRunning() const { return running_; }
    // 距自动关闭的剩余毫秒；未运行或已超期返回 0。
    uint32_t IdleRemainingMs(uint32_t now_ms) const;
    // 本次运行期内的 HTTP 请求计数（webcfg status / 页面状态展示）。
    uint32_t request_count() const { return request_count_; }

    // ===== 会话 token 闸门（工单 60 S-07） =====
    // 判据 = 服务窗口内（running_）&& 本窗口 token 非空 && 与出示值定长常量时间
    // 相等。三条同时成立才放行——空 token（降级窗口）与窗口外（Close/超时）一律
    // 拒绝，宿主层把 false 映射为 403。
    bool Authorize(const std::string& presented_token) const;
    // 本窗口 token（未运行/降级窗口 = ""）。宿主层用它拼 QR 扫码 URL 与串口
    // status；**不进** MCP/屏显文案（云端会话在 ADR-0001 威胁基线内）。
    const std::string& session_token() const { return session_token_; }

    // ===== 配置项 → 命令分发的映射表（Web REST 端点的分发事实来源） =====
    // kSettings：值类设置，走与 MCP/串口完全相同的 SettingsModel::SetValueFromString
    //            + SystemControl::ApplySetting 路径（spec 用户故事 43 三入口同分发）；
    // kText：    文本类配置（天气 Key/Host/城市、世界时钟三城市），写 SettingsStore，
    //            ns/key 契约见 FindTextKey（工单 11/12 消费同名 key）；
    // kWifi：    WiFi 凭据（ssid/password），宿主层走 SsidManager + 重连；
    // kCalendar：日程批量增删，宿主层走 CalendarStore（工单 10 接入设备实现）；
    // kReboot：  远程重启。
    enum class KeyKind : uint8_t {
        kSettings,
        kText,
        kWifi,
        kCalendar,
        kReboot,
        kUnknown,
    };
    // nullptr/空串/未知 key → kUnknown。settings 的动作/信息类 key（wifi/sdcard/
    // sysinfo/version/textcfg）不走 Web 分发，同样归 kUnknown。
    static KeyKind ClassifyKey(const char* web_key);

    // 文本类 key 契约（ui/README §2.12 记录；工单 11 已消费 clock.city1..3、
    // 工单 12 将消费 weather.*——均 ns="ui" + 点分 key，与工单 11 落地实现一致）：
    //   weather.api_key / weather.api_host / weather.city
    //   clock.city1 / clock.city2 / clock.city3
    //   parent.url / parent.token（秘密）/ parent.enabled（家长留言板）
    struct TextKey {
        const char* web_key;  // Web/REST key（点分格式）
        const char* ns;       // SettingsStore 命名空间
        const char* nvs_key;  // 命名空间内 key
        size_t max_len;       // 值最大字节数（超长拒绝，防呆 + NVS 预算）
        bool secret;          // 工单 60 S-05：秘密类 → GET 只回掩码形 + configured
    };
    static const TextKey* FindTextKey(const char* web_key);  // 非文本 key 返回 nullptr
    static std::string TextKeysList();  // "weather.api_key, ..."（报错提示用）

    // ===== 秘密类 key 掩码（工单 60 S-05：原值不出设备） =====
    // 判定表驱动（TextKey::secret）：当前仅 weather.api_key；未来同类秘密项在
    // kTextKeys 表加一行 secret=true 即自动纳入掩码/写回保护，无需改端点代码。
    static bool IsSecretTextKey(const char* web_key);
    // 掩码形 = 前 kSecretVisiblePrefix 字节 + "***"；≤ 前缀长度（含空）→ "***"
    //（不泄露长度/内容）。按**字节**截前缀：UTF-8 中文可能截半字，秘密类 key
    // 现为 ASCII（和风 Key），掩码形仅作"已配置"提示不上屏，可接受。
    static constexpr size_t kSecretVisiblePrefix = 4;
    static constexpr const char* kSecretMaskTail = "***";
    static std::string MaskSecret(const std::string& value);
    // 掩码形写回保护：值以 "***" 结尾即判为掩码形 → SetTextValue 拒绝
    //（前端留空=不修改；把 GET 读到的掩码再存回去会毁掉真实 Key）。
    static bool LooksMasked(const std::string& value);

    // ===== 会话 token（工单 60 S-07：QR 持证 + 全 /api/* 闸门） =====
    // 形态：12 位小写十六进制 = 48 bit 熵（esp_random 两次取样）。取 12 而非
    // 16 位是为把扫码 URL 锁在 QR v3（≤42B）内——v3 → 29 模块 → 画布 125px
    // 整除得 4px 模块（v4 起降到 3px，反射屏可扫性余量变薄），见 QrGeometryFor。
    // 暴力猜测核算：48 bit ≈ 2.8e14；服务窗口 10 分钟内即便 200 req/s 也只能试
    // 1.2e5 次 → 命中概率 ~4e-10（远低于同窗口的其它攻击面）。
    static constexpr size_t kTokenHexChars = 12;
    // 扫码 URL = 裸地址 + "?t=<token>"（token 空 → 原样返回裸地址）。
    static std::string BuildScanUrl(const std::string& base_url, const std::string& token);
    static bool IsTokenWellFormed(const std::string& token);  // 恰 12 位小写 hex
    // 定长常量时间比较：expected 空 → 恒 false（纵深防御）；长度不等 → false；
    // 逐字符异或累积、无短路（不给逐字符时序侧信道）。
    static bool TokensEqual(const std::string& expected, const std::string& presented);

    // ===== QR 几何（工单 60：token 使 URL 变长 → 版本/模块尺寸形态断言） =====
    // 真机每次 Start 的 token 随机 → QR 字节不可复现，故基线语义 = **形态断言**
    //（版本/模块/静区在整条 URL 长度包络内恒定且达标）；镜像 lv_qrcode 的实际
    // 行为：qr_version = 最小可容版本（ECC M 容量表）+ boostEcl，
    // scale = canvas / grid 整数除法，余量居中 → 模块恒为整数像素、四周留白。
    // 常量镜像 apps/webcfg_page.cc（kQrSize / (kQrBoxSize-kQrSize)/2）与
    // sim/tests/verify_qr.py，改布局须三处同步。
    static constexpr int kQrCanvasPx = 125;    // lv_qrcode 画布边长
    static constexpr int kQrQuietRingPx = 20;  // 白底静区环宽（box 165 - 画布 125）/2
    struct QrGeometry {
        int version = 0;       // QR 版本（0 = 超出容量表，不该发生）
        int grid = 0;          // 模块数/边（version*4+17）
        int ecc_boost = 0;     // boostEcl 后的 ECC 档位序号（仅诊断用）
        int module_px = 0;     // 单模块像素（canvas/grid 整数除法）
        int margin_px = 0;     // 画布内居中余量（(canvas-grid*module)/2）
        int quiet_modules = 0; // 静区合计模块数（环 + 画布余量）/module_px
    };
    static QrGeometry QrGeometryFor(size_t url_bytes, int canvas_px = kQrCanvasPx,
                                    int ring_px = kQrQuietRingPx);

    // 文本类配置读写（判空安全）：值两端空白清理（Key 带尾部换行会打挂上游 API）；
    // 空值允许（= 清除该项）；未知 key/超长/null store → false + error 说明。
    // 工单 60 追加两道写入闸（三通道 Web/串口/MCP 共用本函数 → 一处生效）：
    //   · 秘密类 key（IsSecretTextKey）拒绝掩码形写回（LooksMasked）；
    //   · weather.api_host 归一化 + 官方域白名单（IsOfficialWeatherHost），
    //     非官方域拒写并在 error 里给出允许后缀清单（配置页/串口同文案）。
    static bool SetTextValue(SettingsStore* store, const char* web_key,
                             const std::string& value, std::string* error);
    // 未设置/未知 key/null store → ""。**原值出口**：仅限设备内部消费方
    //（qweather_client 等）；HTTP GET 一律经 MaskSecret 后出网（工单 60 S-05）。
    static std::string GetTextValue(SettingsStore* store, const char* web_key);

private:
    bool running_ = false;
    uint32_t last_request_ms_ = 0;
    uint32_t request_count_ = 0;
    std::string session_token_;  // 工单 60：本服务窗口 token（Close/超时清空）
};

}  // namespace rlcd_ui

#endif  // RLCD_UI_APPS_WEBCFG_MODEL_H
