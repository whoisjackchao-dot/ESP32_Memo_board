#ifndef RLCD_UI_HOST_CONTROL_PARENT_COMMANDS_H
#define RLCD_UI_HOST_CONTROL_PARENT_COMMANDS_H

// 家长留言板控制面命令：串口 parent status|on|off|url <url>|token <token>|poll
// + MCP self.parent.status / self.parent.refresh。
// 配置写入复用 WebConfigModel::SetTextValue（与 Web 配置页同一校验/落盘契约）。
namespace rlcd_ui {
namespace host {
namespace control {

void RegisterParentCommands();
void RegisterParentMcpTools();

}  // namespace control
}  // namespace host
}  // namespace rlcd_ui

#endif  // RLCD_UI_HOST_CONTROL_PARENT_COMMANDS_H
