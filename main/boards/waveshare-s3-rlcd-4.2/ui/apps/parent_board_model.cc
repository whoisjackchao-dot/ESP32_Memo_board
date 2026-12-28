// 家长留言板纯逻辑实现（契约见 parent_board_model.h 与 docs/parent-board/contracts）。
#include "ui/apps/parent_board_model.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace rlcd_ui {
namespace {

std::string TrimAscii(const std::string& raw) {
    size_t begin = 0;
    size_t end = raw.size();
    while (begin < end && (raw[begin] == ' ' || raw[begin] == '\t' || raw[begin] == '\r' ||
                           raw[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (raw[end - 1] == ' ' || raw[end - 1] == '\t' ||
                           raw[end - 1] == '\r' || raw[end - 1] == '\n')) {
        --end;
    }
    return raw.substr(begin, end - begin);
}

std::string LowerAscii(const std::string& raw) {
    std::string out = raw;
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return out;
}

bool IsDigits(const std::string& text) {
    if (text.empty()) {
        return false;
    }
    for (char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
    }
    return true;
}

}  // namespace

bool ParentBoardModel::NormalizeBaseUrl(const std::string& raw, std::string* out,
                                         std::string* error) {
    auto fail = [error](const char* msg) {
        if (error != nullptr) {
            *error = msg;
        }
        return false;
    };
    const std::string trimmed = TrimAscii(raw);
    if (trimmed.empty()) {
        if (out != nullptr) {
            out->clear();
        }
        return true;  // 空 = 清除配置
    }
    if (trimmed.size() > kMaxUrlBytes) {
        return fail("超过 160 字节");
    }
    for (unsigned char ch : trimmed) {
        if (ch <= 0x20 || ch >= 0x7f) {
            return fail("含空白/控制符或非 ASCII 字符");
        }
    }
    const size_t scheme_end = trimmed.find("://");
    if (scheme_end == std::string::npos) {
        return fail("必须以 http:// 或 https:// 开头");
    }
    const std::string scheme = LowerAscii(trimmed.substr(0, scheme_end));
    if (scheme != "http" && scheme != "https") {
        return fail("仅支持 http:// 或 https://");
    }
    const std::string rest = trimmed.substr(scheme_end + 3);
    if (rest.empty()) {
        return fail("缺少主机名");
    }
    for (char ch : rest) {
        if (ch == '@' || ch == '?' || ch == '#' || ch == '\\') {
            return fail("不允许 userinfo/query/fragment/反斜杠");
        }
    }
    const size_t slash = rest.find('/');
    const std::string authority = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    std::string path = (slash == std::string::npos) ? "" : rest.substr(slash);
    if (authority.empty()) {
        return fail("缺少主机名");
    }
    std::string host = authority;
    std::string port_text;
    const size_t colon = authority.find(':');
    if (colon != std::string::npos) {
        host = authority.substr(0, colon);
        port_text = authority.substr(colon + 1);
        if (colon != authority.rfind(':') || port_text.empty() || !IsDigits(port_text) ||
            port_text.size() > 5) {
            return fail("端口无效");
        }
        const int port = std::atoi(port_text.c_str());
        if (port < 1 || port > 65535) {
            return fail("端口超出 1..65535");
        }
        port_text = std::to_string(port);
    }
    if (host.empty() || host.size() > 120 || host.front() == '.' || host.back() == '.') {
        return fail("主机名无效");
    }
    bool label_empty = false;
    bool label_start = true;
    for (char ch : host) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '-' || ch == '.';
        if (!ok) {
            return fail("主机名含非法字符");
        }
        if (ch == '.') {
            if (label_start) {
                label_empty = true;
            }
            label_start = true;
        } else {
            if (label_start && ch == '-') {
                return fail("主机名标签不能以 - 开头");
            }
            label_start = false;
        }
    }
    if (label_empty) {
        return fail("主机名含空标签");
    }
    host = LowerAscii(host);
    // 去尾部 '/'（保留路径自身；根路径折叠为空）
    while (!path.empty() && path.back() == '/') {
        path.pop_back();
    }
    std::string normalized = scheme + "://" + host;
    if (!port_text.empty()) {
        normalized += ":" + port_text;
    }
    normalized += path;
    if (normalized.size() > kMaxUrlBytes) {
        return fail("超过 160 字节");
    }
    if (out != nullptr) {
        *out = normalized;
    }
    return true;
}

bool ParentBoardModel::ValidateToken(const std::string& token) {
    if (token.size() < kTokenMinLen || token.size() > kTokenMaxLen) {
        return false;
    }
    for (unsigned char ch : token) {
        if (ch < 0x21 || ch > 0x7e) {
            return false;
        }
    }
    return true;
}

std::string ParentBoardModel::BuildMessagesUrl(const std::string& base_url, long long since) {
    std::string base = base_url;
    while (!base.empty() && base.back() == '/') {
        base.pop_back();
    }
    return base + "/api/messages?since=" + std::to_string(since < 0 ? 0 : since);
}

bool ParentBoardModel::ParseCursor(const std::string& raw, long long* out) {
    const std::string trimmed = TrimAscii(raw);
    if (trimmed.empty()) {
        if (out != nullptr) {
            *out = 0;
        }
        return true;
    }
    if (!IsDigits(trimmed)) {
        return false;
    }
    long long value = 0;
    for (char ch : trimmed) {
        const int digit = ch - '0';
        if (value > (INT64_MAX - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }
    if (out != nullptr) {
        *out = value;
    }
    return true;
}

uint32_t ParentBoardModel::NextDelayMs(bool success, int failures) {
    if (success) {
        return kPollIntervalMs;
    }
    int exp = (failures < 1 ? 1 : failures) - 1;
    const int max_exp = kMaxBackoffExponent;
    if (exp > max_exp) {
        exp = max_exp;
    }
    const uint64_t delay = static_cast<uint64_t>(kPollIntervalMs) << exp;
    return delay > kMaxBackoffMs ? kMaxBackoffMs : static_cast<uint32_t>(delay);
}

ParentBoardModel::IngestPlan ParentBoardModel::PlanIngest(std::vector<ParentMessage> messages,
                                                          long long cursor, size_t free_slots,
                                                          long long server_latest) {
    // v2 策略 A：容量满不再暂缓（由 MemoStore::AddParentMessage 原子覆盖旧留言），
    // free_slots 参数保留仅为接口兼容，不再限制 accepted；deferred 恒为 0。
    (void)free_slots;
    std::stable_sort(messages.begin(), messages.end(),
                     [](const ParentMessage& a, const ParentMessage& b) { return a.seq < b.seq; });
    IngestPlan plan;
    long long cur = cursor < 0 ? 0 : cursor;
    for (const ParentMessage& msg : messages) {
        if (msg.seq <= 0 || msg.seq <= cur) {
            continue;  // 重复/旧 seq 忽略（插序保证已处理项不回退游标）
        }
        const std::string trimmed = TrimAscii(msg.content);
        const bool valid = !trimmed.empty() && trimmed.size() <= kMaxContentBytes;
        if (!valid) {
            ++plan.skipped_invalid;
            cur = msg.seq;
            continue;
        }
        plan.accepted.push_back(ParentMessage{msg.seq, trimmed});
        cur = msg.seq;
    }
    if (server_latest > cur) {
        cur = server_latest;
    }
    plan.next_cursor = cur;
    return plan;
}

}  // namespace rlcd_ui
