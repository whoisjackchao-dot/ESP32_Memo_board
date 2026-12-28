// 备忘（轻量待办）纯逻辑实现（工单 43）。契约见 memo_model.h 头注释。
#include "ui/apps/memo_model.h"

namespace rlcd_ui {
namespace {

// budget 内最长前缀：截点回退到 UTF-8 字符边界（跳过 0b10xxxxxx 续字节，
// chat_model.cc 同款纪律——截断永不切半字）
std::string Utf8Head(const std::string& text, size_t budget_bytes) {
    if (text.size() <= budget_bytes) {
        return text;
    }
    size_t cut = budget_bytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return text.substr(0, cut);
}

}  // namespace

bool MemoModel::ValidateContent(const char* content) {
    if (content == nullptr) {
        return false;
    }
    const std::string trimmed = TrimContent(content);
    return !trimmed.empty() && trimmed.size() <= kMaxContentBytes;
}

bool MemoModel::CanAdd(const std::vector<MemoItem>& items, const char* content) {
    return items.size() < kMaxItems && ValidateContent(content);
}

std::vector<size_t> MemoModel::UndoneIndices(const std::vector<MemoItem>& items) {
    std::vector<size_t> out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (!items[i].done) {
            out.push_back(i);
        }
    }
    return out;
}

std::vector<size_t> MemoModel::HomeDisplayIndices(const std::vector<MemoItem>& items,
                                                   size_t max_rows) {
    // 家长留言板：家长来源的未完成项优先（最新在前），随后普通未完成项按插入序。
    // 这样新推送的家长留言即使已有普通备忘也不会被挤出空闲待机页前两行。
    std::vector<size_t> out;
    if (max_rows == 0) {
        return out;
    }
    for (size_t i = items.size(); i > 0; --i) {
        const size_t idx = i - 1;
        if (!items[idx].done && items[idx].source == MemoItem::kSourceParent) {
            out.push_back(idx);
            if (out.size() >= max_rows) {
                return out;
            }
        }
    }
    for (size_t i = 0; i < items.size(); ++i) {
        if (!items[i].done && items[i].source != MemoItem::kSourceParent) {
            out.push_back(i);
            if (out.size() >= max_rows) {
                return out;
            }
        }
    }
    return out;
}

size_t MemoModel::HomeOverflowCount(const std::vector<MemoItem>& items, size_t max_rows) {
    const size_t undone = UndoneIndices(items).size();
    return undone > max_rows ? undone - max_rows : 0;
}

int MemoModel::SelectParentOverwriteVictim(const std::vector<MemoItem>& items) {
    if (items.empty()) {
        return -1;
    }
    // ① 最旧家长留言（含已勾选）：家长留言堆栈优先清理
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].source == MemoItem::kSourceParent) {
            return static_cast<int>(i);
        }
    }
    // ② 最旧已完成普通备忘
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].done) {
            return static_cast<int>(i);
        }
    }
    // ③ 最旧未完成普通备忘
    return 0;
}

std::string MemoModel::FormatHomeLine(const MemoItem& item, size_t budget_bytes) {
    static const std::string kPrefix = "· ";        // 中点 + 空格（3 字节）
    static const std::string kParentPrefix = "家· ";  // 家长留言（6 字节）
    const std::string& prefix = item.source == MemoItem::kSourceParent ? kParentPrefix : kPrefix;
    if (budget_bytes <= prefix.size()) {
        return "";
    }
    return prefix + Utf8Head(item.content, budget_bytes - prefix.size());
}

std::string MemoModel::FormatAppLine(const MemoItem& item, size_t budget_bytes) {
    static const std::string kDone = "[x] ";
    static const std::string kOpen = "[ ] ";
    static const std::string kParent = "家· ";
    std::string prefix = item.done ? kDone : kOpen;
    if (item.source == MemoItem::kSourceParent) {
        prefix += kParent;
    }
    if (budget_bytes <= prefix.size()) {
        return "";
    }
    return prefix + Utf8Head(item.content, budget_bytes - prefix.size());
}

std::string MemoModel::FormatListText(const std::vector<MemoItem>& items) {
    if (items.empty()) {
        return "暂无备忘";
    }
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        out += std::to_string(i + 1);
        out += ". ";
        out += items[i].done ? "[x] " : "[ ] ";
        out += items[i].content;
        out += "\n";
    }
    out += "（done/rm 的序号即以上 1 起始编号）";
    return out;
}

std::string MemoModel::TrimContent(const std::string& raw) {
    size_t b = 0;
    size_t e = raw.size();
    while (b < e && (raw[b] == ' ' || raw[b] == '\t' || raw[b] == '\r' || raw[b] == '\n')) {
        ++b;
    }
    while (e > b && (raw[e - 1] == ' ' || raw[e - 1] == '\t' || raw[e - 1] == '\r' ||
                     raw[e - 1] == '\n')) {
        --e;
    }
    return raw.substr(b, e - b);
}

}  // namespace rlcd_ui
