// 家长留言板控制面实现：串口 parent 命令与 MCP self.parent.status/refresh。
// 令牌不落日志/回执；URL/令牌/开关的校验与持久化走 WebConfigModel 文本 key。
#include "ui/host/control/parent_commands.h"

#include <esp_log.h>

#include <string>

#include "mcp_server.h"  // McpServer::AddTool / PropertyList
#include "ui/apps/parent_board_model.h"
#include "ui/apps/webcfg_model.h"
#include "ui/host/control/command_registry.h"
#include "ui/host/control/control_context.h"
#include "ui/host/device_services.h"  // DeviceSettings / DeviceParentBoard
#include "ui/host/parent_board_client.h"

#define TAG "ControlPlane"

namespace rlcd_ui {
namespace host {
namespace control {
namespace {

std::string HandleParentPoll() {
    DeviceParentBoard()->RequestRefresh();
    return "已请求立即拉取家长留言（后台执行；parent status 查看结果）";
}

std::string HandleParentSwitch(bool enable) {
    std::string error;
    if (!WebConfigModel::SetTextValue(DeviceSettings(), ParentBoardModel::kWebKeyEnabled,
                                      enable ? "1" : "0", &error)) {
        return "设置失败: " + error;
    }
    DeviceParentBoard()->RequestRefresh();
    if (!enable) {
        return "家长留言板已关闭（后台不再拉取；已有备忘保留）";
    }
    const bool configured =
        !WebConfigModel::GetTextValue(DeviceSettings(), ParentBoardModel::kWebKeyUrl).empty() &&
        !WebConfigModel::GetTextValue(DeviceSettings(), ParentBoardModel::kWebKeyToken).empty();
    if (!configured) {
        return "家长留言板已启用，但尚未配置：请用 parent url <地址> 与 parent token <令牌> 或"
               " Web 配置页填写";
    }
    return "家长留言板已启用（后台将立即拉取留言）";
}

std::string HandleParent(const std::string& raw_arg) {
    const size_t space = raw_arg.find(' ');
    const std::string sub =
        TrimLower(space == std::string::npos ? raw_arg : raw_arg.substr(0, space));
    std::string rest = (space == std::string::npos) ? "" : raw_arg.substr(space + 1);
    rest = TrimArg(rest);

    if (sub.empty() || sub == "status") {
        return DeviceParentBoard()->StatusText();
    }
    if (sub == "on" || sub == "enable") {
        return HandleParentSwitch(true);
    }
    if (sub == "off" || sub == "disable") {
        return HandleParentSwitch(false);
    }
    if (sub == "poll" || sub == "refresh" || sub == "sync") {
        return HandleParentPoll();
    }
    if (sub == "url") {
        if (rest.empty()) {
            const std::string current =
                WebConfigModel::GetTextValue(DeviceSettings(), ParentBoardModel::kWebKeyUrl);
            return "当前中转地址: " + (current.empty() ? "（未设置）" : current) +
                   "；用法: parent url <http(s)://host[:port][/path]>";
        }
        std::string error;
        if (!WebConfigModel::SetTextValue(DeviceSettings(), ParentBoardModel::kWebKeyUrl, rest,
                                          &error)) {
            return "设置失败: " + error;
        }
        DeviceParentBoard()->RequestRefresh();
        return "家长留言板中转地址已保存并触发拉取（归一化后的值可 parent status 查看）";
    }
    if (sub == "token") {
        if (rest.empty()) {
            const bool set =
                !WebConfigModel::GetTextValue(DeviceSettings(), ParentBoardModel::kWebKeyToken)
                     .empty();
            return set ? "家长留言板设备令牌已设置（原值不回显）"
                       : "家长留言板设备令牌未设置；用法: parent token <令牌>";
        }
        std::string error;
        if (!WebConfigModel::SetTextValue(DeviceSettings(), ParentBoardModel::kWebKeyToken, rest,
                                          &error)) {
            return "设置失败: " + error;
        }
        DeviceParentBoard()->RequestRefresh();
        return "家长留言板设备令牌已保存并触发拉取（原值不回显）";
    }
    return "未知 parent 子命令：'" + sub +
           "'。用法: parent status | parent on|off | parent url <地址> | "
           "parent token <令牌> | parent poll";
}

const char* ParentHelpFragment() {
    return " | parent status/on/off/url <地址>/token <令牌>/poll"
           "（家长留言板：轮询微信留言中转并写入备忘）";
}

}  // namespace

void RegisterParentCommands() {
    RegisterCommand("parent", HandleParent, true);  // URL/令牌保留原始大小写
    RegisterHelpFragment(ParentHelpFragment());
}

void RegisterParentMcpTools() {
    auto& mcp_server = McpServer::GetInstance();
    mcp_server.AddTool("self.parent.status",
        "Show the parent message board status (enabled/configured, bridge URL, cursor, "
        "accepted/skipped/overwritten counters, last error). When the memo list is full "
        "(8 items), a new parent message overwrites the oldest parent message first, "
        "then the oldest completed normal memo, then the oldest open normal memo. "
        "Never returns the device token or message bodies.\n"
        "Use when user asks: '家长留言板状态', '微信留言配置好了吗', 'parent board status'.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = DeviceParentBoard()->StatusText();
            ESP_LOGI(TAG, "MCP self.parent.status -> %u chars",
                     static_cast<unsigned>(result.size()));
            return result;
        });

    mcp_server.AddTool("self.parent.refresh",
        "Request an immediate pull of parent messages from the configured bridge "
        "(runs in the background; new messages are added to the memo list and shown on "
        "the home standby dashboard).\n"
        "Use when user says: '刷新家长留言', '看看爸爸妈妈有没有留言', 'refresh parent messages'.",
        PropertyList(),
        [](const PropertyList&) -> ReturnValue {
            std::string result = HandleParentPoll();
            ESP_LOGI(TAG, "MCP self.parent.refresh");
            return result;
        });
}

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui
