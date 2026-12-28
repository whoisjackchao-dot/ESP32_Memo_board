// 宿主端框架断言测试（MinGW g++，不进设备固件）。
//
// 测试接缝（与工单 02/04 验收对应）：
// 1. PageRegistry：注册/查找/去重/顺序 —— 抓注册表契约破坏；
// 2. UiRouter 生命周期状态机：Build 一次 / Enter-Leave 配对 / 返回栈 / 退出；
// 3. 投递-执行分离：Post* 经 executor 转投，drain 前零副作用；无页面时短路；
// 4. 按键分发：仅当前页面收到、枚举全类型透传、消费标记；
// 5. on_current_changed 回调：宿主壳靠它切换 legacy 页面可见性；
// 6. DeleteRhythm 删除节奏（工单 04）：进待删/确认/取消/4s 超时边界/闪烁相位/回绕；
// 7. 全局兜底（工单 04，工单 30 修订）：未消费 BOOT 长按=回主菜单（清返回栈）、
//    BOOT 双击=ToggleChat；消费则不触发；
// 8. 三通道分发一致性（工单 04/30）：按键/MCP/串口经同一投递 API 产生相同生命周期序列。
//
// 运行：ui/tests/run_tests.ps1（g++ 编译 framework/*.cc + 本文件）。
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>  // 工单 34：真机 WAV 样本目录扫描（宿主端专用）
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "ui/apps/calendar_model.h"
#include "ui/apps/battery_cache.h"  // 工单 51 延后项 1：电量 10s 缓存共享件
#include "main/ota_server_time.h"  // 工单 22（repo 根经 run_tests.ps1 -I 注入）
#include "managers/time_sync.h"  // 工单 20（时间同步职责点纯判定段；板级根经 -I 注入）
#include "ui/apps/chat_model.h"
#include "ui/apps/dayview_model.h"  // 工单 41：日视图纯逻辑（映射/滚动/布局/车道）
#include "ui/apps/hour_chart_model.h"  // 工单 44：24h 折线图纯逻辑（映射/刻度/抽稀）
#include "ui/apps/home_model.h"     // 工单 43：主页纯逻辑（表情/几何/时钟带/状态行/规则引擎）
#include "ui/apps/memo_model.h"     // 工单 43：备忘纯逻辑（校验/显示窗口/格式化）
#include "ui/apps/parent_board_model.h"  // 家长留言板纯逻辑（URL/令牌/游标/接收计划）
#include "ui/apps/menu_model.h"
#include "ui/apps/music_model.h"  // 工单 15：音乐双源纯逻辑（引擎/模式/歌词/格式化）
#include "ui/apps/pics_model.h"
#include "ui/apps/pomodoro_model.h"
#include "ui/apps/recorder_model.h"
#include "ui/apps/wav_format.h"  // 工单 34：WAV 头解析单一实现（music/recorder 两来源统一）
#include "ui/apps/weather_model.h"
#include "ui/framework/chat_flow_policy.h"
#include "ui/apps/settings_model.h"
#include "ui/apps/webcfg_model.h"
#include "ui/apps/worldclock_model.h"
#include "ui/framework/delete_rhythm.h"
#include "ui/framework/key_feedback_model.h"  // 工单 54：按键视觉反馈模型（纯逻辑时序）
#include "ui/framework/key_semantics.h"       // 工单 54：语义标签单一事实源
#include "ui/framework/key_state_machine.h"   // 工单 54：状态机×反馈模型联动边界
#include "ui/framework/page_registry.h"
#include "ui/framework/ui_router.h"
#include "ui/host/micmap_policy.h"  // 工单 29：micmap 内存守卫/堆核算纯判定段
#include "ui/host/weather_retry_policy.h"  // 工单 57：天气退避重试纯策略（设备同源）

#include "qweather_fixtures.h"  // 工单 12/58：QWeather v1+v7 固定响应样例（同目录）

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                      \
    } while (0)

#define CHECK_EQ_str(a, b)                                                     \
    do {                                                                       \
        ++g_checks;                                                            \
        if (std::strcmp((a), (b)) != 0) {                                      \
            ++g_failures;                                                      \
            std::printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__,  \
                        (a), (b));                                             \
        }                                                                      \
    } while (0)

#define CHECK_EQ_int(a, b)                                                     \
    do {                                                                       \
        ++g_checks;                                                            \
        long long va = static_cast<long long>(a);                              \
        long long vb = static_cast<long long>(b);                              \
        if (va != vb) {                                                        \
            ++g_failures;                                                      \
            std::printf("FAIL %s:%d: %lld != %lld\n", __FILE__, __LINE__,      \
                        va, vb);                                               \
        }                                                                      \
    } while (0)

using rlcd_ui::DeleteRhythm;
using rlcd_ui::Key;
using rlcd_ui::KeyAction;
using rlcd_ui::KeyEvent;
using rlcd_ui::Page;
using rlcd_ui::PageRegistry;
using rlcd_ui::UiCommand;
using rlcd_ui::UiRouter;

// 记录型假页面：把生命周期调用序列写进共享日志（不断言内部实现，只看外部行为）
class FakePage : public Page {
public:
    FakePage(const char* id, std::vector<std::string>* log) : id_(id), log_(log) {}

    const char* Id() const override { return id_; }
    const char* Title() const override { return id_; }

    void Build(lv_obj_t* parent) override {
        last_build_parent_ = parent;
        ++build_count_;
        log_->push_back(std::string(id_) + ":build");
    }
    void OnEnter() override { log_->push_back(std::string(id_) + ":enter"); }
    void OnLeave() override { log_->push_back(std::string(id_) + ":leave"); }
    bool OnKey(const KeyEvent& key) override {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s:key:%d:%d", id_,
                      static_cast<int>(key.key), static_cast<int>(key.action));
        log_->push_back(buf);
        last_key_ = key;
        ++key_count_;
        return consume_keys_;
    }
    void OnRedraw() override { log_->push_back(std::string(id_) + ":redraw"); }
    // 工单 23：destroyable_ 缺省 false = 走 Page 默认 Destroy（不支持销毁、永久驻留），
    // 既有测试的"Build 一次"语义零改动；预算测试显式置 true。
    bool Destroy() override {
        if (!destroyable_) {
            return false;
        }
        ++destroy_count_;
        log_->push_back(std::string(id_) + ":destroy");
        return true;
    }

    bool consume_keys_ = false;
    bool destroyable_ = false;
    int build_count_ = 0;
    int destroy_count_ = 0;
    int key_count_ = 0;
    KeyEvent last_key_{};
    lv_obj_t* last_build_parent_ = nullptr;

private:
    const char* id_;
    std::vector<std::string>* log_;
};

// 收集型 executor：任务先入队，Drain() 时才执行 —— 验证"投递/执行分离"
struct CollectingExecutor {
    std::vector<std::function<void()>> tasks;

    std::function<void(std::function<void()>)> fn() {
        return [this](std::function<void()> task) { tasks.push_back(std::move(task)); };
    }
    void Drain() {
        auto pending = std::move(tasks);
        tasks.clear();
        for (auto& task : pending) task();
    }
};

// ==================== 1. PageRegistry ====================

void TestRegistry() {
    std::vector<std::string> log;
    FakePage hello("hello", &log);
    FakePage weather("weather", &log);

    PageRegistry registry;
    CHECK(registry.Count() == 0);
    CHECK(registry.Register(&hello));
    CHECK(registry.Register(&weather));
    CHECK(registry.Count() == 2);

    // 查找
    CHECK(registry.Find("hello") == &hello);
    CHECK(registry.Find("weather") == &weather);
    CHECK(registry.Find("nope") == nullptr);
    CHECK(registry.Find(nullptr) == nullptr);
    CHECK(registry.Find("") == nullptr);

    // 拒绝：重复 id / 空指针
    FakePage hello_dup("hello", &log);
    CHECK(!registry.Register(&hello_dup));
    CHECK(!registry.Register(nullptr));
    CHECK(registry.Count() == 2);
    CHECK(registry.Find("hello") == &hello);  // 未被顶替

    // 顺序 = 注册顺序（工单 06 主菜单依赖）
    CHECK(registry.At(0) == &hello);
    CHECK(registry.At(1) == &weather);
    CHECK(registry.At(2) == nullptr);
}

// ==================== 2. UiRouter 生命周期状态机 ====================

void TestRouterLifecycle() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    FakePage page_b("b", &log);
    PageRegistry registry;
    registry.Register(&page_a);
    registry.Register(&page_b);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());

    // 未 SetParent 时拒绝激活（宿主壳必须先设父容器）
    router.ExecuteNavigate("a");
    CHECK(router.current_page() == nullptr);
    CHECK(log.empty());

    // 假 parent 指针（框架从不解引用它，只透传给 Build）
    lv_obj_t* fake_parent = reinterpret_cast<lv_obj_t*>(0x1234);
    router.SetParent(fake_parent);

    // 首次激活：build 一次 + enter
    router.ExecuteNavigate("a");
    CHECK(router.current_page() == &page_a);
    CHECK_EQ_str(router.GetCurrentPageId(), "a");
    CHECK(log == (std::vector<std::string>{"a:build", "a:enter"}));
    CHECK(page_a.last_build_parent_ == fake_parent);

    // 幂等：重复导航到当前页无副作用
    log.clear();
    router.ExecuteNavigate("a");
    CHECK(log.empty());
    CHECK(page_a.build_count_ == 1);

    // 切换：a leave → b build + enter
    router.ExecuteNavigate("b");
    CHECK(log == (std::vector<std::string>{"a:leave", "b:build", "b:enter"}));
    CHECK(router.current_page() == &page_b);

    // 再切回 a：不重复 build
    log.clear();
    router.ExecuteNavigate("a");
    CHECK(log == (std::vector<std::string>{"b:leave", "a:enter"}));
    CHECK(page_a.build_count_ == 1);
    CHECK(page_b.build_count_ == 1);

    // 未知页面：忽略且不扰动当前页
    log.clear();
    router.ExecuteNavigate("ghost");
    CHECK(router.current_page() == &page_a);
    CHECK(log.empty());
}

void TestRouterBackStack() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    FakePage page_b("b", &log);
    FakePage page_c("c", &log);
    PageRegistry registry;
    registry.Register(&page_a);
    registry.Register(&page_b);
    registry.Register(&page_c);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    // a → b → c，返回栈 = [a, b]
    router.ExecuteNavigate("a");
    router.ExecuteNavigate("b");
    router.ExecuteNavigate("c");
    CHECK(router.back_depth() == 2);

    // back：c → b（LIFO），不压栈
    log.clear();
    router.ExecuteBack();
    CHECK(router.current_page() == &page_b);
    CHECK(log == (std::vector<std::string>{"c:leave", "b:enter"}));
    CHECK(router.back_depth() == 1);

    // back：b → a
    router.ExecuteBack();
    CHECK(router.current_page() == &page_a);
    CHECK(router.back_depth() == 0);

    // back：无历史 → 退出框架（当前页置空，a leave）
    log.clear();
    router.ExecuteBack();
    CHECK(router.current_page() == nullptr);
    CHECK_EQ_str(router.GetCurrentPageId(), "");
    CHECK(log == (std::vector<std::string>{"a:leave"}));

    // 再 back：完全无副作用（不崩溃）
    log.clear();
    router.ExecuteBack();
    CHECK(log.empty());
}

void TestRouterBackDepthCap() {
    std::vector<std::string> log;
    PageRegistry registry;
    // 注册 kMaxBackDepth+2 个页面
    std::vector<FakePage*> pages;
    for (size_t i = 0; i < UiRouter::kMaxBackDepth + 2; ++i) {
        char* id = new char[8];
        std::snprintf(id, 8, "p%02u", static_cast<unsigned>(i));
        pages.push_back(new FakePage(id, &log));
        registry.Register(pages.back());
    }

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    for (size_t i = 0; i < pages.size(); ++i) {
        router.ExecuteNavigate(pages[i]->Id());
    }
    // 栈深封顶：最老的记录被丢弃
    CHECK(router.back_depth() == UiRouter::kMaxBackDepth);
    // 返回一次应回到倒数第二个页面（最近的还在）
    router.ExecuteBack();
    CHECK(router.current_page() == pages[pages.size() - 2]);

    for (auto* page : pages) delete page;
}

void TestRouterCurrentChangedCallback() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    PageRegistry registry;
    registry.Register(&page_a);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    // 宿主壳用该回调切换 legacy 页面可见性：激活→非空，退出→nullptr
    std::vector<Page*> changes;
    router.SetOnCurrentPageChanged([&changes](Page* current) { changes.push_back(current); });

    router.ExecuteNavigate("a");
    CHECK(changes.size() == 1 && changes[0] == &page_a);

    router.ExecuteNavigate("a");  // 幂等，不重复通知
    CHECK(changes.size() == 1);

    router.ExecuteBack();  // 退出框架 → nullptr 通知（宿主恢复 legacy 页面）
    CHECK(changes.size() == 2 && changes[1] == nullptr);
}

// ==================== 2.5 常驻内存预算（工单 23）：离页销毁 / LRU 上限 ====================
//
// 断言接缝：UiRouter 执行侧公开 API（ExecuteNavigate/ExecuteBack/resident_count）
// + FakePage 生命周期日志。契约：
// - kMaxResidentPages=1：切页时先销毁旧页再构建新页（峰值内存不叠加两棵对象树）；
// - 被销毁页面重进时重新 Build（Build 可重入）；
// - 退出框架（返回栈空的 back）：全部驻留页销毁，resident 归零（内存回 legacy 水位，
//   直击工单 10 "退出框架+WiFi TLS 重连"最坏窗口）；
// - Destroy() 返回 false（默认实现）= 不支持销毁 → 永久驻留、不重复 Build、无死循环
//   （向后兼容：未适配页面行为与工单 23 前完全一致）。

void TestRouterResidentBudget() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    FakePage page_b("b", &log);
    page_a.destroyable_ = true;
    page_b.destroyable_ = true;
    PageRegistry registry;
    registry.Register(&page_a);
    registry.Register(&page_b);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    // 首次激活：a 驻留
    router.ExecuteNavigate("a");
    CHECK_EQ_int(router.resident_count(), 1);
    CHECK_EQ_int(page_a.build_count_, 1);

    // 切换到 b：先销毁 a 再构建 b（destroy-before-build，峰值 = 单页对象树）
    log.clear();
    router.ExecuteNavigate("b");
    CHECK(log == (std::vector<std::string>{"a:leave", "a:destroy", "b:build", "b:enter"}));
    CHECK_EQ_int(router.resident_count(), 1);
    CHECK_EQ_int(page_a.destroy_count_, 1);

    // back 回 a：a 已被销毁 → 重新 Build（Build 可重入契约）
    log.clear();
    router.ExecuteBack();
    CHECK(log == (std::vector<std::string>{"b:leave", "b:destroy", "a:build", "a:enter"}));
    CHECK_EQ_int(page_a.build_count_, 2);
    CHECK_EQ_int(router.resident_count(), 1);

    // 幂等导航到当前页：不销毁不重建
    log.clear();
    router.ExecuteNavigate("a");
    CHECK(log.empty());
    CHECK_EQ_int(page_a.destroy_count_, 1);
    CHECK_EQ_int(page_a.build_count_, 2);

    // 退出框架（返回栈空）：当前页 leave + destroy，常驻归零
    router.ExecuteNavigate("b");  // a 压返回栈；a 被销毁（cap=1）
    log.clear();
    router.ExecuteBack();         // b → a（b 销毁、a 重建）
    CHECK(log == (std::vector<std::string>{"b:leave", "b:destroy", "a:build", "a:enter"}));
    log.clear();
    router.ExecuteBack();         // 无历史 → 退出框架
    CHECK(log == (std::vector<std::string>{"a:leave", "a:destroy"}));
    CHECK_EQ_int(router.resident_count(), 0);
    CHECK(router.current_page() == nullptr);

    // 退出后再进：全新 Build
    log.clear();
    router.ExecuteNavigate("b");
    CHECK(log == (std::vector<std::string>{"b:build", "b:enter"}));
    CHECK_EQ_int(page_b.build_count_, 3);  // b 共构建 3 次：两进两出 + 退出后再进
}

void TestRouterResidentBudgetOptOut() {
    // 不支持销毁的页面（Destroy 默认返回 false）永久驻留——向后兼容路径
    std::vector<std::string> log;
    FakePage sticky("sticky", &log);  // destroyable_ 缺省 false
    FakePage normal("normal", &log);
    normal.destroyable_ = true;
    PageRegistry registry;
    registry.Register(&sticky);
    registry.Register(&normal);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    router.ExecuteNavigate("sticky");
    router.ExecuteNavigate("normal");  // sticky 销毁被拒 → 继续驻留（不隐没、不死循环）
    CHECK_EQ_int(sticky.build_count_, 1);
    CHECK_EQ_int(sticky.destroy_count_, 0);
    CHECK_EQ_int(router.resident_count(), 2);

    // back 回 sticky：仍驻留 → 不重建；normal 被销毁
    log.clear();
    router.ExecuteBack();
    CHECK(log == (std::vector<std::string>{"normal:leave", "normal:destroy", "sticky:enter"}));
    CHECK_EQ_int(sticky.build_count_, 1);
    CHECK_EQ_int(router.resident_count(), 1);

    // 多轮切换施压：sticky 永不重建，normal 每轮销毁/重建，resident 有界
    for (int i = 0; i < 3; ++i) {
        router.ExecuteNavigate("normal");
        CHECK_EQ_int(router.resident_count(), 2);  // sticky(不可销毁) + normal
        router.ExecuteBack();
        CHECK_EQ_int(router.resident_count(), 1);
    }
    CHECK_EQ_int(sticky.build_count_, 1);
    CHECK_EQ_int(normal.build_count_, 4);
    CHECK_EQ_int(normal.destroy_count_, 4);
    CHECK(router.current_page() == &sticky);

    // 退出框架：sticky 销毁被拒仍驻留（框架无法强制），normal 已不在驻留集
    router.ExecuteNavigate("normal");
    router.ExecuteBack();   // 回 sticky
    router.ExecuteBack();   // 退出框架
    CHECK(router.current_page() == nullptr);
    CHECK_EQ_int(router.resident_count(), 1);  // sticky 驻留（opt-out 语义）
}

// ==================== 3. 投递 / 执行分离 ====================

void TestPostExecuteSeparation() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    PageRegistry registry;
    registry.Register(&page_a);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    // 投递后：命令已入队，但 drain 前零副作用
    router.NavigateTo("a");
    CHECK(executor.tasks.size() == 1);
    CHECK(router.current_page() == nullptr);
    CHECK(log.empty());

    // drain（模拟真机主循环/模拟器 pump）后才执行
    executor.Drain();
    CHECK(executor.tasks.empty());
    CHECK(router.current_page() == &page_a);
    CHECK(log == (std::vector<std::string>{"a:build", "a:enter"}));

    // GoBack 同样走投递
    router.GoBack();
    CHECK(router.current_page() == &page_a);  // 尚未 drain
    executor.Drain();
    CHECK(router.current_page() == nullptr);

    // 框架未激活时 PostKey/PostRedraw 短路：不产生任何投递
    // （默认固件里框架不激活，按键零开销）
    router.PostKey(KeyEvent{});
    router.PostRedraw();
    CHECK(executor.tasks.empty());

    // 激活后 PostKey/PostRedraw 各投递一条
    router.NavigateTo("a");
    executor.Drain();
    router.PostKey(KeyEvent{});
    router.PostRedraw();
    CHECK(executor.tasks.size() == 2);

    // 空 id 的 NavigateTo 被拒绝（不投递）
    executor.tasks.clear();
    router.NavigateTo(nullptr);
    router.NavigateTo("");
    CHECK(executor.tasks.empty());
}

// ==================== 4. 按键分发 ====================

void TestKeyDispatch() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    FakePage page_b("b", &log);
    PageRegistry registry;
    registry.Register(&page_a);
    registry.Register(&page_b);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));
    router.ExecuteNavigate("a");
    log.clear();

    // 仅当前页面收到按键
    KeyEvent boot_short{Key::kBoot, KeyAction::kShortPress, 1000};
    router.ExecuteKey(boot_short);
    CHECK(page_a.key_count_ == 1);
    CHECK(page_b.key_count_ == 0);
    CHECK(page_a.last_key_.key == Key::kBoot);
    CHECK(page_a.last_key_.action == KeyAction::kShortPress);
    CHECK(page_a.last_key_.timestamp_ms == 1000);

    // 全部枚举类型都能透传到页面（设备侧按键状态机产出这些语义位）。
    // 页面设为全消费：工单 04 起未消费的 BOOT 长按/双击会触发全局兜底
    // （返回/对话），兜底行为在 TestGlobalFallback 单独断言。
    page_a.consume_keys_ = true;
    const KeyAction all_actions[] = {KeyAction::kPressDown, KeyAction::kRelease,
                                     KeyAction::kShortPress, KeyAction::kLongPress,
                                     KeyAction::kDoubleClick};
    for (auto action : all_actions) {
        for (auto key : {Key::kBoot, Key::kUser}) {
            KeyEvent event{key, action, 0};
            router.PostKey(event);
        }
    }
    executor.Drain();
    CHECK(page_a.key_count_ == 1 + 10);
    CHECK(page_b.key_count_ == 0);

    // 消费标记页面自行决定；消费时路由正常分发、不触发兜底
    router.ExecuteKey(boot_short);
    CHECK(page_a.key_count_ == 12);

    // 切换页面后旧页面不再收键
    router.ExecuteNavigate("b");
    int a_before = page_a.key_count_;
    router.ExecuteKey(boot_short);
    CHECK(page_a.key_count_ == a_before);
    CHECK(page_b.key_count_ == 1);

    // 无当前页面时 ExecuteKey 安全无副作用
    router.ExecuteBack();  // b → 无历史？b 是从 a navigate 来的，栈里有 a
    // 现在当前页应为 a；连续退到空再发键
    router.ExecuteBack();  // a → 退出框架
    CHECK(router.current_page() == nullptr);
    router.ExecuteKey(boot_short);  // 不崩溃即可
    router.ExecuteRedraw();         // 同上
}

void TestRedrawDispatch() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    FakePage page_b("b", &log);
    PageRegistry registry;
    registry.Register(&page_a);
    registry.Register(&page_b);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));
    router.ExecuteNavigate("a");
    log.clear();

    router.ExecuteRedraw();
    CHECK(log == (std::vector<std::string>{"a:redraw"}));

    router.ExecuteNavigate("b");
    log.clear();
    router.ExecuteRedraw();
    CHECK(log == (std::vector<std::string>{"b:redraw"}));  // 只有当前页
}

// ==================== 5. 删除节奏组件（工单 04） ====================

struct RhythmLog {
    int enter = 0;
    int cancel = 0;
    int confirm = 0;
};

DeleteRhythm MakeRhythm(RhythmLog* log) {
    DeleteRhythm r;
    r.on_enter_pending = [log] { ++log->enter; };
    r.on_cancel = [log] { ++log->cancel; };
    r.on_confirm = [log] { ++log->confirm; };
    return r;
}

KeyEvent MakeKey(Key key, KeyAction action) {
    KeyEvent e;
    e.key = key;
    e.action = action;
    return e;
}

// 四步节奏主干：长按 KEY 进待删 → 再长按 KEY 真删；可重复进入
void TestDeleteRhythmEnterConfirm() {
    RhythmLog log;
    DeleteRhythm r = MakeRhythm(&log);
    KeyEvent user_long = MakeKey(Key::kUser, KeyAction::kLongPress);

    // 空闲：KEY 长按 → 进待删，消费该事件
    CHECK(r.OnKey(user_long, 1000));
    CHECK(r.pending());
    CHECK(log.enter == 1);

    // 待删：再长按 KEY → 确认真删，消费，回空闲
    CHECK(r.OnKey(user_long, 2000));
    CHECK(log.confirm == 1);
    CHECK(log.cancel == 0);
    CHECK(!r.pending());

    // 节奏可复用（删下一条）
    CHECK(r.OnKey(user_long, 3000));
    CHECK(r.pending());
    CHECK(log.enter == 2);
}

// 取消路径：BOOT 短按（消费）/ 其它语义键（取消但放行）/ 原始事件（不影响）
void TestDeleteRhythmCancelPaths() {
    RhythmLog log;
    DeleteRhythm r = MakeRhythm(&log);
    KeyEvent user_long = MakeKey(Key::kUser, KeyAction::kLongPress);
    KeyEvent boot_short = MakeKey(Key::kBoot, KeyAction::kShortPress);

    // BOOT 短按 → 取消且消费（spec：BOOT 短按取消，不再走页面导航）
    r.OnKey(user_long, 0);
    CHECK(r.OnKey(boot_short, 500));
    CHECK(log.cancel == 1);
    CHECK(!r.pending());

    // 其它语义键 → 取消但不消费（页面/路由继续正常处理该键）
    r.OnKey(user_long, 1000);
    KeyEvent user_short = MakeKey(Key::kUser, KeyAction::kShortPress);
    CHECK(!r.OnKey(user_short, 1500));
    CHECK(log.cancel == 2);
    CHECK(!r.pending());

    r.OnKey(user_long, 2000);
    KeyEvent boot_long = MakeKey(Key::kBoot, KeyAction::kLongPress);
    CHECK(!r.OnKey(boot_long, 2500));  // 取消并放行 → 全局兜底返回
    CHECK(log.cancel == 3);

    r.OnKey(user_long, 3000);
    KeyEvent boot_dbl = MakeKey(Key::kBoot, KeyAction::kDoubleClick);
    CHECK(!r.OnKey(boot_dbl, 3500));  // 取消并放行 → 全局兜底对话
    CHECK(log.cancel == 4);

    // 原始事件（按下/松开）不影响节奏、不消费
    r.OnKey(user_long, 4000);
    CHECK(!r.OnKey(MakeKey(Key::kBoot, KeyAction::kPressDown), 4100));
    CHECK(!r.OnKey(MakeKey(Key::kBoot, KeyAction::kRelease), 4200));
    CHECK(r.pending());
    CHECK(log.cancel == 4);

    // 空闲态：除"KEY 长按进待删"外一律不消费（节奏对页面透明）
    r.Reset();
    CHECK(!r.OnKey(boot_short, 5000));
    CHECK(!r.OnKey(user_short, 5100));
    CHECK(log.cancel == 4);
    CHECK(log.enter == 5);  // 上面共进入待删 5 次（含 Reset 前）
}

// 超时：4 秒无操作自动取消（3999/4000ms 边界）
void TestDeleteRhythmTimeout() {
    RhythmLog log;
    DeleteRhythm r = MakeRhythm(&log);
    r.OnKey(MakeKey(Key::kUser, KeyAction::kLongPress), 1000);

    r.Tick(4999);  // 距进入 3999ms：未到
    CHECK(r.pending());
    CHECK(log.cancel == 0);
    r.Tick(5000);  // 恰好 4000ms → 自动取消
    CHECK(!r.pending());
    CHECK(log.cancel == 1);

    r.Tick(9999);  // 空闲后 Tick 无副作用
    CHECK(log.cancel == 1);
}

// 时钟回绕安全（uint32 毫秒差值运算）
void TestDeleteRhythmWraparound() {
    RhythmLog log;
    DeleteRhythm r = MakeRhythm(&log);
    const uint32_t near_wrap = 0xFFFFF000u;
    r.OnKey(MakeKey(Key::kUser, KeyAction::kLongPress), near_wrap);
    r.Tick(near_wrap + 3999);  // 回绕后的小数值
    CHECK(r.pending());
    r.Tick(near_wrap + 4000);
    CHECK(!r.pending());
    CHECK(log.cancel == 1);
}

// 闪烁相位：待删期间 250ms 半周期交替；空闲恒可见
void TestDeleteRhythmBlink() {
    DeleteRhythm r;  // 无回调也可运行（页面可只轮询相位）
    CHECK(r.BlinkVisible(0));  // 空闲恒"可见"
    r.OnKey(MakeKey(Key::kUser, KeyAction::kLongPress), 1000);
    CHECK(r.BlinkVisible(1000));   // 相位 0 → 可见
    CHECK(!r.BlinkVisible(1250));  // 半周期 → 隐藏
    CHECK(r.BlinkVisible(1500));   // 整周期 → 可见
    CHECK(!r.BlinkVisible(1750));
}

// 进入闸门（页面上下文不允许删除时透传）+ Reset 不触发回调
void TestDeleteRhythmGateAndReset() {
    RhythmLog log;
    DeleteRhythm r = MakeRhythm(&log);
    bool allow = false;
    r.can_enter = [&allow] { return allow; };
    KeyEvent user_long = MakeKey(Key::kUser, KeyAction::kLongPress);

    // 闸门拒绝：不消费、不进待删（KEY 长按交页面自身语义，如"确定/选择"）
    CHECK(!r.OnKey(user_long, 0));
    CHECK(!r.pending());
    CHECK(log.enter == 0);

    // 闸门放行
    allow = true;
    CHECK(r.OnKey(user_long, 100));
    CHECK(r.pending());

    // Reset：强制回空闲且不触发取消回调（页面 OnLeave 用，避免离开页时闪烁回调画已隐藏控件）
    r.Reset();
    CHECK(!r.pending());
    CHECK(log.cancel == 0);
    CHECK(log.enter == 1);
}

// ==================== 6. 全局兜底语义（工单 04） ====================

// 假 AudioControl：只记录调用（兜底只依赖 ToggleChat）
struct FakeAudio : rlcd_ui::AudioControl {
    int GetVolume() override { return 50; }
    void SetVolume(int) override {}
    void ToggleChat() override { ++toggle_count; }
    void AbortSpeaking() override { ++abort_count; }
    bool IsChatActive() override { return false; }
    int toggle_count = 0;
    int abort_count = 0;
};

// spec 修订终稿（工单 30）：页面未消费的按键 → BOOT 长按=回主菜单（清返回栈，
// 已在主菜单则无操作）；BOOT 双击=开始/停止 AI 对话。
// 任意页面可用（与唤醒词并存）；页面消费则兜底不触发。
void TestGlobalFallback() {
    std::vector<std::string> log;
    FakePage page_menu("menu", &log);
    FakePage page_a("a", &log);
    FakePage page_b("b", &log);
    PageRegistry registry;
    registry.Register(&page_menu);
    registry.Register(&page_a);
    registry.Register(&page_b);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));
    FakeAudio audio;
    router.SetFallbackAudio(&audio);
    router.ExecuteNavigate("a");

    KeyEvent boot_long = MakeKey(Key::kBoot, KeyAction::kLongPress);
    KeyEvent boot_dbl = MakeKey(Key::kBoot, KeyAction::kDoubleClick);
    KeyEvent boot_short = MakeKey(Key::kBoot, KeyAction::kShortPress);
    KeyEvent user_long = MakeKey(Key::kUser, KeyAction::kLongPress);

    // 未消费 BOOT 双击 → ToggleChat，页面不受影响
    router.ExecuteKey(boot_dbl);
    CHECK(audio.toggle_count == 1);
    CHECK(router.current_page() == &page_a);

    // 未消费 BOOT 长按 → 回主菜单（工单 30；即使无历史也不再退出框架）
    log.clear();
    router.ExecuteKey(boot_long);
    CHECK(router.current_page() == &page_menu);
    CHECK(router.back_depth() == 0);
    // FakePage 不消费但会记录按键本身（BOOT=0 LongPress=3），随后兜底回主菜单
    CHECK(log == (std::vector<std::string>{"a:key:0:3", "a:leave", "menu:build", "menu:enter"}));

    // 主菜单页长按 → 无操作（幂等：不重建、不退出框架，仅页面收到按键记录）
    log.clear();
    router.ExecuteKey(boot_long);
    CHECK(router.current_page() == &page_menu);
    CHECK(log == (std::vector<std::string>{"menu:key:0:3"}));
    CHECK(page_menu.build_count_ == 1);

    // 深栈：menu→a→b 后 BOOT 长按兜底直达 menu 并清空返回栈（工单 30 决策）
    router.ExecuteNavigate("a");
    router.ExecuteNavigate("b");
    CHECK(router.back_depth() == 2);  // [menu, a]
    log.clear();
    router.ExecuteKey(boot_long);
    CHECK(router.current_page() == &page_menu);
    CHECK(router.back_depth() == 0);
    CHECK(log == (std::vector<std::string>{"b:key:0:3", "b:leave", "menu:enter"}));

    // home 清栈后的 GoBack = 空栈退出框架（宿主回调兜底回主菜单，行为确定）
    log.clear();
    router.ExecuteBack();
    CHECK(router.current_page() == nullptr);
    CHECK(log == (std::vector<std::string>{"menu:leave"}));
    // 退出态可由 home 重新拉起主菜单（控制面 `home` 命令路径）
    log.clear();
    router.ExecuteHome();
    CHECK(router.current_page() == &page_menu);
    CHECK(log == (std::vector<std::string>{"menu:enter"}));

    // 页面已消费 → 兜底完全不触发
    router.ExecuteNavigate("a");
    page_a.consume_keys_ = true;
    int toggles = audio.toggle_count;
    router.ExecuteKey(boot_dbl);
    CHECK(audio.toggle_count == toggles);
    router.ExecuteKey(boot_long);
    CHECK(router.current_page() == &page_a);  // 消费 → 不回主菜单

    // 其它键未消费 → 无全局动作（KEY 长按=确定 属页面语义；BOOT 短按=下一项 属页面语义）
    page_a.consume_keys_ = false;
    router.ExecuteKey(user_long);
    router.ExecuteKey(boot_short);
    CHECK(router.current_page() == &page_a);
    CHECK(audio.toggle_count == toggles);

    // 原始事件（按下/松开）不触发兜底
    router.ExecuteKey(MakeKey(Key::kBoot, KeyAction::kPressDown));
    router.ExecuteKey(MakeKey(Key::kBoot, KeyAction::kRelease));
    CHECK(audio.toggle_count == toggles);
    CHECK(router.current_page() == &page_a);
}

// 未注入 AudioControl 时：双击兜底安全无操作；长按兜底（回主菜单）不依赖音频仍生效
void TestGlobalFallbackWithoutAudio() {
    std::vector<std::string> log;
    FakePage page_menu("menu", &log);
    FakePage page_a("a", &log);
    PageRegistry registry;
    registry.Register(&page_menu);
    registry.Register(&page_a);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());  // 不 SetFallbackAudio
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));
    router.ExecuteNavigate("a");

    router.ExecuteKey(MakeKey(Key::kBoot, KeyAction::kDoubleClick));  // 不崩溃即可
    CHECK(router.current_page() == &page_a);
    router.ExecuteKey(MakeKey(Key::kBoot, KeyAction::kLongPress));
    CHECK(router.current_page() == &page_menu);  // 工单 30：长按兜底=回主菜单
}

// ==================== 6.5 GoHome（工单 30：回主菜单直达 + 清栈） ====================

// GoHome 投递/执行分离 + 栈清理策略 + 幂等 + 未注册安全无操作
void TestRouterHome() {
    std::vector<std::string> log;
    FakePage page_menu("menu", &log);
    FakePage page_a("a", &log);
    FakePage page_b("b", &log);
    PageRegistry registry;
    registry.Register(&page_menu);
    registry.Register(&page_a);
    registry.Register(&page_b);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    // 深栈 menu→a→b；投递/执行分离：drain 前零副作用（与 NavigateTo/GoBack 同契约）
    router.ExecuteNavigate("menu");
    router.ExecuteNavigate("a");
    router.ExecuteNavigate("b");
    CHECK(router.back_depth() == 2);
    log.clear();
    router.GoHome();
    CHECK(router.current_page() == &page_b);  // 尚未执行
    CHECK(log.empty());
    executor.Drain();
    CHECK(router.current_page() == &page_menu);
    // home 清栈决策（工单 30）：直达根后历史全部丢弃，后续 GoBack 行为确定
    CHECK(router.back_depth() == 0);
    CHECK(log == (std::vector<std::string>{"b:leave", "menu:enter"}));

    // 幂等 + 清残留栈：menu→a→menu（栈 [menu, a]）→ home 只清栈、零导航动作
    router.ExecuteNavigate("a");
    router.ExecuteNavigate("menu");
    CHECK(router.back_depth() == 2);
    log.clear();
    router.ExecuteHome();
    CHECK(router.current_page() == &page_menu);
    CHECK(router.back_depth() == 0);
    CHECK(log.empty());  // 无 leave/enter/build
    CHECK(page_menu.build_count_ == 1);

    // home 后 GoBack = 空栈 → 退出框架（宿主回调兜底回主菜单，不再翻出残留历史）
    log.clear();
    router.ExecuteBack();
    CHECK(router.current_page() == nullptr);
    CHECK(log == (std::vector<std::string>{"menu:leave"}));

    // 退出框架态 home 直接重新拉起主菜单（不重建：menu 驻留未销毁）
    log.clear();
    router.ExecuteHome();
    CHECK(router.current_page() == &page_menu);
    CHECK(router.back_depth() == 0);
    CHECK(log == (std::vector<std::string>{"menu:enter"}));
}

// home 页未注册 → 安全无操作（当前页不受扰动、栈不动）
void TestRouterHomeMissingPage() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    PageRegistry registry;
    registry.Register(&page_a);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));
    router.ExecuteNavigate("a");

    log.clear();
    router.ExecuteHome();
    CHECK(router.current_page() == &page_a);
    CHECK(router.back_depth() == 0);
    CHECK(log.empty());
}

// home 三通道一致性（工单 30）：实体按键 BOOT 长按（未消费→全局兜底）与
// MCP self.ui.home / 串口 home（同一 HandleHome → GoHome）走同一 ExecuteHome。
// 按键通道多一条当前页按键分发记录（页面先收键再兜底），导航生命周期完全一致。
void TestHomeThreeChannel() {
    struct Harness {
        std::vector<std::string> log;
        FakePage menu{"menu", &log};
        FakePage a{"a", &log};
        PageRegistry registry;
        CollectingExecutor executor;
        UiRouter router;
        Harness() : router(registry, executor.fn()) {
            registry.Register(&menu);
            registry.Register(&a);
            router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));
            router.NavigateTo("menu");
            router.NavigateTo("a");
            executor.Drain();
            log.clear();
        }
    };
    KeyEvent boot_long = MakeKey(Key::kBoot, KeyAction::kLongPress);

    // 通道 1：实体按键 —— BOOT 长按（a 不消费 → 全局兜底 home）
    Harness h1;
    h1.router.PostKey(boot_long);
    CHECK(h1.executor.tasks.size() == 1);  // 投递、无内联执行
    h1.executor.Drain();
    CHECK(h1.router.current_page() == &h1.menu);
    CHECK(h1.router.back_depth() == 0);
    std::vector<std::string> channel_key = h1.log;

    // 通道 2：MCP self.ui.home —— 协议线程回调里 GoHome（HandleHome 胶合调用点）
    Harness h2;
    h2.router.GoHome();
    CHECK(h2.executor.tasks.size() == 1);
    h2.executor.Drain();

    // 通道 3：串口 home 命令 —— 与 MCP 同一 HandleHome → GoHome
    Harness h3;
    h3.router.GoHome();
    CHECK(h3.executor.tasks.size() == 1);
    h3.executor.Drain();

    // MCP/串口序列逐字一致；按键通道仅多一条页面按键记录（分发顺序使然）
    CHECK(h2.log == h3.log);
    CHECK(h2.log == (std::vector<std::string>{"a:leave", "menu:enter"}));
    CHECK(channel_key == (std::vector<std::string>{"a:key:0:3", "a:leave", "menu:enter"}));
}

// ==================== 7. 三通道分发一致性（工单 04） ====================

// 设备侧三通道胶合（ui/host/control_plane.cc + 按键状态机回调）最终调用的就是
// 这里模拟的同一组投递 API：按键=PostKey、MCP=NavRouter 接口 NavigateTo/GoBack、
// 串口=UiRouter NavigateTo/GoBack。断言：三种通道跑同一命令序列 → 页面生命周期
// 序列完全一致，且全部经过投递/执行分离（drain 前零副作用）。
void TestThreeChannelConsistency() {
    struct Harness {
        std::vector<std::string> log;
        FakePage a{"a", &log};
        FakePage b{"b", &log};
        PageRegistry registry;
        CollectingExecutor executor;
        UiRouter router;
        Harness() : router(registry, executor.fn()) {
            registry.Register(&a);
            registry.Register(&b);
            router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));
            router.NavigateTo("a");
            executor.Drain();
            log.clear();
        }
    };

    KeyEvent boot_short = MakeKey(Key::kBoot, KeyAction::kShortPress);
    boot_short.timestamp_ms = 777;

    // 通道 1：实体按键 —— 宿主壳把状态机语义事件经 PostKey 投递
    Harness h1;
    h1.router.PostKey(boot_short);
    h1.router.NavigateTo("b");
    h1.router.GoBack();
    CHECK(h1.executor.tasks.size() == 3);  // 全部投递、无内联执行
    h1.executor.Drain();
    std::vector<std::string> channel_key = h1.log;

    // 通道 2：MCP 工具 —— 协议线程回调里只持有 NavRouter 接口指针（工具注册处注入）
    Harness h2;
    rlcd_ui::NavRouter* nav = &h2.router;
    h2.router.PostKey(boot_short);
    nav->NavigateTo("b");   // self.ui.navigate(page) 胶合层调用点
    nav->GoBack();          // self.ui.back 胶合层调用点
    CHECK(h2.executor.tasks.size() == 3);
    h2.executor.Drain();

    // 通道 3：串口命令 —— `screen b` / `back` 胶合层调用同一 UiRouter 投递入口
    Harness h3;
    h3.router.PostKey(boot_short);
    h3.router.NavigateTo("b");
    h3.router.GoBack();
    CHECK(h3.executor.tasks.size() == 3);
    h3.executor.Drain();

    // 三通道行为完全一致（同一分发函数的外部可观测证据）
    CHECK(channel_key == h2.log);
    CHECK(channel_key == h3.log);
    // 序列内容健全性：按键达当前页（BOOT=0 ShortPress=2，时间戳透传）+ 导航生命周期完整
    CHECK(channel_key == (std::vector<std::string>{
                              "a:key:0:2", "a:leave", "b:build", "b:enter",
                              "b:leave", "a:enter"}));
    CHECK(h1.a.last_key_.timestamp_ms == 777);
}

// ==================== 8. 菜单模型（工单 05 主菜单纯逻辑） ====================

// 内存 SettingsStore：断言布局持久化行为（与模拟器 MockSettings 同契约）
struct FakeSettings : rlcd_ui::SettingsStore {
    std::string GetString(const char* ns, const char* key, const std::string& def) override {
        auto it = strings.find(Key(ns, key));
        return it != strings.end() ? it->second : def;
    }
    void SetString(const char* ns, const char* key, const std::string& value) override {
        strings[Key(ns, key)] = value;
    }
    int32_t GetInt(const char* ns, const char* key, int32_t def) override {
        auto it = ints.find(Key(ns, key));
        return it != ints.end() ? it->second : def;
    }
    void SetInt(const char* ns, const char* key, int32_t value) override {
        ints[Key(ns, key)] = value;
    }
    bool GetBool(const char* ns, const char* key, bool def) override {
        auto it = bools.find(Key(ns, key));
        return it != bools.end() ? it->second : def;
    }
    void SetBool(const char* ns, const char* key, bool value) override {
        bools[Key(ns, key)] = value;
    }

    static std::string Key(const char* ns, const char* key) {
        return std::string(ns) + "/" + key;
    }
    std::map<std::string, std::string> strings;
    std::map<std::string, int32_t> ints;
    std::map<std::string, bool> bools;
};

using rlcd_ui::MenuEntry;
using rlcd_ui::MenuLayout;
using rlcd_ui::MenuModel;

// 组装一个典型注册表：menu 自身 + 已实现的 weather + 调试页 hello/listdemo
struct MenuHarness {
    std::vector<std::string> log;
    FakePage menu{"menu", &log};
    FakePage weather{"weather", &log};
    FakePage hello{"hello", &log};
    FakePage listdemo{"listdemo", &log};
    PageRegistry registry;
    FakeSettings settings;
    MenuModel model;

    MenuHarness() : model(&registry, &settings) {
        registry.Register(&menu);
        registry.Register(&weather);
        registry.Register(&hello);
        registry.Register(&listdemo);
        model.Reload();
        model.LoadLayout();
    }
};

// 条目生成：spec 主菜单顺序的 9 个槽位在前，注册表其余页面按注册序追加；
// menu 自身不出现在菜单里；已注册槽位=可进入，未注册槽位=置灰占位。
// 工单 43：首槽位更名 home 主页；listdemo/chat 进隐藏名单（备忘 App 顶替
// listdemo 菜单位置；chat 被主页升格替代）。
void TestMenuModelEntries() {
    MenuHarness h;

    // 9 槽位 + hello = 10 条（menu 排除；listdemo 隐藏名单排除，工单 43）
    CHECK_EQ_int(h.model.count(), 10);

    // spec 主菜单顺序与标题（独立事实来源：spec "分期与范围" + 工单 05 占位清单
    // + 工单 43 首槽位更名）
    const char* expect_ids[] = {"home", "weather", "worldclock", "calendar", "music",
                                "pomodoro", "recorder", "pics", "settings"};
    const char* expect_titles[] = {"主页", "天气", "世界时钟", "月历", "音乐",
                                   "番茄钟", "录音机", "图片浏览", "设置"};
    for (int i = 0; i < 9; ++i) {
        CHECK_EQ_str(h.model.At(i).page_id.c_str(), expect_ids[i]);
        CHECK_EQ_str(h.model.At(i).title.c_str(), expect_titles[i]);
    }
    // weather 已注册 → 可进入；其余槽位未注册 → 置灰占位
    CHECK(!h.model.At(0).enabled);
    CHECK(h.model.At(1).enabled);
    for (int i = 2; i < 9; ++i) {
        CHECK(!h.model.At(i).enabled);
    }
    // 追加段 = 注册序（listdemo 隐藏后仅 hello），全部可进入
    CHECK_EQ_str(h.model.At(9).page_id.c_str(), "hello");
    CHECK(h.model.At(9).enabled);

    // 越界访问安全：返回空条目（不崩溃）
    CHECK(h.model.At(10).page_id.empty());
    CHECK(!h.model.At(10).enabled);

    // 注册表新增页面后 Reload → 对应槽位自动点亮（"新 App 注册后自动出现在菜单里"）；
    // 槽位命中不追加新条目，总数不变
    FakePage home("home", &h.log);
    CHECK(h.registry.Register(&home));
    h.model.Reload();
    CHECK_EQ_int(h.model.count(), 10);
    CHECK(h.model.At(0).enabled);
    CHECK_EQ_str(h.model.At(0).page_id.c_str(), "home");
    // home 不再重复出现在追加段
    bool home_twice = false;
    for (size_t i = 1; i < h.model.count(); ++i) {
        if (h.model.At(i).page_id == "home") home_twice = true;
    }
    CHECK(!home_twice);
}

// 导航：BOOT 短按=Next / KEY 短按=Prev 的模型语义，两端环绕（循环浏览）
void TestMenuModelNavigation() {
    MenuHarness h;

    CHECK_EQ_int(h.model.selected(), 0);
    h.model.Next();
    CHECK_EQ_int(h.model.selected(), 1);
    h.model.Prev();
    CHECK_EQ_int(h.model.selected(), 0);

    // 头部 Prev → 环绕到末尾；末尾 Next → 环绕到头部
    h.model.Prev();
    CHECK_EQ_int(h.model.selected(), 9);
    h.model.Next();
    CHECK_EQ_int(h.model.selected(), 0);

    // SetSelected 截断进合法区间
    h.model.SetSelected(999);
    CHECK_EQ_int(h.model.selected(), 9);
    h.model.SetSelected(-5);
    CHECK_EQ_int(h.model.selected(), 0);
}

// 置灰拦截：未注册槽位不可进入（SelectedPageId 为空串），已注册返回其 id
void TestMenuModelEnterGating() {
    MenuHarness h;

    // selected=0 → "主页"（home 未注册）：置灰，进入被拒
    CHECK(!h.model.SelectedEnabled());
    CHECK_EQ_str(h.model.SelectedPageId(), "");

    // selected=1 → 天气（已注册）：可进入
    h.model.Next();
    CHECK(h.model.SelectedEnabled());
    CHECK_EQ_str(h.model.SelectedPageId(), "weather");

    // Reload 后选中位保持（越界时截断）
    h.model.SetSelected(9);
    h.model.Reload();
    CHECK_EQ_int(h.model.selected(), 9);
}

// 布局持久化：SetLayout 写 SettingsStore（NVS ns/key 约定），重建后读回；
// 未设置/非法值 → 默认滑动排布；无 store 时内存态仍可切换但持久化失败。
void TestMenuModelLayoutPersistence() {
    {
        MenuHarness h;
        CHECK(h.model.layout() == MenuLayout::kSlide);  // 默认滑动
        CHECK(h.model.SetLayout(MenuLayout::kGrid));
    }
    // NVS 契约（ui/README 记录）：ns="ui" key="menu_layout" value="grid"
    CHECK_EQ_str(FakeSettings::Key("ui", "menu_layout").c_str(), "ui/menu_layout");

    // "重启"（新模型读同一 store）→ 网格保持
    std::vector<std::string> log;
    FakePage menu{"menu", &log};
    PageRegistry registry;
    registry.Register(&menu);
    FakeSettings settings;
    settings.SetString("ui", "menu_layout", "grid");
    MenuModel m2(&registry, &settings);
    m2.LoadLayout();
    CHECK(m2.layout() == MenuLayout::kGrid);

    // 解析规则："grid" → 网格；其它一切（含空串/未设置/非法值）→ 滑动
    CHECK(MenuModel::ParseLayout("grid") == MenuLayout::kGrid);
    CHECK(MenuModel::ParseLayout("slide") == MenuLayout::kSlide);
    CHECK(MenuModel::ParseLayout("") == MenuLayout::kSlide);
    CHECK(MenuModel::ParseLayout("nonsense") == MenuLayout::kSlide);
    CHECK_EQ_str(MenuModel::LayoutName(MenuLayout::kGrid), "grid");
    CHECK_EQ_str(MenuModel::LayoutName(MenuLayout::kSlide), "slide");

    // 切回滑动也持久化
    CHECK(m2.SetLayout(MenuLayout::kSlide));
    CHECK_EQ_str(settings.GetString("ui", "menu_layout", "grid").c_str(), "slide");

    // 无 SettingsStore：不崩溃，内存态可切换，持久化返回 false
    MenuModel m3(&registry, nullptr);
    m3.LoadLayout();
    CHECK(m3.layout() == MenuLayout::kSlide);
    CHECK(!m3.SetLayout(MenuLayout::kGrid));
    CHECK(m3.layout() == MenuLayout::kGrid);
}

// ==================== 9. UiRouter::PostTask（工单 05 扩展投递口） ====================

// 控制面 `menuview` 等命令用它把"UI 线程任务"投递过桥（与 PostKey 同款分离语义），
// 且不依赖框架是否激活（无活动页面也要能投递，例如菜单未打开时预刷新）。
void TestRouterPostTask() {
    std::vector<std::string> log;
    FakePage page_a("a", &log);
    PageRegistry registry;
    registry.Register(&page_a);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    int ran = 0;
    router.PostTask([&ran] { ++ran; });
    CHECK(ran == 0);                    // 绝不内联执行
    CHECK(executor.tasks.size() == 1);  // 已投递
    executor.Drain();
    CHECK(ran == 1);

    // 无活动页面也可投递（区别于 PostKey/PostRedraw 的短路）
    int ran2 = 0;
    router.PostTask([&ran2] { ++ran2; });
    CHECK(executor.tasks.size() == 1);
    executor.Drain();
    CHECK(ran2 == 1);
    CHECK(router.current_page() == nullptr);
}

// ==================== 10. 番茄钟视图模型（工单 13） ====================
//
// 期望值取自迁移前实现（独立事实来源）：
// - 倒计时格式 = PomodoroManager::getRemainingTimeStr 的 "%02d:%02d"；
// - 进度千分比 = data_update_task.cc 旧番茄钟轮询的 ((total-remaining)*1000)/total；
// - 状态卡文案 = 旧 data_update_task.cc 运行态覆盖文案（"白噪音播放中，专注进行中"/
//   "已暂停，说「继续番茄钟」可恢复"）。

using rlcd_ui::PomodoroModel;
using rlcd_ui::PomodoroSnapshot;
using rlcd_ui::PomodoroState;

PomodoroSnapshot MakeSnap(PomodoroState state, int remaining, int total, int minutes,
                          bool noise) {
    PomodoroSnapshot s;
    s.state = state;
    s.remaining_seconds = remaining;
    s.total_seconds = total;
    s.minutes = minutes;
    s.white_noise_enabled = noise;
    return s;
}

void TestPomodoroFormatCountdown() {
    CHECK_EQ_str(PomodoroModel::FormatCountdown(1500).c_str(), "25:00");
    CHECK_EQ_str(PomodoroModel::FormatCountdown(65).c_str(), "01:05");
    CHECK_EQ_str(PomodoroModel::FormatCountdown(59).c_str(), "00:59");
    CHECK_EQ_str(PomodoroModel::FormatCountdown(0).c_str(), "00:00");
    // 120 分钟档上限（MCP 工具 minutes 范围 1-120）：分钟位自然扩展
    CHECK_EQ_str(PomodoroModel::FormatCountdown(7200).c_str(), "120:00");
    // 防御：负值钳到 00:00
    CHECK_EQ_str(PomodoroModel::FormatCountdown(-5).c_str(), "00:00");
}

void TestPomodoroProgressPermille() {
    CHECK_EQ_int(PomodoroModel::ProgressPermille(1500, 1500), 0);     // 刚开始
    CHECK_EQ_int(PomodoroModel::ProgressPermille(750, 1500), 500);    // 半程
    CHECK_EQ_int(PomodoroModel::ProgressPermille(0, 1500), 1000);     // 结束
    CHECK_EQ_int(PomodoroModel::ProgressPermille(60, 60), 0);
    // 边界：total<=0 返回 0（旧代码 total>0 才计算）；越界钳位
    CHECK_EQ_int(PomodoroModel::ProgressPermille(30, 0), 0);
    CHECK_EQ_int(PomodoroModel::ProgressPermille(2000, 1500), 0);     // remaining>total
    CHECK_EQ_int(PomodoroModel::ProgressPermille(-1, 1500), 1000);    // remaining<0
}

void TestPomodoroStateTexts() {
    CHECK_EQ_str(PomodoroModel::StateText(PomodoroState::kIdle), "番茄钟 · 准备就绪");
    CHECK_EQ_str(PomodoroModel::StateText(PomodoroState::kCounting), "专注中");
    CHECK_EQ_str(PomodoroModel::StateText(PomodoroState::kPaused), "已暂停");

    // 底部卡左侧短文案：运行态优先番茄钟语义；空闲态跟随 AI 对话
    CHECK_EQ_str(PomodoroModel::CardEmotion(PomodoroState::kCounting, false), "专注");
    CHECK_EQ_str(PomodoroModel::CardEmotion(PomodoroState::kCounting, true), "专注");
    CHECK_EQ_str(PomodoroModel::CardEmotion(PomodoroState::kPaused, false), "暂停");
    CHECK_EQ_str(PomodoroModel::CardEmotion(PomodoroState::kIdle, true), "对话");
    CHECK_EQ_str(PomodoroModel::CardEmotion(PomodoroState::kIdle, false), "待命");
}

void TestPomodoroCardStatus() {
    // 运行中 + 白噪音可用：旧 data_update_task 覆盖文案（逐字保留）
    auto counting = MakeSnap(PomodoroState::kCounting, 900, 1500, 25, true);
    CHECK_EQ_str(PomodoroModel::CardStatus(counting, /*noise_available=*/true, false).c_str(),
                 "白噪音播放中，专注进行中");
    // 运行中 + 白噪音开但 SD 不可用：降级提示
    CHECK_EQ_str(PomodoroModel::CardStatus(counting, /*noise_available=*/false, false).c_str(),
                 "专注进行中（白噪音不可用）");
    // 运行中 + 白噪音关
    auto counting_no_noise = MakeSnap(PomodoroState::kCounting, 900, 1500, 25, false);
    CHECK_EQ_str(PomodoroModel::CardStatus(counting_no_noise, true, false).c_str(),
                 "专注进行中（白噪音已关）");
    // 暂停：旧文案（逐字保留）；对话状态不影响运行态文案
    auto paused = MakeSnap(PomodoroState::kPaused, 900, 1500, 25, true);
    CHECK_EQ_str(PomodoroModel::CardStatus(paused, true, false).c_str(),
                 "已暂停，说「继续番茄钟」可恢复");
    CHECK_EQ_str(PomodoroModel::CardStatus(paused, true, true).c_str(),
                 "已暂停，说「继续番茄钟」可恢复");
    // 空闲：AI 对话中 / 启动提示
    auto idle = MakeSnap(PomodoroState::kIdle, 0, 0, 25, true);
    CHECK_EQ_str(PomodoroModel::CardStatus(idle, true, true).c_str(), "AI 对话中…");
    CHECK_EQ_str(PomodoroModel::CardStatus(idle, true, false).c_str(),
                 "说「开始番茄钟」启动，或长按KEY");
}

void TestPomodoroInfoText() {
    // 空闲态 = 待启动设定（页面把待选分钟/白噪音合成快照传入）
    auto idle = MakeSnap(PomodoroState::kIdle, 0, 0, 25, true);
    CHECK_EQ_str(PomodoroModel::InfoText(idle, true).c_str(), "设定 25 分钟 · 白噪音开");
    auto idle_no_noise = MakeSnap(PomodoroState::kIdle, 0, 0, 45, false);
    CHECK_EQ_str(PomodoroModel::InfoText(idle_no_noise, true).c_str(), "设定 45 分钟 · 白噪音关");
    // 白噪音开但 SD 不可用：降级提示
    CHECK_EQ_str(PomodoroModel::InfoText(idle, false).c_str(),
                 "设定 25 分钟 · 白噪音不可用（无SD卡）");
    // 运行/暂停态 = 本轮设定
    auto counting = MakeSnap(PomodoroState::kCounting, 900, 1500, 25, true);
    CHECK_EQ_str(PomodoroModel::InfoText(counting, true).c_str(), "共 25 分钟 · 白噪音播放中");
    CHECK_EQ_str(PomodoroModel::InfoText(counting, false).c_str(), "共 25 分钟 · 白噪音不可用");
    auto paused = MakeSnap(PomodoroState::kPaused, 900, 1500, 60, false);
    CHECK_EQ_str(PomodoroModel::InfoText(paused, true).c_str(), "共 60 分钟 · 白噪音已关");
}

void TestPomodoroMinutesPresets() {
    // 档位循环：15 → 25 → 45 → 60 → 15
    CHECK_EQ_int(PomodoroModel::NextPresetMinutes(15), 25);
    CHECK_EQ_int(PomodoroModel::NextPresetMinutes(25), 45);
    CHECK_EQ_int(PomodoroModel::NextPresetMinutes(45), 60);
    CHECK_EQ_int(PomodoroModel::NextPresetMinutes(60), 15);
    // 不在档位上：取第一个大于当前值的档位；超过最大档回绕到首档
    CHECK_EQ_int(PomodoroModel::NextPresetMinutes(20), 25);
    CHECK_EQ_int(PomodoroModel::NextPresetMinutes(5), 15);
    CHECK_EQ_int(PomodoroModel::NextPresetMinutes(100), 15);

    // 分钟钳位：与 MCP 工具 self.pomodoro.start 的范围一致（1-120）
    CHECK_EQ_int(PomodoroModel::ClampMinutes(25), 25);
    CHECK_EQ_int(PomodoroModel::ClampMinutes(0), 1);
    CHECK_EQ_int(PomodoroModel::ClampMinutes(-3), 1);
    CHECK_EQ_int(PomodoroModel::ClampMinutes(121), 120);
}

void TestPomodoroFinishedTexts() {
    // 自然结束提醒（屏幕侧文案；声音在设备 manager 侧）
    CHECK_EQ_str(PomodoroModel::FinishedStateText(), "时间到！专注完成");
    CHECK(std::string(PomodoroModel::FinishedCardStatus()).find("休息") != std::string::npos);
    CHECK(PomodoroModel::kFinishedBannerMs >= 5000);  // 横幅停留足够看到
}

// ==================== 11. ChatViewModel（工单 06：对话页视图模型） =============
void TestChatModelStateText() {
    using rlcd_ui::ChatState;
    // 状态映射（spec 用户故事 10：待机/聆听/思考/播报视觉可区分的文字源；
    // 省略号用 ASCII 点——48px 字体无 U+2026 字形）
    CHECK_EQ_str(rlcd_ui::ChatViewModel::StateText(ChatState::kIdle), "待机");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::StateText(ChatState::kConnecting), "连接中...");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::StateText(ChatState::kListening), "聆听中...");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::StateText(ChatState::kThinking), "思考中...");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::StateText(ChatState::kSpeaking), "播报中...");
}

void TestChatModelEmotionText() {
    // 与 legacy CustomLcdDisplay::SetEmotion 的 21 种情绪映射对齐
    CHECK_EQ_str(rlcd_ui::ChatViewModel::EmotionText("neutral"), "待命");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::EmotionText("happy"), "开心");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::EmotionText("thinking"), "思考");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::EmotionText("confused"), "困惑");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::EmotionText("microchip_ai"), "就绪");
    // 未知/空情绪回退"待命"，绝不显示英文原文
    CHECK_EQ_str(rlcd_ui::ChatViewModel::EmotionText("whatever"), "待命");
    CHECK_EQ_str(rlcd_ui::ChatViewModel::EmotionText(nullptr), "待命");
}

void TestChatModelComposeTranscript() {
    using rlcd_ui::ChatMessage;

    // 空列表 → 空串
    CHECK(rlcd_ui::ChatViewModel::ComposeTranscript({}, 200).empty());

    // 角色前缀 + 换行拼接
    std::vector<ChatMessage> msgs = {
        {"user", "今天天气怎么样？"},
        {"assistant", "上海今天多云。"},
        {"system", "时间到！"},
    };
    const std::string composed = rlcd_ui::ChatViewModel::ComposeTranscript(msgs, 4096);
    CHECK_EQ_str(composed.c_str(), "我: 今天天气怎么样？\nAI: 上海今天多云。\n› 时间到！");

    // 滚动窗口：预算不足时从最旧一条开始整条丢弃（保尾）
    // 每条组合后："我: 今天天气怎么样？"=3+22=25B？按字节数：前缀"我: "5B + 文本30B
    // 预算取"最后两条 + 分隔符"的大小 → 恰好挤掉第一条
    const std::string last_two = rlcd_ui::ChatViewModel::ComposeTranscript(
        {msgs[1], msgs[2]}, 4096);
    const size_t budget = last_two.size();
    CHECK_EQ_str(rlcd_ui::ChatViewModel::ComposeTranscript(msgs, budget).c_str(),
                 last_two.c_str());

    // 预算再小一档：只剩最后一条
    const std::string only_last = rlcd_ui::ChatViewModel::ComposeTranscript({msgs[2]}, 4096);
    CHECK_EQ_str(rlcd_ui::ChatViewModel::ComposeTranscript(msgs, only_last.size()).c_str(),
                 only_last.c_str());

    // 单条超预算：头部按 UTF-8 字符边界截断并加 "…" 前缀（不切断多字节字符）
    ChatMessage long_msg{"assistant", "一二三四五六七八九十"};  // 每字 3B，共 30B
    const std::string trimmed = rlcd_ui::ChatViewModel::ComposeTranscript({long_msg}, 14);
    // 预算 14B = "AI: "4B + "…"3B + 尾串 ≤7B → 取整字符"九十"(6B)，共 13B
    CHECK_EQ_str(trimmed.c_str(), "AI: …九十");
    // 预算宽裕时不截断
    CHECK_EQ_str(rlcd_ui::ChatViewModel::ComposeTranscript({long_msg}, 4096).c_str(),
                 "AI: 一二三四五六七八九十");

    // 预算小于角色前缀：直接尾部截取原文（仍保证 UTF-8 边界 + ≤预算）
    const std::string tiny = rlcd_ui::ChatViewModel::ComposeTranscript({long_msg}, 6);
    CHECK(tiny.size() <= 6);
    CHECK_EQ_str(tiny.c_str(), "九十");
}

// ==================== 12. ChatFlowPolicy（工单 06：自动进入/退出对话页） ====================

void TestChatFlowPolicy() {
    using rlcd_ui::ChatFlowPolicy;
    using Action = rlcd_ui::ChatFlowPolicy::Action;
    ChatFlowPolicy policy;

    // 空闲 + 任意页面：无动作
    CHECK(policy.OnTick(/*active=*/false, /*on_chat=*/false) == Action::kNone);
    CHECK(policy.OnTick(false, true) == Action::kNone);  // 手动进对话页待机：不驱逐

    // 对话激活 + 不在对话页 → 自动进入（仅此一次）
    CHECK(policy.OnTick(/*active=*/true, /*on_chat=*/false) == Action::kEnterChat);
    CHECK(policy.auto_entered());
    CHECK(policy.OnTick(true, /*on_chat=*/true) == Action::kNone);
    CHECK(policy.OnTick(true, true) == Action::kNone);

    // 对话结束：宽限 kExitGraceTicks 个 tick 后才退出（防状态抖动）
    CHECK(policy.OnTick(/*active=*/false, true) == Action::kNone);
    CHECK(policy.OnTick(false, true) == Action::kNone);
    CHECK(policy.auto_entered());
    CHECK(policy.OnTick(false, true) == Action::kExitChat);  // 第 3 个不活跃 tick
    CHECK(!policy.auto_entered());

    // 退出后回到普通策略：不重复触发
    CHECK(policy.OnTick(false, false) == Action::kNone);

    // 宽限期内对话恢复 → 取消退出计时
    CHECK(policy.OnTick(true, false) == Action::kEnterChat);
    CHECK(policy.OnTick(false, true) == Action::kNone);
    CHECK(policy.OnTick(true, true) == Action::kNone);   // 恢复活跃
    CHECK(policy.OnTick(false, true) == Action::kNone);  // 计时重新开始
    CHECK(policy.OnTick(false, true) == Action::kNone);
    CHECK(policy.OnTick(false, true) == Action::kExitChat);

    // 用户手动离开对话页（如 BOOT 长按返回）→ 清除自动标记，不再强制拉回/退出
    CHECK(policy.OnTick(true, false) == Action::kEnterChat);
    CHECK(policy.OnTick(true, true) == Action::kNone);
    CHECK(policy.OnTick(true, false) == Action::kNone);  // 用户已离开：不重新进入
    CHECK(!policy.auto_entered());
    CHECK(policy.OnTick(false, false) == Action::kNone);

    // 用户手动进对话页后开始对话（非自动进入）→ 结束不自动退出
    CHECK(policy.OnTick(false, true) == Action::kNone);  // 手动在页、未激活
    CHECK(policy.OnTick(true, true) == Action::kNone);   // 激活也不触发 enter
    CHECK(policy.OnTick(false, true) == Action::kNone);
    CHECK(policy.OnTick(false, true) == Action::kNone);
    CHECK(policy.OnTick(false, true) == Action::kNone);
    CHECK(policy.OnTick(false, true) == Action::kNone);  // 无自动标记 → 永不 kExitChat

    // Reset：清掉自动标记
    CHECK(policy.OnTick(true, false) == Action::kEnterChat);
    policy.Reset();
    CHECK(!policy.auto_entered());
    CHECK(policy.OnTick(false, true) == Action::kNone);
}

// ==================== 13. UiRouter × ChatFeed 集成（工单 06） ====================

// 假对话数据源：状态/情绪/消息全可注入
class FakeChatFeed : public rlcd_ui::ChatFeed {
public:
    rlcd_ui::ChatState GetState() override { return state; }
    std::string GetEmotion() override { return emotion; }
    std::vector<rlcd_ui::ChatMessage> GetMessages() override { return messages; }

    rlcd_ui::ChatState state = rlcd_ui::ChatState::kIdle;
    std::string emotion = "neutral";
    std::vector<rlcd_ui::ChatMessage> messages;
};

void TestRouterChatFlow() {
    std::vector<std::string> log;
    FakePage menu("menu", &log);
    FakePage chat("chat", &log);
    PageRegistry registry;
    registry.Register(&menu);
    registry.Register(&chat);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    FakeChatFeed feed;
    router.SetChatFlow(&feed);  // 默认对话页 id = "chat"

    router.ExecuteNavigate("menu");
    log.clear();

    // 空闲：redraw 只分发页面，无导航
    router.ExecuteRedraw();
    CHECK(router.current_page() == &menu);
    CHECK(log == (std::vector<std::string>{"menu:redraw"}));

    // 对话激活（双击兜底 ToggleChat / 唤醒词皆然）→ 下一次 redraw tick 自动进对话页
    feed.state = rlcd_ui::ChatState::kConnecting;
    log.clear();
    router.ExecuteRedraw();
    CHECK(router.current_page() == &chat);
    CHECK(log == (std::vector<std::string>{"menu:leave", "chat:build", "chat:enter",
                                           "chat:redraw"}));
    CHECK(router.back_depth() == 1);  // menu 压入返回栈

    // 播报结束 → 宽限 3 tick 后自动回退到拉起前页面
    feed.state = rlcd_ui::ChatState::kIdle;
    router.ExecuteRedraw();
    router.ExecuteRedraw();
    CHECK(router.current_page() == &chat);
    log.clear();
    router.ExecuteRedraw();  // 第 3 个不活跃 tick
    CHECK(router.current_page() == &menu);
    CHECK(log == (std::vector<std::string>{"chat:leave", "menu:enter", "menu:redraw"}));

    // 未注入 ChatFeed 的路由：redraw 行为与工单 05 前完全一致（零回归）
    UiRouter plain_router(registry, executor.fn());
    plain_router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));
    plain_router.ExecuteNavigate("menu");
    feed.state = rlcd_ui::ChatState::kSpeaking;
    log.clear();
    plain_router.ExecuteRedraw();
    CHECK(plain_router.current_page() == &menu);  // 无 feed → 不自动跳
    CHECK(log == (std::vector<std::string>{"menu:redraw"}));
}

// 工单 50 路由级回归：粘性对话页（设备形态：主页即对话页）上原地激活对话后，
// 对话中第一次切页不得被 chat flow 顶回；下一轮对话自动进入语义保留。
void TestRouterChatFlowNoBounce() {
    std::vector<std::string> log;
    FakePage menu("menu", &log);
    FakePage chat("chat", &log);
    PageRegistry registry;
    registry.Register(&menu);
    registry.Register(&chat);

    CollectingExecutor executor;
    UiRouter router(registry, executor.fn());
    router.SetParent(reinterpret_cast<lv_obj_t*>(0x1234));

    FakeChatFeed feed;
    router.SetChatFlow(&feed, "chat", /*sticky_chat_page=*/true);

    router.ExecuteNavigate("chat");   // 用户手动停在对话页（= 设备的主页）
    feed.state = rlcd_ui::ChatState::kListening;  // 双击原地进对话
    router.ExecuteRedraw();
    router.ExecuteRedraw();
    CHECK(router.current_page() == &chat);

    log.clear();
    router.ExecuteNavigate("menu");   // 对话中第一次切页
    router.ExecuteRedraw();           // 旧版：此 tick 自动进入把 menu 顶回 chat
    CHECK(router.current_page() == &menu);
    CHECK(log == (std::vector<std::string>{"chat:leave", "menu:build", "menu:enter",
                                           "menu:redraw"}));

    // 对话结束后新一轮激活（用户在别页）→ 自动进入依旧生效
    feed.state = rlcd_ui::ChatState::kIdle;
    router.ExecuteRedraw();
    feed.state = rlcd_ui::ChatState::kConnecting;
    log.clear();
    router.ExecuteRedraw();
    CHECK(router.current_page() == &chat);
}

// ==================== 14. 设置模型（工单 07 设置页纯逻辑） ====================

// 假 AudioControl：音量读写记录（volume 条目活值来源 + Confirm 落点）
struct FakeAudioForSettings : rlcd_ui::AudioControl {
    int GetVolume() override { return volume; }
    void SetVolume(int v) override { volume = v < 0 ? 0 : (v > 100 ? 100 : v); }
    void ToggleChat() override {}
    void AbortSpeaking() override {}
    bool IsChatActive() override { return false; }
    int volume = 70;
};

using rlcd_ui::SettingsModel;
using SettingsKind = rlcd_ui::SettingsModel::Kind;
using SettingsState = rlcd_ui::SettingsModel::State;

// 条目表契约：spec"设置页条目清单"（工单 07 交付物 1）的独立事实来源。
// key 是 MCP self.settings.get/set 与串口 settings 命令的对外契约，不可漂移。
void TestSettingsModelEntries() {
    // 10 个条目、顺序、key、种类（音量/对比度/排布/时区/小时制/WiFi/SD/系统信息/版本/文本引导）
    CHECK_EQ_int(SettingsModel::kEntryCount, 10);
    const char* expect_keys[] = {"volume", "contrast", "menu_layout", "timezone",
                                 "hour_format", "wifi", "sdcard", "sysinfo",
                                 "version", "textcfg"};
    const SettingsKind expect_kinds[] = {
        SettingsKind::kInt, SettingsKind::kInt, SettingsKind::kChoice,
        SettingsKind::kChoice, SettingsKind::kChoice, SettingsKind::kAction,
        SettingsKind::kAction, SettingsKind::kInfo, SettingsKind::kInfo,
        SettingsKind::kAction};  // textcfg：工单 08 升级为"打开 Web 配置"动作条目
    for (size_t i = 0; i < SettingsModel::kEntryCount; ++i) {
        CHECK_EQ_str(SettingsModel::kEntries[i].key, expect_keys[i]);
        CHECK(SettingsModel::kEntries[i].kind == expect_kinds[i]);
        CHECK(SettingsModel::kEntries[i].title != nullptr);
        CHECK(SettingsModel::kEntries[i].title[0] != '\0');
    }

    // FindEntry：已知 key 命中、未知/空返回 nullptr
    CHECK(SettingsModel::FindEntry("volume") == &SettingsModel::kEntries[0]);
    CHECK(SettingsModel::FindEntry("timezone") == &SettingsModel::kEntries[3]);
    CHECK(SettingsModel::FindEntry("nope") == nullptr);
    CHECK(SettingsModel::FindEntry(nullptr) == nullptr);
    CHECK(SettingsModel::FindEntry("") == nullptr);

    // 值域契约（工单交付物 2/6：取值范围写进 MCP description 的数据源）
    const auto* volume = SettingsModel::FindEntry("volume");
    CHECK_EQ_int(volume->min, 0);
    CHECK_EQ_int(volume->max, 100);
    CHECK_EQ_int(volume->step, 5);
    const auto* contrast = SettingsModel::FindEntry("contrast");
    CHECK_EQ_int(contrast->min, 13);   // 0x0D 推荐下限
    CHECK_EQ_int(contrast->max, 21);   // 0x15 推荐上限
    CHECK_EQ_int(contrast->step, 1);
    CHECK_EQ_int(SettingsModel::kContrastDefault, 17);  // 0x11 出厂最佳

    // 选项表：menu_layout 与工单 05 NVS 契约同值（slide/grid）；hour_format=24/12
    const auto* layout = SettingsModel::FindEntry("menu_layout");
    CHECK_EQ_int(layout->option_count, 2);
    CHECK_EQ_str(layout->options[0].value, "slide");
    CHECK_EQ_str(layout->options[1].value, "grid");
    const auto* hour = SettingsModel::FindEntry("hour_format");
    CHECK_EQ_int(hour->option_count, 2);
    CHECK_EQ_str(hour->options[0].value, "24");
    CHECK_EQ_str(hour->options[1].value, "12");
    // 时区预设 ≥4 个且含中国默认 CST-8
    const auto* tz = SettingsModel::FindEntry("timezone");
    CHECK(tz->option_count >= 4);
    CHECK_EQ_str(tz->options[0].value, "CST-8");
    // 动作选项：wifi=重新配网/断开，sdcard=重挂载
    const auto* wifi = SettingsModel::FindEntry("wifi");
    CHECK_EQ_int(wifi->option_count, 2);
    CHECK_EQ_str(wifi->options[0].value, "reconfig");
    CHECK_EQ_str(wifi->options[1].value, "disconnect");
    const auto* sd = SettingsModel::FindEntry("sdcard");
    CHECK_EQ_int(sd->option_count, 1);
    CHECK_EQ_str(sd->options[0].value, "remount");
    // textcfg（工单 08）：单动作"打开 Web 配置"（value=open，三入口同分发）
    const auto* textcfg = SettingsModel::FindEntry("textcfg");
    CHECK_EQ_int(textcfg->option_count, 1);
    CHECK(textcfg->option_count == 1 && textcfg->options != nullptr &&
          std::strcmp(textcfg->options[0].value, "open") == 0);

    // key 分类辅助（控制面分发用）
    CHECK(SettingsModel::IsActionKey("wifi"));
    CHECK(SettingsModel::IsActionKey("sdcard"));
    CHECK(SettingsModel::IsActionKey("textcfg"));
    CHECK(!SettingsModel::IsActionKey("volume"));
    CHECK(SettingsModel::IsInfoKey("sysinfo"));
    CHECK(SettingsModel::IsInfoKey("version"));
    CHECK(!SettingsModel::IsInfoKey("textcfg"));
    CHECK(!SettingsModel::IsInfoKey("wifi"));

    // KeysList 含全部 key（MCP description / 报错提示的事实来源）
    const std::string keys = SettingsModel::KeysList();
    for (const char* k : expect_keys) {
        CHECK(keys.find(k) != std::string::npos);
    }

    // NVS 契约常量（README 记录 + data_update_task/ui_host 开机恢复读同一 key）
    CHECK_EQ_str(SettingsModel::kSettingsNs, "ui");
    CHECK_EQ_str(SettingsModel::kContrastKey, "contrast");
    CHECK_EQ_str(SettingsModel::kTimezoneKey, "timezone");
    CHECK_EQ_str(SettingsModel::kHourFormatKey, "hour_format");
}

// 列表导航：BOOT 短按=Next / KEY 短按=Prev（两端环绕），窗口跟随滚动
void TestSettingsModelNavigation() {
    FakeSettings store;
    FakeAudioForSettings audio;
    SettingsModel m(&store, &audio);

    CHECK(m.state() == SettingsState::kList);
    CHECK_EQ_int(m.selected(), 0);
    CHECK_EQ_int(m.count(), 10);
    CHECK_EQ_int(m.window_start(), 0);

    m.Next();
    CHECK_EQ_int(m.selected(), 1);
    m.Prev();
    CHECK_EQ_int(m.selected(), 0);
    m.Prev();  // 头部环绕到末尾
    CHECK_EQ_int(m.selected(), 9);
    m.Next();  // 末尾环绕回头部
    CHECK_EQ_int(m.selected(), 0);

    // 窗口滚动：可见 7 行，选中第 8 项（index 7）时窗口起点后移
    m.set_visible_rows(7);
    for (int i = 0; i < 7; ++i) m.Next();  // selected=7
    CHECK_EQ_int(m.selected(), 7);
    CHECK_EQ_int(m.window_start(), 1);  // 7 - 7 + 1
    m.Prev();  // selected=6：仍在窗口 [1,8) 内，窗口保持
    CHECK_EQ_int(m.window_start(), 1);
    m.Prev();  // selected=5：仍在窗口内，保持
    CHECK_EQ_int(m.window_start(), 1);
    // SetSelected 截断 + 窗口同步
    m.SetSelected(999);
    CHECK_EQ_int(m.selected(), 9);
    CHECK_EQ_int(m.window_start(), 3);  // 9 - 7 + 1
    m.SetSelected(-5);
    CHECK_EQ_int(m.selected(), 0);
    CHECK_EQ_int(m.window_start(), 0);  // 越出窗口上沿 → 跟随并截断到 0

    // 越界 At 安全（空条目）
    CHECK(m.At(99).key != nullptr);
    CHECK_EQ_str(m.At(99).key, "");
}

// 编辑生命周期（数值类）：进入带活值 / ±step 截断 / 确认生效 / 取消放弃
void TestSettingsModelEditInt() {
    FakeSettings store;
    FakeAudioForSettings audio;
    audio.volume = 70;
    SettingsModel m(&store, &audio);

    // selected=0 → volume。KEY 长按=Enter：编辑值从活值起步
    CHECK(m.Enter());
    CHECK(m.state() == SettingsState::kEdit);
    CHECK_EQ_str(m.EditedKey(), "volume");
    CHECK_EQ_int(m.edit_int(), 70);
    CHECK_EQ_str(m.EditValueText().c_str(), "70");

    // BOOT 短按=-step / KEY 短按=+step（step=5），越界截断
    m.Adjust(+1);
    CHECK_EQ_int(m.edit_int(), 75);
    m.Adjust(-1);
    m.Adjust(-1);
    CHECK_EQ_int(m.edit_int(), 65);
    for (int i = 0; i < 30; ++i) m.Adjust(+1);
    CHECK_EQ_int(m.edit_int(), 100);  // 上截断
    for (int i = 0; i < 40; ++i) m.Adjust(-1);
    CHECK_EQ_int(m.edit_int(), 0);    // 下截断
    m.Adjust(+1);
    CHECK_EQ_int(m.edit_int(), 5);

    // Cancel（BOOT 长按）：回列表、活值不变、不持久化
    m.Cancel();
    CHECK(m.state() == SettingsState::kList);
    CHECK_EQ_int(audio.volume, 70);
    CHECK_EQ_str(m.EditedKey(), "");

    // Confirm（KEY 长按）：volume 走 AudioControl（codec 即持久化）
    CHECK(m.Enter());
    m.Adjust(+1);  // 70 → 75
    CHECK(m.Confirm());
    CHECK(m.state() == SettingsState::kList);
    CHECK_EQ_int(audio.volume, 75);
    // 列表行显示活值
    CHECK_EQ_str(m.ValueText(0).c_str(), "75");

    // contrast（selected=1）：NVS int 持久化，缺省 17
    m.Next();
    CHECK_EQ_str(m.At(1).key, "contrast");
    CHECK_EQ_str(m.ValueText(1).c_str(), "17");  // 默认值
    CHECK(m.Enter());
    CHECK_EQ_int(m.edit_int(), 17);
    m.Adjust(-1);
    m.Adjust(-1);
    CHECK(m.Confirm());
    CHECK_EQ_int(store.ints[FakeSettings::Key("ui", "contrast")], 15);

    // 非编辑态 Confirm/Adjust 无效（页面误调安全）
    CHECK(!m.Confirm());
    m.Adjust(+1);
    CHECK_EQ_int(store.ints[FakeSettings::Key("ui", "contrast")], 15);
}

// 编辑生命周期（选项类）：从当前存储值起步、循环环绕、确认写规范值
void TestSettingsModelEditChoice() {
    FakeSettings store;
    FakeAudioForSettings audio;
    SettingsModel m(&store, &audio);

    // menu_layout（selected=2）：默认 slide；循环 slide→grid→slide
    m.SetSelected(2);
    CHECK_EQ_str(m.ValueText(2).c_str(), "滑动");
    CHECK(m.Enter());
    CHECK_EQ_int(m.edit_option(), 0);
    CHECK_EQ_str(m.EditValueText().c_str(), "滑动");
    m.Adjust(+1);
    CHECK_EQ_str(m.EditValueText().c_str(), "网格");
    m.Adjust(+1);  // 环绕
    CHECK_EQ_int(m.edit_option(), 0);
    m.Adjust(-1);  // 反向环绕
    CHECK_EQ_int(m.edit_option(), 1);
    CHECK(m.Confirm());
    // NVS 契约与工单 05 menuview 同一 ns/key（自动互通）
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "menu_layout")].c_str(), "grid");
    CHECK_EQ_str(m.ValueText(2).c_str(), "网格");

    // 再进入：从存储值对应选项起步
    CHECK(m.Enter());
    CHECK_EQ_int(m.edit_option(), 1);
    m.Cancel();

    // hour_format（selected=4）：24↔12，确认持久化 "12"
    m.SetSelected(4);
    CHECK(m.Enter());
    m.Adjust(+1);
    CHECK(m.Confirm());
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "hour_format")].c_str(), "12");
    CHECK_EQ_str(m.ValueText(4).c_str(), "12小时");

    // timezone（selected=3）：预设循环；自定义 POSIX 串原样显示、编辑从 0 起步
    m.SetSelected(3);
    CHECK_EQ_str(m.ValueText(3).c_str(), "中国");
    store.SetString("ui", "timezone", "GMT0BST,M3.5.0,M10.5.0");
    CHECK_EQ_str(m.ValueText(3).c_str(), "GMT0BST,M3.5.0,M10.5.0");
    CHECK(m.Enter());
    CHECK_EQ_int(m.edit_option(), 0);  // 自定义串不在预设 → 从头循环
    m.Adjust(+1);
    CHECK(m.Confirm());
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "timezone")].c_str(), "JST-9");
    CHECK_EQ_str(m.ValueText(3).c_str(), "日本");
}

// 动作与信息条目：动作 Confirm 不落盘、只报告 key/value；信息态进出
void TestSettingsModelActionAndInfo() {
    FakeSettings store;
    FakeAudioForSettings audio;
    SettingsModel m(&store, &audio);

    // wifi（selected=5）：选项 [重新配网, 断开]
    m.SetSelected(5);
    CHECK_EQ_str(m.ValueText(5).c_str(), "重新配网/断开");
    CHECK(m.Enter());
    CHECK(m.state() == SettingsState::kEdit);
    CHECK_EQ_str(m.EditedKey(), "wifi");
    CHECK_EQ_str(m.EditedValue().c_str(), "reconfig");
    m.Adjust(+1);
    CHECK_EQ_str(m.EditedValue().c_str(), "disconnect");
    CHECK(m.Confirm());
    CHECK(m.state() == SettingsState::kList);
    CHECK(store.strings.empty());  // 动作不持久化

    // sdcard（selected=6）：单选项
    m.SetSelected(6);
    CHECK_EQ_str(m.ValueText(6).c_str(), "重挂载");
    CHECK(m.Enter());
    CHECK_EQ_str(m.EditedValue().c_str(), "remount");
    m.Cancel();
    CHECK(m.state() == SettingsState::kList);

    // sysinfo/version（7..8）：KEY 长按 → 信息态；Cancel 回列表
    for (int i = 7; i <= 8; ++i) {
        m.SetSelected(i);
        CHECK_EQ_str(m.ValueText(i).c_str(), "查看>");
        CHECK(m.Enter());
        CHECK(m.state() == SettingsState::kInfo);
        // 信息态 Adjust/Confirm 无效
        m.Adjust(+1);
        CHECK(!m.Confirm());
        m.Cancel();
        CHECK(m.state() == SettingsState::kList);
    }

    // textcfg（selected=9，工单 08）：动作条目，单选项"打开 Web 配置"；
    // Confirm 不落盘（页面读 EditedKey/EditedValue 后执行开启动作）
    m.SetSelected(9);
    CHECK_EQ_str(m.ValueText(9).c_str(), "打开Web配置");
    CHECK(m.Enter());
    CHECK(m.state() == SettingsState::kEdit);
    CHECK_EQ_str(m.EditedKey(), "textcfg");
    CHECK_EQ_str(m.EditedValue().c_str(), "open");
    CHECK(m.Confirm());
    CHECK(m.state() == SettingsState::kList);
    CHECK(store.strings.empty());  // 动作不持久化

    // 编辑/信息态再 Enter 无效（防重入）
    m.SetSelected(7);
    CHECK(m.Enter());
    CHECK(!m.Enter());
}

// 控制面共用入口：MCP self.settings.set / 串口 settings set 与 UI 同一套校验。
// 数值截断、选项大小写不敏感落规范值、timezone 放行自定义 POSIX 串、
// 动作/信息 key 拒绝、未知 key 报错带清单。
void TestSettingsModelSetGetByString() {
    FakeSettings store;
    FakeAudioForSettings audio;
    audio.volume = 60;
    SettingsModel m(&store, &audio);
    std::string err;

    // 数值：合法 / 越界截断 / 非数字拒绝
    CHECK(m.SetValueFromString("volume", "75", &err));
    CHECK_EQ_int(audio.volume, 75);
    CHECK(m.SetValueFromString("volume", "150", &err));
    CHECK_EQ_int(audio.volume, 100);  // 上截断
    CHECK(m.SetValueFromString("volume", "-3", &err));
    CHECK_EQ_int(audio.volume, 0);    // 下截断
    CHECK(!m.SetValueFromString("volume", "abc", &err));
    CHECK(!err.empty());
    CHECK(!m.SetValueFromString("volume", "", &err));
    CHECK(m.SetValueFromString("contrast", "15", &err));
    CHECK_EQ_int(store.ints[FakeSettings::Key("ui", "contrast")], 15);
    CHECK(m.SetValueFromString("contrast", "99", &err));
    CHECK_EQ_int(store.ints[FakeSettings::Key("ui", "contrast")], 21);  // 截断

    // 选项：大小写不敏感 → 落规范值；非法值拒绝并带取值清单
    CHECK(m.SetValueFromString("menu_layout", "GRID", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "menu_layout")].c_str(), "grid");
    CHECK(!m.SetValueFromString("menu_layout", "xyz", &err));
    CHECK(err.find("slide") != std::string::npos);
    CHECK(m.SetValueFromString("hour_format", "12", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "hour_format")].c_str(), "12");
    CHECK(!m.SetValueFromString("hour_format", "13", &err));

    // timezone：预设大小写不敏感落规范值；自定义 POSIX 串原样接受
    CHECK(m.SetValueFromString("timezone", "pst8pdt", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "timezone")].c_str(), "PST8PDT");
    CHECK(m.SetValueFromString("timezone", "GMT0BST,M3.5.0,M10.5.0", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "timezone")].c_str(),
                 "GMT0BST,M3.5.0,M10.5.0");

    // 动作/信息/未知 key 拒绝
    CHECK(!m.SetValueFromString("wifi", "reconfig", &err));
    CHECK(!m.SetValueFromString("sysinfo", "x", &err));
    CHECK(!m.SetValueFromString("nope", "1", &err));
    CHECK(err.find("volume") != std::string::npos);  // 报错带可用 key 清单

    // GetValueAsString：活值/存储值；动作/信息/未知返回空
    CHECK_EQ_int(audio.volume, 0);  // 上面 "-3" 截断后的活值
    CHECK_EQ_str(m.GetValueAsString("volume").c_str(), "0");
    CHECK_EQ_str(m.GetValueAsString("contrast").c_str(), "21");
    CHECK_EQ_str(m.GetValueAsString("menu_layout").c_str(), "grid");
    CHECK_EQ_str(m.GetValueAsString("timezone").c_str(), "GMT0BST,M3.5.0,M10.5.0");
    CHECK_EQ_str(m.GetValueAsString("hour_format").c_str(), "12");
    CHECK(m.GetValueAsString("wifi").empty());
    CHECK(m.GetValueAsString("sysinfo").empty());
    CHECK(m.GetValueAsString("nope").empty());

    // 无 store/audio：安全降级（不崩溃；持久化失败报 false）
    SettingsModel bare(nullptr, nullptr);
    CHECK(!bare.SetValueFromString("contrast", "15", &err));
    CHECK(!bare.SetValueFromString("volume", "15", &err));
    CHECK_EQ_str(bare.GetValueAsString("contrast").c_str(), "17");  // 契约缺省
    CHECK_EQ_str(bare.GetValueAsString("menu_layout").c_str(), "slide");
    CHECK_EQ_str(bare.GetValueAsString("timezone").c_str(), "CST-8");
    CHECK_EQ_str(bare.GetValueAsString("hour_format").c_str(), "24");
}

// ---- 工单 51（审计 P2）：POSIX TZ 语法白名单 + 整数解析防溢出 ----
void TestSettingsTzWhitelist() {
    using rlcd_ui::SettingsModel;

    // 全部时区预设必过白名单（预设值 = 规范源，回归护栏）
    CHECK(SettingsModel::IsValidPosixTz("CST-8"));
    CHECK(SettingsModel::IsValidPosixTz("JST-9"));
    CHECK(SettingsModel::IsValidPosixTz("KST-9"));
    CHECK(SettingsModel::IsValidPosixTz("PST8PDT"));
    CHECK(SettingsModel::IsValidPosixTz("MST7MDT"));
    CHECK(SettingsModel::IsValidPosixTz("CST6CDT"));
    CHECK(SettingsModel::IsValidPosixTz("EST5EDT"));
    CHECK(SettingsModel::IsValidPosixTz("UTC0"));

    // 合法自定义形态：DST 规则（M/J/n）、带分钟 offset、引号名、裸名、/time
    CHECK(SettingsModel::IsValidPosixTz("GMT0BST,M3.5.0,M10.5.0"));
    CHECK(SettingsModel::IsValidPosixTz("EST5EDT,M3.2.0/2:00,M11.1.0/2:00"));
    CHECK(SettingsModel::IsValidPosixTz("CST-8CDT"));
    CHECK(SettingsModel::IsValidPosixTz("NST3:30NDT,M3.2.0/0:01,M11.1.0/0:01"));
    CHECK(SettingsModel::IsValidPosixTz("<+08>-8"));
    CHECK(SettingsModel::IsValidPosixTz("UTC"));
    CHECK(SettingsModel::IsValidPosixTz("JST-9JDT,J60,J300"));

    // 非法：空 / 超长 / 注入形 / 组件缺失 / 数字越界 / 余字符
    CHECK(!SettingsModel::IsValidPosixTz(""));
    CHECK(!SettingsModel::IsValidPosixTz(std::string(41, 'A')));  // >40 持久化契约
    CHECK(!SettingsModel::IsValidPosixTz("CST-8; rm -rf /"));     // 注入形
    CHECK(!SettingsModel::IsValidPosixTz("$(reboot)"));
    CHECK(!SettingsModel::IsValidPosixTz("CS8"));                  // 名 <3 字母
    CHECK(!SettingsModel::IsValidPosixTz("CST-25"));               // hh >24
    CHECK(!SettingsModel::IsValidPosixTz("CST-8:70"));             // mm >59
    CHECK(!SettingsModel::IsValidPosixTz("CST-8,"));               // 规则缺失
    CHECK(!SettingsModel::IsValidPosixTz("CST-8CDT,M3.5.0"));      // 单规则不成对
    CHECK(!SettingsModel::IsValidPosixTz("CST-8CDT,M3.5.0,M10.5.0x"));  // 余字符
    CHECK(!SettingsModel::IsValidPosixTz("CST-8CDT,M13.5.0,M10.5.0"));  // 月 >12
    CHECK(!SettingsModel::IsValidPosixTz("CST-8CDT,M3.6.0,M10.5.0"));   // 周 >5
    CHECK(!SettingsModel::IsValidPosixTz("CST-8CDT,M3.5.7,M10.5.0"));   // 日 >6
    CHECK(!SettingsModel::IsValidPosixTz("CST-8CDT,J0,M10.5.0"));       // J0 非法（1-365）
    CHECK(!SettingsModel::IsValidPosixTz("CST-8CDT,J366,M10.5.0"));     // J>365
    CHECK(!SettingsModel::IsValidPosixTz("123"));                       // 纯数字无名
    CHECK(!SettingsModel::IsValidPosixTz("<>,0"));                      // 空引号名

    // 经 SetValueFromString 全链路：白名单拒绝 → false + 错误文案；通过 → 原样落盘
    FakeSettings store;
    FakeAudioForSettings audio;
    SettingsModel m(&store, &audio);
    std::string err;
    CHECK(m.SetValueFromString("timezone", "GMT0BST,M3.5.0,M10.5.0", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "timezone")].c_str(),
                 "GMT0BST,M3.5.0,M10.5.0");
    CHECK(!m.SetValueFromString("timezone", "CST-8; rm", &err));
    CHECK(err.find("POSIX") != std::string::npos);  // 文案如实报告语法校验
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "timezone")].c_str(),
                 "GMT0BST,M3.5.0,M10.5.0");         // 拒绝不落盘（保留旧值）

    // 整数解析防溢出（审计 P2：atoi UB → strtol+范围）：超 int 输入确定性处理
    CHECK(m.SetValueFromString("volume", "99999999999", &err));
    CHECK_EQ_int(audio.volume, 100);   // 饱和/截断路径均落 max（确定性，无 UB）
    CHECK(m.SetValueFromString("volume", "75", &err));
    CHECK_EQ_int(audio.volume, 75);
    CHECK(!m.SetValueFromString("volume", "12abc", &err));
    CHECK(!m.SetValueFromString("volume", "--5", &err));
    CHECK(!m.SetValueFromString("volume", "-", &err));
}

// ==================== 11. Web 配置模型（工单 08 纯逻辑） ====================

using rlcd_ui::WebConfigModel;

// URL 组装：设备局域网 IP → 手机可直达的访问地址（屏显 + 二维码同一数据源）
void TestWebConfigModelUrl() {
    CHECK_EQ_str(WebConfigModel::BuildUrl("10.0.0.23").c_str(), "http://10.0.0.23/");
    CHECK_EQ_str(WebConfigModel::BuildUrl("192.168.1.100").c_str(),
                 "http://192.168.1.100/");
    // 未连 WiFi（空/空白 IP）：返回空串 → 页面显示"URL 不可用"而非坏链接
    CHECK(WebConfigModel::BuildUrl("").empty());
    CHECK(WebConfigModel::BuildUrl("   ").empty());
    // 两端空白容忍（WifiManager 返回值防御）
    CHECK_EQ_str(WebConfigModel::BuildUrl(" 10.0.0.5 ").c_str(), "http://10.0.0.5/");
    // 非 80 端口进 URL（端口被 LAN 设备占用/拦截时的回退路径）
    CHECK_EQ_str(WebConfigModel::BuildUrl("10.0.0.23", 8080).c_str(),
                 "http://10.0.0.23:8080/");
    CHECK(WebConfigModel::BuildUrl("", 8080).empty());
}

// 空闲超时状态机：开启→运行；请求刷新活动时间；10 分钟无请求 Tick 自动关闭
// （恰好触发一次）；uint32 回绕安全（esp_timer 毫秒 ~49.7 天回绕）。
void TestWebConfigModelIdleTimeout() {
    WebConfigModel m;
    CHECK(!m.IsRunning());
    CHECK(m.Open(1000));
    CHECK(m.IsRunning());
    CHECK(m.Open(1500));  // 幂等：重复开启保持运行并刷新活动时间
    CHECK(m.IsRunning());
    CHECK_EQ_int(m.request_count(), 0);

    // 超时前一瞬不触发
    CHECK(!m.Tick(1500 + WebConfigModel::kIdleTimeoutMs - 1));
    CHECK(m.IsRunning());

    // 请求刷新活动时间：原超时点不再触发
    m.NotifyRequest(1500 + WebConfigModel::kIdleTimeoutMs - 1);
    CHECK_EQ_int(m.request_count(), 1);
    CHECK(!m.Tick(1500 + 2 * WebConfigModel::kIdleTimeoutMs - 2));
    CHECK(m.IsRunning());

    // 到达新超时点：自动关闭，且只报告一次
    CHECK(m.Tick(1500 + 2 * WebConfigModel::kIdleTimeoutMs - 1));
    CHECK(!m.IsRunning());
    CHECK(!m.Tick(1500 + 3 * WebConfigModel::kIdleTimeoutMs));  // 已关闭不再触发

    // 未运行时 Tick/NotifyRequest 安全无副作用
    CHECK(!m.Tick(999999));
    m.NotifyRequest(999999);
    CHECK(!m.IsRunning());

    // 手动关闭：运行中 Close → 停止；重复 Close 安全
    CHECK(m.Open(0));
    m.Close();
    CHECK(!m.IsRunning());
    m.Close();
    CHECK(!m.IsRunning());

    // 剩余时间：运行中 = 超时 - 空闲时长；关闭/超时 = 0；请求后重置
    CHECK(m.Open(0));
    CHECK_EQ_int(m.IdleRemainingMs(0), WebConfigModel::kIdleTimeoutMs);
    CHECK_EQ_int(m.IdleRemainingMs(60000), WebConfigModel::kIdleTimeoutMs - 60000);
    m.NotifyRequest(60000);
    CHECK_EQ_int(m.IdleRemainingMs(60000), WebConfigModel::kIdleTimeoutMs);
    CHECK_EQ_int(m.IdleRemainingMs(WebConfigModel::kIdleTimeoutMs + 60000), 0);
    m.Close();
    CHECK_EQ_int(m.IdleRemainingMs(0), 0);

    // 回绕安全：last_request 接近 uint32 上界，now 回绕后仍正确判定
    const uint32_t near_max = 0xFFFFFFF0u;
    CHECK(m.Open(near_max));
    m.NotifyRequest(near_max);
    CHECK(!m.Tick(near_max + 60000u));  // 回绕后 60s：未超时
    CHECK(m.IsRunning());
    CHECK(m.Tick(near_max + WebConfigModel::kIdleTimeoutMs));  // 回绕后 10min：超时
    CHECK(!m.IsRunning());
}

// 配置项→命令分发的映射表：Web REST key 分类到五条分发路径。
// settings 类必须与 SettingsModel 值类 key 完全同源（同一 SetValueFromString
// 校验，spec 用户故事 43）；text 类是工单 11/12 消费的 NVS key 契约。
void TestWebConfigModelKeyMapping() {
    using Kind = WebConfigModel::KeyKind;

    // 值类设置 → kSettings（与 MCP/串口 settings set 同一分发函数）
    CHECK(WebConfigModel::ClassifyKey("volume") == Kind::kSettings);
    CHECK(WebConfigModel::ClassifyKey("contrast") == Kind::kSettings);
    CHECK(WebConfigModel::ClassifyKey("menu_layout") == Kind::kSettings);
    CHECK(WebConfigModel::ClassifyKey("timezone") == Kind::kSettings);
    CHECK(WebConfigModel::ClassifyKey("hour_format") == Kind::kSettings);

    // 文本类配置 → kText（key 契约：weather.api_key/api_host/city + clock.city1..3）
    CHECK(WebConfigModel::ClassifyKey("weather.api_key") == Kind::kText);
    CHECK(WebConfigModel::ClassifyKey("weather.api_host") == Kind::kText);
    CHECK(WebConfigModel::ClassifyKey("weather.city") == Kind::kText);
    CHECK(WebConfigModel::ClassifyKey("clock.city1") == Kind::kText);
    CHECK(WebConfigModel::ClassifyKey("clock.city2") == Kind::kText);
    CHECK(WebConfigModel::ClassifyKey("clock.city3") == Kind::kText);

    // WiFi 凭据 / 日程 / 重启 / 未知
    CHECK(WebConfigModel::ClassifyKey("wifi.ssid") == Kind::kWifi);
    CHECK(WebConfigModel::ClassifyKey("wifi.password") == Kind::kWifi);
    CHECK(WebConfigModel::ClassifyKey("calendar.list") == Kind::kCalendar);
    CHECK(WebConfigModel::ClassifyKey("calendar.add") == Kind::kCalendar);
    CHECK(WebConfigModel::ClassifyKey("calendar.remove") == Kind::kCalendar);
    CHECK(WebConfigModel::ClassifyKey("calendar.clear") == Kind::kCalendar);
    CHECK(WebConfigModel::ClassifyKey("system.reboot") == Kind::kReboot);
    // settings 的动作/信息类 key 不走 Web 分发（WiFi 凭据走 wifi.*，textcfg 是屏上入口）
    CHECK(WebConfigModel::ClassifyKey("wifi") == Kind::kUnknown);
    CHECK(WebConfigModel::ClassifyKey("sdcard") == Kind::kUnknown);
    CHECK(WebConfigModel::ClassifyKey("textcfg") == Kind::kUnknown);
    CHECK(WebConfigModel::ClassifyKey("sysinfo") == Kind::kUnknown);
    CHECK(WebConfigModel::ClassifyKey("nope") == Kind::kUnknown);
    CHECK(WebConfigModel::ClassifyKey("") == Kind::kUnknown);
    CHECK(WebConfigModel::ClassifyKey(nullptr) == Kind::kUnknown);

    // 文本 key 契约表：ns/key 是工单 11/12 的消费接口（ui/README §2.12 记录），
    // 不可漂移——工单 11 已按 ns="ui" + 点分 key 落地世界时钟消费。
    const auto* k = WebConfigModel::FindTextKey("weather.api_key");
    CHECK(k != nullptr);
    CHECK_EQ_str(k->ns, "ui");
    CHECK_EQ_str(k->nvs_key, "weather.api_key");
    k = WebConfigModel::FindTextKey("weather.api_host");
    CHECK_EQ_str(k->ns, "ui");
    // 工单 12 修正：NVS key 上限 15 字符，物理落盘 key 为 "weather.apihost"
    //（Web/REST key 保持 "weather.api_host" 不变，见 webcfg_model.cc 表注释）
    CHECK_EQ_str(k->nvs_key, "weather.apihost");
    k = WebConfigModel::FindTextKey("weather.city");
    CHECK_EQ_str(k->ns, "ui");
    CHECK_EQ_str(k->nvs_key, "weather.city");
    k = WebConfigModel::FindTextKey("clock.city1");
    CHECK_EQ_str(k->ns, "ui");
    CHECK_EQ_str(k->nvs_key, "clock.city1");
    k = WebConfigModel::FindTextKey("clock.city2");
    CHECK_EQ_str(k->ns, "ui");
    CHECK_EQ_str(k->nvs_key, "clock.city2");
    k = WebConfigModel::FindTextKey("clock.city3");
    CHECK_EQ_str(k->ns, "ui");
    CHECK_EQ_str(k->nvs_key, "clock.city3");
    CHECK(WebConfigModel::FindTextKey("volume") == nullptr);
    CHECK(WebConfigModel::FindTextKey("nope") == nullptr);
    // NVS 物理 key 长度回归护栏（>15 真机 nvs_set_str 报 KEY_TOO_LONG →
    // Settings::SetString 的 ESP_ERROR_CHECK 会 abort，工单 12 发现并修正）
    for (const char* wk : {"weather.api_key", "weather.api_host", "weather.city",
                           "clock.city1", "clock.city2", "clock.city3"}) {
        const auto* tk = WebConfigModel::FindTextKey(wk);
        CHECK(tk != nullptr);
        CHECK(std::strlen(tk->nvs_key) <= 15);
        CHECK(std::strlen(tk->ns) <= 15);
    }

    // KeysList 含全部文本 key（Web 页/报错提示的事实来源）
    const std::string text_keys = WebConfigModel::TextKeysList();
    for (const char* tk : {"weather.api_key", "weather.api_host", "weather.city",
                           "clock.city1", "clock.city2", "clock.city3"}) {
        CHECK(text_keys.find(tk) != std::string::npos);
    }

    // 持久化：写正确 ns/key、读回；两端空白清理（Key 带尾部换行会打挂和风 API）
    FakeSettings store;
    std::string err;
    CHECK(WebConfigModel::SetTextValue(&store, "weather.api_key", "abc123", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "weather.api_key")].c_str(), "abc123");
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "weather.api_key").c_str(), "abc123");
    // weather.api_host：工单 60 起受官方域白名单闸（非官方域拒写，见
    // TestWeatherHostWhitelist 全矩阵）；官方域落盘**归一化形**（剥 scheme/路径 + 小写）
    CHECK(WebConfigModel::SetTextValue(&store, "weather.api_host",
                                       " https://Abc123.XY.QWeatherAPI.com/ ", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "weather.apihost")].c_str(),
                 "abc123.xy.qweatherapi.com");
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "weather.api_host").c_str(),
                 "abc123.xy.qweatherapi.com");
    CHECK(WebConfigModel::SetTextValue(&store, "clock.city1", "柏林", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "clock.city1")].c_str(), "柏林");
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "clock.city1").c_str(), "柏林");

    // 超长拒绝（NVS blob 预算 + 防呆）；错误信息带 key 名
    const std::string too_long(512, 'x');
    CHECK(!WebConfigModel::SetTextValue(&store, "weather.city", too_long, &err));
    CHECK(err.find("weather.city") != std::string::npos);

    // 空值允许（= 清除该项配置）
    CHECK(WebConfigModel::SetTextValue(&store, "weather.city", "", &err));
    CHECK(WebConfigModel::GetTextValue(&store, "weather.city").empty());

    // 未知 key / null store：拒绝且不崩溃
    CHECK(!WebConfigModel::SetTextValue(&store, "nope", "x", &err));
    CHECK(!WebConfigModel::SetTextValue(nullptr, "weather.city", "x", &err));
    CHECK(WebConfigModel::GetTextValue(nullptr, "weather.city").empty());
    CHECK(WebConfigModel::GetTextValue(&store, "nope").empty());
}

// ==================== 11b. Web 配置加固（工单 60：掩码 / token / QR 几何 / host 白名单） ====================
//
// 威胁基线见 ADR-0001（不受信 LAN 对端在内）；处置口径与 CSRF 栈跳过理由见
// ADR-0002。断言矩阵（有/无 token × 读敏感/读普通/改 × 窗口内/窗口外）在
// TestWebConfigSessionToken 内以纯逻辑全覆盖；HTTP 层 403 形态由设备端
// `webcfg selftest`（ui/host/control/webcfg_commands.cc，工单 32 契约扩展）与
// audit_contract.py D 段（闸门覆盖机械守门）承接。

// 白名单断言辅助：矩阵用例失败时需能定位到具体 host（CHECK 宏只报行号）
void CheckHostAllowed(const char* host, bool want) {
    ++g_checks;
    const bool got = rlcd_ui::IsOfficialWeatherHost(host);
    if (got != want) {
        ++g_failures;
        std::printf("FAIL host 白名单: \"%s\" 期望%s，实际%s\n", host,
                    want ? "放行" : "拒绝", got ? "放行" : "拒绝");
    }
}

// S-05：秘密类 key 只出掩码形（GET 响应零原值）+ 掩码形写回保护
void TestWebConfigSecretMasking() {
    // 秘密类判定 = 表驱动（TextKey::secret）：当前仅 weather.api_key
    CHECK(WebConfigModel::IsSecretTextKey("weather.api_key"));
    CHECK(!WebConfigModel::IsSecretTextKey("weather.api_host"));  // 半敏感：白名单 + 持证可见
    CHECK(!WebConfigModel::IsSecretTextKey("weather.city"));
    CHECK(!WebConfigModel::IsSecretTextKey("clock.city1"));
    CHECK(!WebConfigModel::IsSecretTextKey("volume"));
    CHECK(!WebConfigModel::IsSecretTextKey("nope"));
    CHECK(!WebConfigModel::IsSecretTextKey(nullptr));
    CHECK(!WebConfigModel::IsSecretTextKey(""));
    CHECK_EQ_int(WebConfigModel::kSecretVisiblePrefix, 4);

    // 掩码形 = 前 4 字节 + "***"
    CHECK_EQ_str(WebConfigModel::MaskSecret("abcd1234efgh").c_str(), "abcd***");
    CHECK_EQ_str(WebConfigModel::MaskSecret("abcde").c_str(), "abcd***");
    // 短值全掩（前缀即全部内容，不留）
    CHECK_EQ_str(WebConfigModel::MaskSecret("abcd").c_str(), "***");
    CHECK_EQ_str(WebConfigModel::MaskSecret("ab").c_str(), "***");
    // 未配置 → 空串（configured=false 由端点另给，不以 "***" 冒充已配置）
    CHECK(WebConfigModel::MaskSecret("").empty());
    // 掩码形不泄露长度：同前缀不同长度 → 同掩码
    CHECK_EQ_str(WebConfigModel::MaskSecret("abcd1234").c_str(),
                 WebConfigModel::MaskSecret("abcd1234567890").c_str());

    // 掩码形识别（写回保护判据）
    CHECK(WebConfigModel::LooksMasked("abcd***"));
    CHECK(WebConfigModel::LooksMasked("***"));
    CHECK(!WebConfigModel::LooksMasked("abcd1234"));
    CHECK(!WebConfigModel::LooksMasked("ab**"));  // 尾部不是 "***"
    CHECK(!WebConfigModel::LooksMasked(""));

    // 写回保护：把 GET 读到的掩码存回去 → 拒绝，原值零改动
    FakeSettings store;
    std::string err;
    CHECK(WebConfigModel::SetTextValue(&store, "weather.api_key", "realkey123456", &err));
    CHECK(!WebConfigModel::SetTextValue(&store, "weather.api_key", "real***", &err));
    CHECK(err.find("掩码") != std::string::npos);
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "weather.api_key").c_str(),
                 "realkey123456");
    // 显式清除仍走空值路径（08 语义不变：空 = 清除该项）
    CHECK(WebConfigModel::SetTextValue(&store, "weather.api_key", "", &err));
    CHECK(WebConfigModel::GetTextValue(&store, "weather.api_key").empty());
    // 非秘密 key 不受掩码保护干扰（含 * 的值按原样存）
    CHECK(WebConfigModel::SetTextValue(&store, "weather.city", "苏州***", &err));
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "weather.city").c_str(), "苏州***");
}

// S-07：会话 token 形态 + 生命周期（= 服务窗口）+ 授权矩阵
void TestWebConfigSessionToken() {
    // 形态：恰 12 位小写 hex（长度选择理由见 webcfg_model.h：把扫码 URL 锁在 QR v3）
    CHECK_EQ_int(WebConfigModel::kTokenHexChars, 12);
    CHECK(WebConfigModel::IsTokenWellFormed("0a1b2c3d4e5f"));
    CHECK(WebConfigModel::IsTokenWellFormed("000000000000"));
    CHECK(!WebConfigModel::IsTokenWellFormed("0A1B2C3D4E5F"));   // 大写
    CHECK(!WebConfigModel::IsTokenWellFormed("0a1b2c3d4e5"));    // 11 位
    CHECK(!WebConfigModel::IsTokenWellFormed("0a1b2c3d4e5f0"));  // 13 位
    CHECK(!WebConfigModel::IsTokenWellFormed("0a1b2c3d4e5g"));   // 非 hex
    CHECK(!WebConfigModel::IsTokenWellFormed(""));

    // 扫码 URL 组装：裸地址 + "?t="；token 空/非法 → 退化裸地址；无地址 → 空
    CHECK_EQ_str(WebConfigModel::BuildScanUrl("http://10.0.0.23/", "0a1b2c3d4e5f").c_str(),
                 "http://10.0.0.23/?t=0a1b2c3d4e5f");
    CHECK_EQ_str(WebConfigModel::BuildScanUrl("http://10.0.0.23:8080/", "0a1b2c3d4e5f").c_str(),
                 "http://10.0.0.23:8080/?t=0a1b2c3d4e5f");
    CHECK_EQ_str(WebConfigModel::BuildScanUrl("http://10.0.0.23/", "").c_str(),
                 "http://10.0.0.23/");
    CHECK_EQ_str(WebConfigModel::BuildScanUrl("http://10.0.0.23/", "BADTOKEN").c_str(),
                 "http://10.0.0.23/");
    CHECK(WebConfigModel::BuildScanUrl("", "0a1b2c3d4e5f").empty());
    // 已带 query 的裸地址（防御路径）：用 & 续接
    CHECK_EQ_str(WebConfigModel::BuildScanUrl("http://10.0.0.23/?x=1", "0a1b2c3d4e5f").c_str(),
                 "http://10.0.0.23/?x=1&t=0a1b2c3d4e5f");

    // 定长常量时间比较
    CHECK(WebConfigModel::TokensEqual("0a1b2c3d4e5f", "0a1b2c3d4e5f"));
    CHECK(!WebConfigModel::TokensEqual("0a1b2c3d4e5f", "0a1b2c3d4e50"));
    CHECK(!WebConfigModel::TokensEqual("0a1b2c3d4e5f", "0a1b2c3d4e5"));
    CHECK(!WebConfigModel::TokensEqual("", ""));  // 空 token 永不互相放行

    // ---- 授权矩阵：有/无 token × 窗口内/窗口外 ----
    WebConfigModel m;
    const std::string tok = "0a1b2c3d4e5f";
    CHECK(!m.Authorize(tok));  // 窗口外（未开启）：持证也拒
    CHECK(m.Open(1000, tok));
    CHECK_EQ_str(m.session_token().c_str(), tok.c_str());
    CHECK(m.Authorize(tok));                    // 窗口内 + 正确 token → 放行
    CHECK(!m.Authorize(""));                    // 窗口内 + 无 token → 拒（LAN 对端）
    CHECK(!m.Authorize("ffffffffffff"));        // 窗口内 + 错 token → 拒
    CHECK(!m.Authorize("0a1b2c3d4e5"));         // 截短
    CHECK(!m.Authorize("0A1B2C3D4E5F"));        // 大小写不符
    m.NotifyRequest(2000);
    CHECK(m.Authorize(tok));                    // 请求刷新空闲计时不影响持证
    m.Close();                                  // 手动关窗（webcfg off / 页面动作）
    CHECK(!m.Authorize(tok));                   // 窗口外：原 token 立即失效
    CHECK(m.session_token().empty());           // token 不跨窗口存活
    CHECK(m.Open(3000, tok));                   // 重开（同值 token 也必须重新开窗）
    CHECK(m.Authorize(tok));
    // 空闲超时 = 窗口结束 → token 同步失效（10 分钟无请求自动关闭语义不变）
    CHECK(!m.Tick(3000 + WebConfigModel::kIdleTimeoutMs - 1));
    CHECK(m.Authorize(tok));                    // 超时前一瞬仍持证
    CHECK(m.Tick(3000 + WebConfigModel::kIdleTimeoutMs));
    CHECK(!m.Authorize(tok));
    CHECK(m.session_token().empty());
    // 降级窗口：无 token 重载 → 服务在跑但 API 全拒（安全默认，不因缺入参放开闸门）
    CHECK(m.Open(4000));
    CHECK(m.IsRunning());
    CHECK(m.session_token().empty());
    CHECK(!m.Authorize(""));
    CHECK(!m.Authorize(tok));
    // 形态非法的 token 入参 → 记空 token（全拒）而非放行
    CHECK(m.Open(5000, "NOT-HEX"));
    CHECK(m.IsRunning());
    CHECK(m.session_token().empty());
    CHECK(!m.Authorize("NOT-HEX"));
    // 开窗重置请求计数（token 与计数同属窗口态）
    CHECK(m.Open(6000, tok));
    m.NotifyRequest(6100);
    CHECK_EQ_int(m.request_count(), 1);
    CHECK(m.Open(6200, "111111111111"));  // 换 token 重开
    CHECK_EQ_int(m.request_count(), 0);
    CHECK(!m.Authorize(tok));             // 旧 token 作废
    CHECK(m.Authorize("111111111111"));
}

// QR 几何形态断言：token 使 URL 变长 → 版本/模块/静区在整条长度包络内恒定达标
//（真机 token 每次不同 → QR 字节不可复现，故基线语义 = 形态而非字节）
void TestWebConfigQrGeometry() {
    // 已知点①：裸地址（工单 31 基线几何）→ v2 / 25 模块 / 5px / 静区恰 4 模块
    auto g = WebConfigModel::QrGeometryFor(std::strlen("http://10.0.0.23/"));
    CHECK_EQ_int(g.version, 2);
    CHECK_EQ_int(g.grid, 25);
    CHECK_EQ_int(g.module_px, 5);
    CHECK_EQ_int(g.margin_px, 0);
    CHECK_EQ_int(g.quiet_modules, 4);  // 环 20px / 5px = ISO 18004 下限
    CHECK_EQ_int(g.ecc_boost, 2);      // 17B：v2 boostEcl 停在 Q（H=14 装不下）

    // 已知点②：扫码地址（裸 + "?t=" + 12 hex = 32B）→ v3 / 29 模块 / 4px /
    // 画布居中余量 4px → 静区 (20+4)/4 = 6 模块（比裸地址更宽裕）
    const std::string scan =
        WebConfigModel::BuildScanUrl("http://10.0.0.23/", "0a1b2c3d4e5f");
    CHECK_EQ_int(scan.size(), 32);
    g = WebConfigModel::QrGeometryFor(scan.size());
    CHECK_EQ_int(g.version, 3);
    CHECK_EQ_int(g.grid, 29);
    CHECK_EQ_int(g.module_px, 4);
    CHECK_EQ_int(g.margin_px, 4);  // (125 - 29*4)/2
    CHECK_EQ_int(g.quiet_modules, 6);

    // **整条包络**：任意合法 IPv4（7..15 字符）× 12 hex token → 恒 v≤3、
    // 模块 ≥4px、静区 ≥4 模块、URL ≤42B（v3 ECC M 容量）
    for (const char* ip : {"10.0.0.1", "192.168.1.1", "172.16.0.12", "192.168.100.100",
                           "255.255.255.255"}) {
        const std::string url = WebConfigModel::BuildScanUrl(WebConfigModel::BuildUrl(ip),
                                                             "0a1b2c3d4e5f");
        const auto geo = WebConfigModel::QrGeometryFor(url.size());
        CHECK(url.size() <= 42);
        CHECK(geo.version >= 2 && geo.version <= 3);
        CHECK(geo.module_px >= 4);
        CHECK(geo.quiet_modules >= 4);
        CHECK(geo.grid == geo.version * 4 + 17);
    }

    // 设计护栏：token 再长就跌破 4px 模块线——16 hex 恰顶到 v3 容量边界（42B，
    // 零余量），20 hex → v4 / 33 模块 / 3px（反射屏可扫性余量变薄）。
    // 这正是 kTokenHexChars = 12 的取值依据（48 bit 熵对 10 分钟窗口足够）。
    const std::string worst16 = "http://255.255.255.255/?t=0a1b2c3d4e5f6789";
    CHECK_EQ_int(worst16.size(), 42);
    CHECK_EQ_int(WebConfigModel::QrGeometryFor(worst16.size()).version, 3);
    const std::string worst20 = "http://255.255.255.255/?t=0a1b2c3d4e5f6789abcd";
    CHECK_EQ_int(worst20.size(), 46);
    CHECK_EQ_int(WebConfigModel::QrGeometryFor(worst20.size()).version, 4);
    CHECK_EQ_int(WebConfigModel::QrGeometryFor(worst20.size()).module_px, 3);

    // 超容量表（v6=106B）→ version 0（不该发生；发生即 URL 设计跑偏）
    CHECK_EQ_int(WebConfigModel::QrGeometryFor(4096).version, 0);
    CHECK_EQ_int(WebConfigModel::QrGeometryFor(4096).module_px, 0);
    // 自定义画布/环宽入参（页面几何常量若变更，断言随之可算）
    CHECK_EQ_int(WebConfigModel::QrGeometryFor(32, 116, 24).module_px, 4);
    CHECK_EQ_int(WebConfigModel::QrGeometryFor(32, 116, 24).margin_px, 0);
    CHECK_EQ_int(WebConfigModel::QrGeometryFor(32, 116, 24).quiet_modules, 6);
}

// S-06：和风 host 官方域白名单（配置面写入闸 = 第一道；客户端执行闸在
// qweather_client.cc LoadConfig，设备侧不可宿主直测，靠本纯函数同源保证判据一致）
void TestWeatherHostWhitelist() {
    // ---- 归一化：剥 scheme/路径/查询/锚点 + ASCII 小写 + 去空白/尾点 ----
    CHECK_EQ_str(rlcd_ui::NormalizeWeatherHost("  https://Abc.XY.QWeatherAPI.com  ").c_str(),
                 "abc.xy.qweatherapi.com");
    CHECK_EQ_str(rlcd_ui::NormalizeWeatherHost("http://devapi.qweather.com").c_str(),
                 "devapi.qweather.com");
    CHECK_EQ_str(rlcd_ui::NormalizeWeatherHost("//geoapi.qweather.com").c_str(),
                 "geoapi.qweather.com");
    CHECK_EQ_str(rlcd_ui::NormalizeWeatherHost("abc.qweatherapi.com.").c_str(),
                 "abc.qweatherapi.com");
    // 路径/查询/锚点截断（用户从浏览器地址栏整串粘贴的常见形态）
    CHECK_EQ_str(rlcd_ui::NormalizeWeatherHost("abc.qweatherapi.com/weather/v1?x=1#f").c_str(),
                 "abc.qweatherapi.com");
    CHECK_EQ_str(rlcd_ui::NormalizeWeatherHost("\tabc.qweatherapi.com\n").c_str(),
                 "abc.qweatherapi.com");
    CHECK(rlcd_ui::NormalizeWeatherHost("   ").empty());
    // 端口/userinfo **不**静默剥离（留给校验拒绝：静默改写会掩盖用户输错）
    CHECK_EQ_str(rlcd_ui::NormalizeWeatherHost("abc.qweatherapi.com:8443").c_str(),
                 "abc.qweatherapi.com:8443");
    CHECK_EQ_str(rlcd_ui::NormalizeWeatherHost("user@abc.qweatherapi.com").c_str(),
                 "user@abc.qweatherapi.com");

    // ---- 放行：官方两域（专用 API Host 二级标签随机 → 按后缀放行）----
    for (const char* h : {"h2a9cf3mhs.xy.qweatherapi.com",  // 官方文档 API Host 页示例
                          "abcxyz.qweatherapi.com",         // 官方"构建 API 请求"页示例
                          "yourhost.re.qweatherapi.com",    // 配置页 placeholder 形态
                          "qweatherapi.com",                // 裸注册域（点边界=等值）
                          "api.qweather.com", "devapi.qweather.com", "geoapi.qweather.com",
                          "qweather.com",
                          "HTTPS://H2A9CF3MHS.XY.QWEATHERAPI.COM",  // 归一化后放行
                          "a-b.qweatherapi.com",            // 标签内连字符合法
                          "abc.qweatherapi.com/x"}) {       // 带路径（归一化剥掉）
        CheckHostAllowed(h, true);
    }
    // ---- 拒绝：任意自签/第三方域（S-06 密钥外带链的落点）----
    for (const char* h : {"evil.example.com", "selfsigned.local", "attacker.test",
                          "localhost", "10.0.0.5", "127.0.0.1", "192.168.1.1",
                          "[::1]", "::1",
                          "evilqweatherapi.com",        // 后缀黏连（无点边界）
                          "notqweather.com",            // 同上
                          "xyqweatherapi.com",
                          "qweatherapi.com.evil.net",   // 官方域当子域前缀
                          "qweather.com.attacker.org",
                          "abc.qweatherapi.com:8443",   // 端口
                          "user@abc.qweatherapi.com",   // userinfo
                          "a..b.qweatherapi.com",       // 空标签
                          ".abc.qweatherapi.com",       // 前导点
                          "-abc.qweatherapi.com",       // 标签首 '-'
                          "abc-.qweatherapi.com",       // 标签尾 '-'
                          "abc.qweatherapi.cöm",        // 非 ASCII（IDN 未编码）
                          "", "   ", ".", "qweatherapi", "com"}) {
        CheckHostAllowed(h, false);
    }
    // 超长（> kWeatherHostMaxLen=128）拒绝
    CheckHostAllowed((std::string(200, 'a') + ".qweatherapi.com").c_str(), false);
    CHECK_EQ_int(rlcd_ui::kWeatherHostMaxLen, 128);

    // ---- 写入闸（SetTextValue）：拒绝非官方域 + NVS 零改动 + 错误文案带清单 ----
    FakeSettings store;
    std::string err;
    const std::string nvs_key = FakeSettings::Key("ui", "weather.apihost");
    CHECK(WebConfigModel::SetTextValue(&store, "weather.api_host",
                                       "h2a9cf3mhs.xy.qweatherapi.com", &err));
    CHECK_EQ_str(store.strings[nvs_key].c_str(), "h2a9cf3mhs.xy.qweatherapi.com");
    CHECK(!WebConfigModel::SetTextValue(&store, "weather.api_host",
                                       "evil.self-signed.example", &err));
    CHECK(err.find("官方域名") != std::string::npos);
    CHECK(err.find("qweatherapi.com") != std::string::npos);  // 文案给出允许清单
    CHECK_EQ_str(store.strings[nvs_key].c_str(),
                 "h2a9cf3mhs.xy.qweatherapi.com");  // 原值零改动
    CHECK(!WebConfigModel::SetTextValue(&store, "weather.api_host", "10.0.0.9", &err));
    CHECK(!WebConfigModel::SetTextValue(&store, "weather.api_host",
                                       "qweatherapi.com.evil.net", &err));
    // 空值放行 = 清除（设备侧回退编译期出厂默认）
    CHECK(WebConfigModel::SetTextValue(&store, "weather.api_host", "", &err));
    CHECK(WebConfigModel::GetTextValue(&store, "weather.api_host").empty());
    // 归一化落盘：带 scheme/大小写/尾斜杠的粘贴形态存为纯净 host
    CHECK(WebConfigModel::SetTextValue(&store, "weather.api_host",
                                       " https://ABC.qweatherapi.com/ ", &err));
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "weather.api_host").c_str(),
                 "abc.qweatherapi.com");
    // 其它文本 key 不受白名单影响（城市名可以是任意 UTF-8）
    CHECK(WebConfigModel::SetTextValue(&store, "weather.city", "evil.example.com", &err));
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "weather.city").c_str(),
                 "evil.example.com");
    // 提示文案含两域（配置页/REST 报错同源）
    const std::string hint = rlcd_ui::WeatherHostAllowedHint();
    CHECK(hint.find("qweatherapi.com") != std::string::npos);
    CHECK(hint.find("qweather.com") != std::string::npos);
}

// ==================== 月历模型（工单 10）：月网格 ====================
//
// 期望值来源（独立于被测代码）：
// - 星期/行数：民用历法事实（2026-12-01 = 周二，环境当日 2026-12-05 = 周六）；
// - 农历/节气标签：工单 09 引擎（已对照 lunarnewyear.net CC BY 4.0 / HKO /
//   台湾气象局权威数据 74802 checks 全绿），锚点另行核对：
//   2026 春节 = 02-17（CSV）、2027 春节 = 02-06（CSV）、大雪 2026-12-07、
//   冬至 2026-12-22、中秋 2026-09-25（八月十五 → 月名"八月"）。

using rlcd_ui::CalendarDayCell;
using rlcd_ui::CalendarEvent;
using rlcd_ui::CalendarModel;
using rlcd_ui::CalendarNow;

CalendarEvent MakeEvent(int y, int m, int d, int hh, int mi, const char* content) {
    CalendarEvent e;
    e.year = y; e.month = m; e.day = d;
    e.hour = hh; e.minute = mi;
    e.content = content;
    return e;
}

void TestCalendarModelGrid() {
    // ---- 历法事实 ----
    CHECK(CalendarModel::IsLeapYear(2024));
    CHECK(!CalendarModel::IsLeapYear(2026));
    CHECK(!CalendarModel::IsLeapYear(1900));   // 世纪年不闰
    CHECK(CalendarModel::IsLeapYear(2000));    // 400 年再闰
    CHECK_EQ_int(CalendarModel::DaysInMonth(2026, 12), 31);
    CHECK_EQ_int(CalendarModel::DaysInMonth(2026, 11), 30);
    CHECK_EQ_int(CalendarModel::DaysInMonth(2024, 2), 29);
    CHECK_EQ_int(CalendarModel::DaysInMonth(1900, 2), 28);
    CHECK_EQ_int(CalendarModel::DaysInMonth(2026, 0), 0);   // 非法月份
    CHECK_EQ_int(CalendarModel::DaysInMonth(2026, 13), 0);

    // ---- 周一起始的首日空位数（民用历法事实） ----
    CHECK_EQ_int(CalendarModel::LeadingBlanks(2026, 12), 1);  // 12-01 周二 → 周一列后 1 格
    CHECK_EQ_int(CalendarModel::LeadingBlanks(2026, 11), 6);  // 11-01 周日 → 6 格
    CHECK_EQ_int(CalendarModel::LeadingBlanks(2027, 2), 0);   // 02-01 周一 → 0 格
    // 行数 = ceil((空位+天数)/7)：2026-12 → 5 行；2026-08（08-01 周六）→ 6 行；2027-02 → 4 行
    CHECK_EQ_int(CalendarModel::RowCount(2026, 12), 5);
    CHECK_EQ_int(CalendarModel::RowCount(2026, 8), 6);
    CHECK_EQ_int(CalendarModel::RowCount(2027, 2), 4);

    // ---- BuildMonth：2026-12，今天 12-05，日程 12-05/12-07(全天)/12-31 + 界外两条 ----
    std::vector<CalendarEvent> events = {
        MakeEvent(2026, 12, 5, 9, 0, "晨会"),
        MakeEvent(2026, 12, 7, -1, -1, "全天样例"),
        MakeEvent(2026, 12, 31, 23, 59, "跨年"),
        MakeEvent(2026, 11, 30, 8, 0, "上月界外"),
        MakeEvent(2027, 1, 2, 8, 0, "下月界外"),
    };
    CalendarNow today{2026, 12, 5, 8, 30};
    CalendarDayCell cells[CalendarModel::kMaxCells];
    CalendarModel::BuildMonth(2026, 12, today, events, cells);

    // 首格（周一列）= 空位；第 2 格起为 12-01..12-31
    CHECK(!cells[0].in_month);
    CHECK_EQ_int(cells[0].day, 0);
    CHECK(cells[0].label[0] == '\0');
    CHECK(cells[1].in_month);
    CHECK_EQ_int(cells[1].day, 1);
    CHECK_EQ_int(cells[31].day, 31);
    // 5 行 = 35 格；12-31 在第 31 格（1 空位 + 第 31 天），其后为空位
    CHECK(cells[31].in_month);
    CHECK(!cells[32].in_month);
    CHECK(!cells[41].in_month);

    // 今天标记唯一：12-05 = 格 5
    CHECK(cells[5].is_today);
    CHECK_EQ_int(cells[5].day, 5);
    CHECK(!cells[4].is_today);
    CHECK(!cells[6].is_today);

    // 日程高亮：12-05 / 12-07（全天也算）/ 12-31；界外日期不高亮本月任何格
    CHECK(cells[5].has_event);
    CHECK_EQ_int(cells[7].day, 7);
    CHECK(cells[7].has_event);
    CHECK(cells[31].has_event);
    CHECK(!cells[6].has_event);
    CHECK(!cells[8].has_event);

    // 农历/节气标签（09 引擎验证值）：节气 > 初一/十五月名 > 农历日名
    CHECK_EQ_str(cells[5].label, "廿七");    // 2026-12-05 = 十月廿七
    CHECK_EQ_str(cells[7].label, "大雪");    // 2026-12-07 大雪（节气优先）
    CHECK_EQ_str(cells[9].label, "冬月");    // 2026-12-09 = 十一月初一 → 月名
    CHECK_EQ_str(cells[22].label, "冬至");   // 2026-12-22 冬至
    CHECK_EQ_str(cells[23].label, "冬月");   // 2026-12-23 = 十一月十五 → 月名
    CHECK_EQ_str(cells[1].label, "廿三");    // 2026-12-01 = 十月廿三

    // 跨月锚点：2027-02-06 = 正月初一（春节，CSV 权威）→ 格 5（0 空位 + 6 天）
    CalendarNow feb_today{2027, 2, 6, 12, 0};
    CalendarModel::BuildMonth(2027, 2, feb_today, {}, cells);
    CHECK_EQ_int(CalendarModel::LeadingBlanks(2027, 2), 0);
    CHECK_EQ_str(cells[5].label, "正月");
    CHECK(cells[5].is_today);

    // 2026-02-17 = 春节（正月初一）：格 = 空位(2026-02-01 周日 → 6)+17-1 = 22
    CHECK_EQ_int(CalendarModel::LeadingBlanks(2026, 2), 6);
    CalendarNow feb26{2026, 2, 17, 12, 0};
    CalendarModel::BuildMonth(2026, 2, feb26, {}, cells);
    CHECK_EQ_int(cells[22].day, 17);
    CHECK_EQ_str(cells[22].label, "正月");

    // 非法输入防御：month 越界不崩溃、全部格视为空位
    CalendarModel::BuildMonth(2026, 13, today, events, cells);
    for (int i = 0; i < CalendarModel::kMaxCells; ++i) {
        CHECK(!cells[i].in_month);
    }

    // 超出引擎覆盖范围（1901-2099 之外）：网格仍出公历日，标签留空不崩溃
    CalendarNow y2101{2101, 1, 15, 12, 0};
    CalendarModel::BuildMonth(2101, 1, y2101, {}, cells);
    int found15 = 0;
    for (int i = 0; i < CalendarModel::kMaxCells; ++i) {
        if (cells[i].in_month && cells[i].day == 15) {
            ++found15;
            CHECK(cells[i].label[0] == '\0');
        }
    }
    CHECK_EQ_int(found15, 1);

    // ---- 性能实测记录（工单 10 交付物 8：翻月重建成本）----
    // 整月构建 = 42 格 × DisplayLabel（09 引擎单日 ~21-54µs）→ 预算内（<20ms 宽松上界，
    // 期望 ~1-3ms；每次跑测打印实测均值供工单 Comments 记录）
    {
        const auto t0 = std::chrono::steady_clock::now();
        constexpr int kRounds = 200;
        for (int i = 0; i < kRounds; ++i) {
            CalendarModel::BuildMonth(2026, 12, today, events, cells);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double avg_us =
            std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count() /
            static_cast<double>(kRounds);
        std::printf("BuildMonth(2026-12) avg %.1f us (%d rounds)\n", avg_us, kRounds);
        CHECK(avg_us < 20000.0);
    }
}

// ==================== 月历模型（工单 10）：时间窗判定 ====================
//
// 接缝：CalendarModel 静态纯函数 + CalendarNow 显式入参（Mock/Fake 时钟驱动）。
// 语义契约（spec 用户故事 27/29 + 工单验收）：
// - 接下来 N 条 = 未开始的日程按 List() 升序取前 N（定时：起始分钟 >= 现在分钟；
//   全天：日期 >= 今天，当天内持续可见）；
// - 1 小时内（反白）= 定时条目且 0 <= 起始-现在 < 60 分钟；全天条目永不反白；
// - 到点提醒 = 定时条目且 日期==今天 && HH:MM==现在分钟（全天条目不提醒，
//   与旧 memo 无时间条目不触发闹钟的行为一致）。

namespace {
// 最小 ClockProvider 假实现（ui/tests 不依赖 sim/core；驱动 CalendarNow::FromTm）
class FakeClock : public rlcd_ui::ClockProvider {
public:
    uint32_t Millis() override { return millis_; }
    int64_t UnixSeconds() override { return 0; }
    bool GetLocalTime(struct tm* out) override {
        if (out == nullptr) return false;
        *out = tm_;
        return true;
    }
    bool IsTimeSynced() override { return true; }

    void Set(int y, int mo, int d, int h, int mi) {
        tm_ = {};
        tm_.tm_year = y - 1900;
        tm_.tm_mon = mo - 1;
        tm_.tm_mday = d;
        tm_.tm_hour = h;
        tm_.tm_min = mi;
    }

private:
    struct tm tm_ = {};
    uint32_t millis_ = 0;
};
}  // namespace

void TestCalendarModelTimeWindow() {
    // ---- 排序契约（services.h List() "按日期+时间升序"，全天排当天末尾） ----
    std::vector<CalendarEvent> unsorted = {
        MakeEvent(2026, 12, 7, -1, -1, "全天D"),
        MakeEvent(2026, 12, 5, 18, 0, "B"),
        MakeEvent(2026, 12, 8, 8, 0, "E"),
        MakeEvent(2026, 12, 5, 9, 0, "A"),
        MakeEvent(2026, 12, 6, 10, 0, "C"),
    };
    CalendarModel::SortEvents(&unsorted);
    CHECK_EQ_str(unsorted[0].content.c_str(), "A");     // 12-05 09:00
    CHECK_EQ_str(unsorted[1].content.c_str(), "B");     // 12-05 18:00
    CHECK_EQ_str(unsorted[2].content.c_str(), "C");     // 12-06 10:00
    CHECK_EQ_str(unsorted[3].content.c_str(), "全天D"); // 12-07 全天（当天末尾）
    CHECK_EQ_str(unsorted[4].content.c_str(), "E");     // 12-08 08:00
    const std::vector<CalendarEvent> events = unsorted;  // 后续按升序使用

    // ---- FakeClock 驱动（Mock 时钟 → tm → CalendarNow，页面同款换算路径） ----
    FakeClock clock;
    auto NowAt = [&clock](int y, int mo, int d, int h, int mi) {
        clock.Set(y, mo, d, h, mi);
        struct tm t;
        clock.GetLocalTime(&t);
        return CalendarNow::FromTm(t);
    };
    CalendarNow now = NowAt(2026, 12, 5, 14, 0);
    CHECK_EQ_int(now.year, 2026);
    CHECK_EQ_int(now.hour, 14);
    CHECK_EQ_int(now.minute, 0);

    // IsUpcoming：A(09:00) 已过 → 否；B(18:00)/C/D(全天当天)/E → 是
    CHECK(!CalendarModel::IsUpcoming(events[0], now));
    CHECK(CalendarModel::IsUpcoming(events[1], now));
    CHECK(CalendarModel::IsUpcoming(events[2], now));
    CHECK(CalendarModel::IsUpcoming(events[3], now));   // 全天今天 23:59 前都算
    CHECK(CalendarModel::IsUpcoming(events[4], now));

    // UpcomingIndices：升序取前 3 → {1,2,3}；截断 2 → {1,2}；全量 9 → 4 条（A 被滤）
    std::vector<size_t> up3 = CalendarModel::UpcomingIndices(events, now, 3);
    CHECK_EQ_int(up3.size(), 3);
    CHECK_EQ_int(up3[0], 1);
    CHECK_EQ_int(up3[1], 2);
    CHECK_EQ_int(up3[2], 3);
    std::vector<size_t> up2 = CalendarModel::UpcomingIndices(events, now, 2);
    CHECK_EQ_int(up2.size(), 2);
    std::vector<size_t> up9 = CalendarModel::UpcomingIndices(events, now, 9);
    CHECK_EQ_int(up9.size(), 4);
    CHECK(CalendarModel::UpcomingIndices({}, now, 3).empty());

    // ---- 分钟边界：IsUpcoming 在起始分钟仍为真，下一分钟转假 ----
    now = NowAt(2026, 12, 5, 17, 59);
    CHECK(CalendarModel::IsUpcoming(events[1], now));   // B 18:00，现在 17:59
    CHECK(CalendarModel::IsImminent(events[1], now));   // 差 1 分钟 → 已在 60 分钟窗内
    now = NowAt(2026, 12, 5, 18, 0);
    CHECK(CalendarModel::IsUpcoming(events[1], now));   // 起始分钟 = 即将开始（含）
    CHECK(CalendarModel::IsImminent(events[1], now));   // 差 0 分钟 → 反白
    now = NowAt(2026, 12, 5, 18, 1);
    CHECK(!CalendarModel::IsUpcoming(events[1], now));  // 过 1 分钟即移出

    // ---- 1 小时窗口边界（含=0，上界=60 不含） ----
    now = NowAt(2026, 12, 5, 17, 0);   // B 18:00 → 差 60 分钟
    CHECK(!CalendarModel::IsImminent(events[1], now));  // 60 分钟整 → 不反白
    now = NowAt(2026, 12, 5, 17, 1);   // 差 59 分钟
    CHECK(CalendarModel::IsImminent(events[1], now));
    // 全天条目永不反白（无起始时刻）
    CHECK(!CalendarModel::IsImminent(events[3], now));
    // 已过条目不反白
    now = NowAt(2026, 12, 5, 19, 0);
    CHECK(!CalendarModel::IsImminent(events[1], now));

    // ---- 跨日：23:31 → 次日 00:30 的条目差 59 分钟 → 反白 ----
    std::vector<CalendarEvent> night = { MakeEvent(2026, 12, 6, 0, 30, "夜班") };
    now = NowAt(2026, 12, 5, 23, 31);
    CHECK(CalendarModel::IsUpcoming(night[0], now));
    CHECK(CalendarModel::IsImminent(night[0], now));
    now = NowAt(2026, 12, 5, 23, 29);  // 差 61 分钟
    CHECK(!CalendarModel::IsImminent(night[0], now));

    // ---- 跨月/跨年：12-31 23:31 → 2027-01-01 00:30 ----
    std::vector<CalendarEvent> nye = { MakeEvent(2027, 1, 1, 0, 30, "跨年") };
    now = NowAt(2026, 12, 31, 23, 31);
    CHECK(CalendarModel::IsImminent(nye[0], now));
    // 跨月"接下来"：12-31 时，明年 1 月条目仍入选
    std::vector<size_t> up_nye = CalendarModel::UpcomingIndices(nye, now, 3);
    CHECK_EQ_int(up_nye.size(), 1);

    // ---- 全天条目跨日消失：昨天全天 → 不再 upcoming ----
    std::vector<CalendarEvent> allday = { MakeEvent(2026, 12, 5, -1, -1, "展览") };
    now = NowAt(2026, 12, 5, 23, 59);
    CHECK(CalendarModel::IsUpcoming(allday[0], now));
    now = NowAt(2026, 12, 6, 0, 0);
    CHECK(!CalendarModel::IsUpcoming(allday[0], now));

    // ---- 到点提醒匹配 IsDue ----
    std::vector<CalendarEvent> due_list = {
        MakeEvent(2026, 12, 5, 15, 0, "开会"),
        MakeEvent(2026, 12, 5, -1, -1, "全天不提醒"),
        MakeEvent(2026, 12, 6, 15, 0, "明天同时刻"),
    };
    now = NowAt(2026, 12, 5, 15, 0);
    CHECK(CalendarModel::IsDue(due_list[0], now));
    CHECK(!CalendarModel::IsDue(due_list[1], now));   // 全天：无提醒时刻
    CHECK(!CalendarModel::IsDue(due_list[2], now));   // 日期不符
    now = NowAt(2026, 12, 5, 15, 1);
    CHECK(!CalendarModel::IsDue(due_list[0], now));   // 分钟不符（每分钟仅一次触发窗）

    // ---- 绝对时间戳（页面刷新锚点）：同 tm_min 跨小时必须可区分 ----
    const CalendarNow a = NowAt(2026, 12, 5, 8, 30);
    const CalendarNow b = NowAt(2026, 12, 5, 10, 30);   // tm_min 同为 30
    const CalendarNow c = NowAt(2026, 12, 6, 8, 30);    // 跨日同时刻
    CHECK(CalendarModel::ToMinutes(b) - CalendarModel::ToMinutes(a) == 120);
    CHECK(CalendarModel::ToMinutes(c) - CalendarModel::ToMinutes(a) == 1440);
    CHECK(CalendarModel::ToDays(c) - CalendarModel::ToDays(a) == 1);
}

// ==================== 月历模型（工单 10）：格式化与解析 ====================
//
// 契约（工单交付物 1/4）：
// - 日程模型 = 日期(YYYY-MM-DD) + 时间(HH:MM，可选=全天) + 内容；
// - 解析/校验为 MCP self.calendar.* 与串口 cal 命令共用入口（spec 用户故事 43）；
// - 页面底部条行 = "今天/明天/MM-DD  HH:MM|全天  内容"；
//   legacy 卡片紧凑行 = "今/明/M/D +HH:MM|全天+内容"（126px 窄卡，超长由 LONG_CLIP 裁剪）。

void TestCalendarModelFormat() {
    FakeClock clock;
    auto NowAt = [&clock](int y, int mo, int d, int h, int mi) {
        clock.Set(y, mo, d, h, mi);
        struct tm t;
        clock.GetLocalTime(&t);
        return CalendarNow::FromTm(t);
    };
    const CalendarNow now = NowAt(2026, 12, 5, 14, 0);
    char buf[96];

    // ---- 页面底部条行 ----
    CHECK(CalendarModel::FormatEventLine(MakeEvent(2026, 12, 5, 15, 0, "开会"), now, buf,
                                         sizeof(buf)));
    CHECK_EQ_str(buf, "今天 15:00 开会");
    CHECK(CalendarModel::FormatEventLine(MakeEvent(2026, 12, 6, 9, 0, "晨会"), now, buf,
                                         sizeof(buf)));
    CHECK_EQ_str(buf, "明天 09:00 晨会");
    CHECK(CalendarModel::FormatEventLine(MakeEvent(2026, 12, 7, -1, -1, "牙医"), now, buf,
                                         sizeof(buf)));
    CHECK_EQ_str(buf, "12-07 全天 牙医");
    CHECK(CalendarModel::FormatEventLine(MakeEvent(2026, 12, 7, 14, 30, "牙医"), now, buf,
                                         sizeof(buf)));
    CHECK_EQ_str(buf, "12-07 14:30 牙医");
    // 跨年：绝对日期带年份
    CHECK(CalendarModel::FormatEventLine(MakeEvent(2027, 1, 2, 8, 0, "开工"), now, buf, sizeof(buf)));
    CHECK_EQ_str(buf, "2027-01-02 08:00 开工");
    // 过去日期同样按绝对日期渲染（防御：函数本身不判未来）
    CHECK(CalendarModel::FormatEventLine(MakeEvent(2026, 12, 4, 8, 0, "昨天"), now, buf,
                                         sizeof(buf)));
    CHECK_EQ_str(buf, "12-04 08:00 昨天");
    // buf 不足 → false，不越界
    char small[8];
    CHECK(!CalendarModel::FormatEventLine(MakeEvent(2026, 12, 5, 15, 0, "开会"), now, small,
                                          sizeof(small)));

    // ---- legacy 卡片紧凑行 ----
    CHECK(CalendarModel::FormatScheduleLine(MakeEvent(2026, 12, 5, 15, 0, "开会"), now, buf,
                                            sizeof(buf)));
    CHECK_EQ_str(buf, "今15:00开会");
    CHECK(CalendarModel::FormatScheduleLine(MakeEvent(2026, 12, 6, 9, 0, "晨会"), now, buf,
                                            sizeof(buf)));
    CHECK_EQ_str(buf, "明09:00晨会");
    CHECK(CalendarModel::FormatScheduleLine(MakeEvent(2026, 12, 7, -1, -1, "牙医"), now, buf,
                                            sizeof(buf)));
    CHECK_EQ_str(buf, "12/7全天牙医");
    CHECK(CalendarModel::FormatScheduleLine(MakeEvent(2026, 12, 7, 14, 30, "牙医"), now, buf,
                                            sizeof(buf)));
    CHECK_EQ_str(buf, "12/7 14:30牙医");

    // ---- 卡片块文本：接下来 3 条（升序、滤过期、\n 连接）；空 → "暂无日程" ----
    std::vector<CalendarEvent> events = {
        MakeEvent(2026, 12, 5, 9, 0, "已过"),
        MakeEvent(2026, 12, 5, 15, 0, "开会"),
        MakeEvent(2026, 12, 5, -1, -1, "展览"),
        MakeEvent(2026, 12, 6, 9, 0, "晨会"),
    };
    std::string block = CalendarModel::FormatScheduleBlock(events, now, 3);
    CHECK_EQ_str(block.c_str(), "今15:00开会\n今全天展览\n明09:00晨会");
    // 截断到 2 条
    CHECK_EQ_str(CalendarModel::FormatScheduleBlock(events, now, 2).c_str(),
                 "今15:00开会\n今全天展览");
    // 空日程
    CHECK_EQ_str(CalendarModel::FormatScheduleBlock({}, now, 3).c_str(), "暂无日程");
    // 全部过期
    std::vector<CalendarEvent> past = { MakeEvent(2026, 12, 4, 9, 0, "旧") };
    CHECK_EQ_str(CalendarModel::FormatScheduleBlock(past, now, 3).c_str(), "暂无日程");

    // ---- ParseDate：严格 YYYY-MM-DD，合法民用日，引擎覆盖范围 1901..2099 ----
    int y, m, d;
    CHECK(CalendarModel::ParseDate("2026-12-05", &y, &m, &d));
    CHECK(y == 2026 && m == 12 && d == 5);
    CHECK(CalendarModel::ParseDate("2024-02-29", &y, &m, &d));   // 闰日
    CHECK(!CalendarModel::ParseDate("1900-02-29", &y, &m, &d));  // 世纪年不闰
    CHECK(!CalendarModel::ParseDate("2026-12-5", &y, &m, &d));   // 非 10 字符
    CHECK(!CalendarModel::ParseDate("2026/12/05", &y, &m, &d));  // 分隔符错
    CHECK(!CalendarModel::ParseDate("2026-13-01", &y, &m, &d));
    CHECK(!CalendarModel::ParseDate("2026-00-10", &y, &m, &d));
    CHECK(!CalendarModel::ParseDate("2026-02-30", &y, &m, &d));
    CHECK(!CalendarModel::ParseDate("2026-04-31", &y, &m, &d));
    CHECK(!CalendarModel::ParseDate("abcd-ef-gh", &y, &m, &d));
    CHECK(!CalendarModel::ParseDate("", &y, &m, &d));
    CHECK(!CalendarModel::ParseDate("2026-12-05 15:00", &y, &m, &d));  // 带尾巴拒绝
    CHECK(!CalendarModel::ParseDate("1899-12-31", &y, &m, &d));  // 引擎范围外
    CHECK(!CalendarModel::ParseDate("2100-01-01", &y, &m, &d));
    CHECK(CalendarModel::ParseDate("1901-01-01", &y, &m, &d));   // 端点含
    CHECK(CalendarModel::ParseDate("2099-12-31", &y, &m, &d));

    // ---- ParseTime：空串=全天(-1)；严格 HH:MM ----
    int hh, mi;
    CHECK(CalendarModel::ParseTime("", &hh, &mi));
    CHECK(hh == -1 && mi == -1);
    CHECK(CalendarModel::ParseTime("15:00", &hh, &mi));
    CHECK(hh == 15 && mi == 0);
    CHECK(CalendarModel::ParseTime("07:30", &hh, &mi));
    CHECK(!CalendarModel::ParseTime("24:00", &hh, &mi));
    CHECK(!CalendarModel::ParseTime("15:60", &hh, &mi));
    CHECK(!CalendarModel::ParseTime("5:00", &hh, &mi));
    CHECK(!CalendarModel::ParseTime("15:0", &hh, &mi));
    CHECK(!CalendarModel::ParseTime("1500", &hh, &mi));
    CHECK(!CalendarModel::ParseTime("下午3点", &hh, &mi));

    // ---- 内容校验与容量契约 ----
    CHECK(!CalendarModel::ValidateContent(""));
    CHECK(!CalendarModel::ValidateContent(nullptr));
    CHECK(CalendarModel::ValidateContent("开会"));
    std::string max_content(CalendarModel::kMaxContentBytes, 'x');
    CHECK(CalendarModel::ValidateContent(max_content.c_str()));
    CHECK(!CalendarModel::ValidateContent((max_content + "y").c_str()));
    CHECK_EQ_int(CalendarModel::kMaxEvents, 20);
}

// ==================== 日视图模型（工单 41）：时间→像素映射 / 滚动窗 ====================
//
// 契约（工单 41 验收：块位置 = 时间线性映射、滚动窗口边界）：
// - MinuteToContentY = minute*2/3（kHourH=40px/小时，纯整数截断，唯一实现——
//   渲染层与宿主断言共用，杜绝两端各算一套）；
// - 可视窗分钟数 = 视口高×60/40；滚动夹取 [0, 1440-window]；
// - KEY 双击步进 +180 分钟，越过上限回绕 0（单向循环可达全日，决策记录）。

using rlcd_ui::DayBlock;
using rlcd_ui::DayLayout;
using rlcd_ui::DayViewModel;

void TestDayViewModelMapping() {
    // ---- 线性映射锚点（独立手算：40px/h → 2/3 px/min） ----
    CHECK_EQ_int(DayViewModel::MinuteToContentY(0), 0);
    CHECK_EQ_int(DayViewModel::MinuteToContentY(1), 0);     // 截断
    CHECK_EQ_int(DayViewModel::MinuteToContentY(2), 1);
    CHECK_EQ_int(DayViewModel::MinuteToContentY(3), 2);
    CHECK_EQ_int(DayViewModel::MinuteToContentY(60), 40);   // 1 小时 = 40px
    CHECK_EQ_int(DayViewModel::MinuteToContentY(90), 60);
    CHECK_EQ_int(DayViewModel::MinuteToContentY(360), 240); // 6:00
    CHECK_EQ_int(DayViewModel::MinuteToContentY(720), 480); // 12:00 = 内容中线
    CHECK_EQ_int(DayViewModel::MinuteToContentY(825), 550); // 13:45
    CHECK_EQ_int(DayViewModel::MinuteToContentY(1439), 959);
    // 线性性抽样：y(2m) - y(m) ∈ {0,1}（2/3 px/min 单调不减）
    for (int m = 0; m < 1439; ++m) {
        const int dy = DayViewModel::MinuteToContentY(m + 1) -
                       DayViewModel::MinuteToContentY(m);
        CHECK(dy == 0 || dy == 1);
        if (dy != 0 && dy != 1) break;  // 失败时避免 1439 条重复输出
    }
    CHECK_EQ_int(DayViewModel::kContentH, 960);
    CHECK_EQ_int(DayViewModel::kBlockH, 20);  // 30 分钟默认块 = 20px

    // ---- 可视窗分钟数（视口三档几何：全天区 0/1/2 行） ----
    CHECK_EQ_int(DayViewModel::WindowMinutes(262), 393);
    CHECK_EQ_int(DayViewModel::WindowMinutes(242), 363);
    CHECK_EQ_int(DayViewModel::WindowMinutes(223), 334);
    CHECK_EQ_int(DayViewModel::WindowMinutes(0), 0);
    CHECK_EQ_int(DayViewModel::WindowMinutes(-4), 0);
    // 视口高覆盖全天（960px）→ 窗 = 1440，滚动上限 0
    CHECK_EQ_int(DayViewModel::WindowMinutes(960), 1440);
    CHECK_EQ_int(DayViewModel::MaxScroll(960), 0);

    // ---- 滚动夹取边界 ----
    CHECK_EQ_int(DayViewModel::MaxScroll(262), 1440 - 393);  // 1047
    CHECK_EQ_int(DayViewModel::ClampScroll(-5, 262), 0);
    CHECK_EQ_int(DayViewModel::ClampScroll(0, 262), 0);
    CHECK_EQ_int(DayViewModel::ClampScroll(500, 262), 500);
    CHECK_EQ_int(DayViewModel::ClampScroll(1047, 262), 1047);  // 上限含端点
    CHECK_EQ_int(DayViewModel::ClampScroll(4000, 262), 1047);
    CHECK_EQ_int(DayViewModel::ClampScroll(500, 0), 0);        // 非法视口 → 0

    // ---- KEY 双击步进：+180，触底回绕 ----
    CHECK_EQ_int(DayViewModel::NextScroll(0, 262), 180);
    CHECK_EQ_int(DayViewModel::NextScroll(180, 262), 360);
    CHECK_EQ_int(DayViewModel::NextScroll(867, 262), 1047);  // 恰好落上限，不回绕
    CHECK_EQ_int(DayViewModel::NextScroll(1047, 262), 0);    // 触底 → 回绕 0:00
    CHECK_EQ_int(DayViewModel::NextScroll(900, 262), 0);     // 越上限 → 回绕
    CHECK_EQ_int(DayViewModel::NextScroll(-10, 262), 180);   // 非法输入先夹取
    CHECK_EQ_int(DayViewModel::NextScroll(0, 960), 0);       // 全天视口无处可滚
}

// ==================== 日视图模型（工单 41）：单日布局 / 车道 / 锚点 ====================
//
// 契约（工单 41 验收：块布局重叠并排、全天区排序、1 小时反白复用月历纯函数）：
// - 当日过滤：全天（hour<0）→ allday（List() 相对序）；定时 → blocks（升序）；
// - 块区间 [start, start+30)（无结束时间字段 → 默认 30 分钟，决策记录）；
// - 重叠簇并排分道：贪心最左可用道，簇收口后同簇等宽（Outlook 语义）；
// - imminent = CalendarModel::IsImminent（59/60/61 分钟边界与月历完全一致）。

void TestDayViewModelLayout() {
    const CalendarNow now{2026, 12, 13, 13, 45};  // 周日

    // ---- 常规日：全天 ×1 + 定时 5 条（含重叠簇）+ 他日干扰条目 ----
    std::vector<CalendarEvent> events = {
        MakeEvent(2026, 12, 13, 9, 0, "晨会"),
        MakeEvent(2026, 12, 13, 14, 0, "评审"),
        MakeEvent(2026, 12, 13, 14, 15, "讨论"),     // 与评审重叠 → 2 车道
        MakeEvent(2026, 12, 13, 14, 40, "续评"),     // 链式重叠，回道 0
        MakeEvent(2026, 12, 13, 18, 0, "晚宴"),      // 独立簇
        MakeEvent(2026, 12, 13, -1, -1, "大雪节气"), // 全天
        MakeEvent(2026, 12, 14, 10, 0, "他日排除"),
        MakeEvent(2026, 12, 12, 8, 0, "昨日排除"),
    };
    CalendarModel::SortEvents(&events);  // List() 契约序（定时升序，全天排当天末尾）
    DayLayout layout;
    DayViewModel::BuildDayLayout(events, 2026, 12, 13, now, &layout);

    // 全天区：1 条 → 1 行，无溢出
    CHECK_EQ_int(layout.allday.size(), 1);
    CHECK_EQ_int(layout.AllDayRows(), 1);
    CHECK_EQ_int(layout.AllDayHidden(), 0);
    CHECK_EQ_str(events[layout.allday[0]].content.c_str(), "大雪节气");

    // 定时块：他日条目排除，升序 5 条
    CHECK_EQ_int(layout.blocks.size(), 5);
    CHECK_EQ_int(layout.blocks[0].start_min, 540);   // 09:00
    CHECK_EQ_int(layout.blocks[1].start_min, 840);   // 14:00
    CHECK_EQ_int(layout.blocks[2].start_min, 855);   // 14:15
    CHECK_EQ_int(layout.blocks[3].start_min, 880);   // 14:40
    CHECK_EQ_int(layout.blocks[4].start_min, 1080);  // 18:00
    for (const DayBlock& b : layout.blocks) {
        CHECK(b.event_index < events.size());
        CHECK_EQ_int(events[b.event_index].day, 13);  // 全部当日
    }

    // 线性映射落位 + 默认块高
    CHECK_EQ_int(layout.blocks[0].y, 360);  // 540*2/3
    CHECK_EQ_int(layout.blocks[0].h, 20);
    CHECK_EQ_int(layout.blocks[1].y, 560);  // 840*2/3
    CHECK_EQ_int(layout.blocks[2].y, 570);  // 855*2/3

    // 车道：09:00 独立簇 1 道；14:00/14:15/14:40 同簇 2 道（贪心回道）；18:00 1 道
    CHECK_EQ_int(layout.blocks[0].lanes, 1);
    CHECK_EQ_int(layout.blocks[0].lane, 0);
    CHECK_EQ_int(layout.blocks[1].lanes, 2);
    CHECK_EQ_int(layout.blocks[1].lane, 0);
    CHECK_EQ_int(layout.blocks[2].lanes, 2);
    CHECK_EQ_int(layout.blocks[2].lane, 1);
    CHECK_EQ_int(layout.blocks[3].lanes, 2);  // 链式重叠仍属同簇
    CHECK_EQ_int(layout.blocks[3].lane, 0);   // 道 0 已空闲（14:30 结束 <= 14:40）
    CHECK_EQ_int(layout.blocks[4].lanes, 1);

    // imminent 反白（now=13:45）：14:00（+15min）/14:15（+30min）反白；
    // 09:00 已开始、14:40（+55min）反白、18:00（+255min）不反白
    CHECK(!layout.blocks[0].imminent);
    CHECK(layout.blocks[1].imminent);
    CHECK(layout.blocks[2].imminent);
    CHECK(layout.blocks[3].imminent);
    CHECK(!layout.blocks[4].imminent);
    // 与月历纯函数逐块一致（复用断言：同一输入同一结果）
    for (const DayBlock& b : layout.blocks) {
        CHECK(b.imminent == CalendarModel::IsImminent(events[b.event_index], now));
    }

    // ---- 反白边界 59/60/61 分钟（与月历时间窗同源语义） ----
    DayLayout edge;
    std::vector<CalendarEvent> edge_events = {
        MakeEvent(2026, 12, 13, 14, 44, "差59分"),  // 13:45 → +59 → 反白
        MakeEvent(2026, 12, 13, 14, 45, "差60分"),  // +60 → 不反白（[0,60) 窗口）
        MakeEvent(2026, 12, 13, 14, 46, "差61分"),
    };
    CalendarModel::SortEvents(&edge_events);
    DayViewModel::BuildDayLayout(edge_events, 2026, 12, 13, now, &edge);
    CHECK(edge.blocks[0].imminent);
    CHECK(!edge.blocks[1].imminent);
    CHECK(!edge.blocks[2].imminent);

    // ---- 相邻不重叠（14:00 / 14:30 首尾相接）→ 各自独立簇 1 道 ----
    DayLayout adjacent;
    std::vector<CalendarEvent> adj_events = {
        MakeEvent(2026, 12, 13, 14, 0, "前半"),
        MakeEvent(2026, 12, 13, 14, 30, "后半"),
    };
    CalendarModel::SortEvents(&adj_events);
    DayViewModel::BuildDayLayout(adj_events, 2026, 12, 13, now, &adjacent);
    CHECK_EQ_int(adjacent.blocks.size(), 2);
    CHECK_EQ_int(adjacent.blocks[0].lanes, 1);
    CHECK_EQ_int(adjacent.blocks[1].lanes, 1);

    // ---- 同时刻两条 → 2 车道并排 ----
    DayLayout same;
    std::vector<CalendarEvent> same_events = {
        MakeEvent(2026, 12, 13, 15, 0, "甲"),
        MakeEvent(2026, 12, 13, 15, 0, "乙"),
    };
    CalendarModel::SortEvents(&same_events);
    DayViewModel::BuildDayLayout(same_events, 2026, 12, 13, now, &same);
    CHECK_EQ_int(same.blocks.size(), 2);
    CHECK_EQ_int(same.blocks[0].lanes, 2);
    CHECK_EQ_int(same.blocks[1].lanes, 2);
    CHECK(same.blocks[0].lane != same.blocks[1].lane);

    // ---- 日末/日初边界：00:00 与 23:45（块高裁剪到内容底） ----
    DayLayout bounds;
    std::vector<CalendarEvent> bound_events = {
        MakeEvent(2026, 12, 13, 0, 0, "零点"),
        MakeEvent(2026, 12, 13, 23, 45, "深夜"),
        MakeEvent(2026, 12, 13, 23, 59, "日末"),
    };
    CalendarModel::SortEvents(&bound_events);
    DayViewModel::BuildDayLayout(bound_events, 2026, 12, 13, now, &bounds);
    CHECK_EQ_int(bounds.blocks[0].y, 0);
    CHECK_EQ_int(bounds.blocks[0].h, 20);
    CHECK_EQ_int(bounds.blocks[1].y, 950);   // 1425*2/3
    CHECK_EQ_int(bounds.blocks[1].h, 10);    // 裁剪：960-950
    CHECK_EQ_int(bounds.blocks[2].y, 959);   // 1439*2/3
    CHECK_EQ_int(bounds.blocks[2].h, 1);     // 裁剪：960-959

    // ---- 全天区溢出：3 条 → 2 行（首条 + 汇总），allday 保留全部下标 ----
    DayLayout overflow;
    std::vector<CalendarEvent> ov_events = {
        MakeEvent(2026, 12, 13, -1, -1, "甲"),
        MakeEvent(2026, 12, 13, -1, -1, "乙"),
        MakeEvent(2026, 12, 13, -1, -1, "丙"),
    };
    CalendarModel::SortEvents(&ov_events);
    DayViewModel::BuildDayLayout(ov_events, 2026, 12, 13, now, &overflow);
    CHECK_EQ_int(overflow.allday.size(), 3);
    CHECK_EQ_int(overflow.blocks.size(), 0);
    CHECK_EQ_int(overflow.AllDayRows(), 2);
    CHECK_EQ_int(overflow.AllDayHidden(), 2);
    // 2 条 → 2 行全展示，无汇总
    DayLayout two;
    std::vector<CalendarEvent> two_events = {
        MakeEvent(2026, 12, 13, -1, -1, "甲"),
        MakeEvent(2026, 12, 13, -1, -1, "乙"),
    };
    CalendarModel::SortEvents(&two_events);
    DayViewModel::BuildDayLayout(two_events, 2026, 12, 13, now, &two);
    CHECK_EQ_int(two.AllDayRows(), 2);
    CHECK_EQ_int(two.AllDayHidden(), 0);
    // 空日：0 行 / 0 块
    DayLayout empty;
    DayViewModel::BuildDayLayout({}, 2026, 12, 13, now, &empty);
    CHECK_EQ_int(empty.AllDayRows(), 0);
    CHECK(empty.blocks.empty());

    // ---- 默认锚点（进页/切日重锚规则） ----
    // 今天：now(13:45=825) - window(262px→393)/2 = 825-196 = 629
    CHECK_EQ_int(DayViewModel::DefaultAnchor(layout, true, now, 262), 629);
    // 他日有定时日程：首条 09:00 前 1h = 480
    CHECK_EQ_int(DayViewModel::DefaultAnchor(layout, false, now, 262), 480);
    // 他日无定时日程（纯全天/空日）：6:00 = 360
    CHECK_EQ_int(DayViewModel::DefaultAnchor(overflow, false, now, 262), 360);
    CHECK_EQ_int(DayViewModel::DefaultAnchor(empty, false, now, 262), 360);
    // 清晨今天：825→ now 01:00 → 60-196 < 0 → 夹 0
    const CalendarNow dawn{2026, 12, 13, 1, 0};
    CHECK_EQ_int(DayViewModel::DefaultAnchor(empty, true, dawn, 262), 0);
    // 深夜今天：now 23:30 → 1410-196 = 1214 → 夹上限 1047
    const CalendarNow late{2026, 12, 13, 23, 30};
    CHECK_EQ_int(DayViewModel::DefaultAnchor(empty, true, late, 262), 1047);
    // 他日首条贴近 0 点：00:30 → 30-60 < 0 → 夹 0
    DayLayout early_day;
    std::vector<CalendarEvent> early_events = {MakeEvent(2026, 12, 14, 0, 30, "凌晨")};
    CalendarModel::SortEvents(&early_events);
    DayViewModel::BuildDayLayout(early_events, 2026, 12, 14, now, &early_day);
    CHECK_EQ_int(DayViewModel::DefaultAnchor(early_day, false, now, 262), 0);

    // ---- 车道几何（并排均分 + 4px 隙 + 上限 4 道） ----
    int x = -1, w = -1;
    DayViewModel::LaneGeometry(0, 1, &x, &w);
    CHECK_EQ_int(x, 48);
    CHECK_EQ_int(w, 344);  // 348-4
    DayViewModel::LaneGeometry(0, 2, &x, &w);
    CHECK_EQ_int(x, 48);
    CHECK_EQ_int(w, 170);  // 174-4
    DayViewModel::LaneGeometry(1, 2, &x, &w);
    CHECK_EQ_int(x, 222);  // 48+174
    CHECK_EQ_int(w, 170);
    DayViewModel::LaneGeometry(3, 4, &x, &w);
    CHECK_EQ_int(x, 48 + 3 * 87);
    CHECK_EQ_int(w, 83);  // 87-4
    // 防御：车道越界夹回 / 道数越界夹到 kLaneMax / 0 道按 1 道
    DayViewModel::LaneGeometry(5, 2, &x, &w);
    CHECK_EQ_int(x, 222);
    DayViewModel::LaneGeometry(0, 99, &x, &w);
    CHECK_EQ_int(w, 83);  // kLaneMax=4
    DayViewModel::LaneGeometry(0, 0, &x, &w);
    CHECK_EQ_int(w, 344);
    // 并排块互不重叠（渲染断言的几何前提）
    for (int lanes = 1; lanes <= 4; ++lanes) {
        int prev_right = -1;
        for (int lane = 0; lane < lanes; ++lane) {
            int bx = 0, bw = 0;
            DayViewModel::LaneGeometry(lane, lanes, &bx, &bw);
            CHECK(bx > prev_right);
            CHECK(bx + bw <= 400);
            prev_right = bx + bw;
        }
    }
}

// ==================== 日视图模型（工单 41）：日期步进 / 格式化 ====================

void TestDayViewModelDate() {
    // ---- ShiftDate：days-from-civil 逆变换（跨月/跨年/闰年/世纪年） ----
    int y = 2026, m = 12, d = 13;
    DayViewModel::ShiftDate(&y, &m, &d, +1);
    CHECK(y == 2026 && m == 12 && d == 14);
    DayViewModel::ShiftDate(&y, &m, &d, -1);
    CHECK(y == 2026 && m == 12 && d == 13);
    y = 2026; m = 12; d = 31;
    DayViewModel::ShiftDate(&y, &m, &d, +1);  // 跨年
    CHECK(y == 2027 && m == 1 && d == 1);
    DayViewModel::ShiftDate(&y, &m, &d, -1);
    CHECK(y == 2026 && m == 12 && d == 31);
    y = 2024; m = 2; d = 28;
    DayViewModel::ShiftDate(&y, &m, &d, +1);  // 闰年
    CHECK(y == 2024 && m == 2 && d == 29);
    DayViewModel::ShiftDate(&y, &m, &d, +1);
    CHECK(y == 2024 && m == 3 && d == 1);
    y = 2026; m = 2; d = 28;
    DayViewModel::ShiftDate(&y, &m, &d, +1);  // 平年
    CHECK(y == 2026 && m == 3 && d == 1);
    y = 2000; m = 2; d = 28;
    DayViewModel::ShiftDate(&y, &m, &d, +1);  // 400 年再闰
    CHECK(y == 2000 && m == 2 && d == 29);
    y = 1900; m = 2; d = 28;
    DayViewModel::ShiftDate(&y, &m, &d, +1);  // 世纪年不闰
    CHECK(y == 1900 && m == 3 && d == 1);
    y = 2026; m = 3; d = 1;
    DayViewModel::ShiftDate(&y, &m, &d, -1);  // 平年 3-1 前一天
    CHECK(y == 2026 && m == 2 && d == 28);

    // ---- 与月历 ToDays 同一基：往返一致 + 长跨度 ----
    for (int delta : {-365, -60, -1, 0, 1, 60, 365, 1461}) {
        int yy = 2026, mm = 12, dd = 13;
        DayViewModel::ShiftDate(&yy, &mm, &dd, delta);
        CalendarNow a{2026, 12, 13, 0, 0};
        CalendarNow b{yy, mm, dd, 0, 0};
        CHECK_EQ_int(CalendarModel::ToDays(b) - CalendarModel::ToDays(a), delta);
        // 结果必为合法民用日
        CHECK(CalendarModel::DaysInMonth(yy, mm) >= dd && dd >= 1);
    }
}

void TestDayViewModelFormat() {
    char buf[96];
    // ---- 标题：今天前缀 + 年份恒显 + 周名（2026-12-13 = 周日；12-05 = 周六 交叉核对） ----
    CHECK(DayViewModel::FormatTitle(2026, 12, 13, true, buf, sizeof(buf)));
    CHECK_EQ_str(buf, "今天 2026年12月13日 周日");
    CHECK(DayViewModel::FormatTitle(2026, 12, 13, false, buf, sizeof(buf)));
    CHECK_EQ_str(buf, "2026年12月13日 周日");
    CHECK(DayViewModel::FormatTitle(2026, 12, 5, false, buf, sizeof(buf)));
    CHECK_EQ_str(buf, "2026年12月5日 周六");
    CHECK(DayViewModel::FormatTitle(2027, 1, 1, false, buf, sizeof(buf)));
    CHECK_EQ_str(buf, "2027年1月1日 周五");
    // 非法日期防御：周名省略，不崩溃
    CHECK(DayViewModel::FormatTitle(2026, 13, 45, false, buf, sizeof(buf)));
    CHECK_EQ_str(buf, "2026年13月45日");

    // ---- 块行 / 全天行 / 溢出汇总行 ----
    CHECK(DayViewModel::FormatBlockLine(MakeEvent(2026, 12, 13, 14, 5, "评审"), buf,
                                        sizeof(buf)));
    CHECK_EQ_str(buf, "14:05 评审");
    CHECK(DayViewModel::FormatBlockLine(MakeEvent(2026, 12, 13, 0, 0, "零点"), buf,
                                        sizeof(buf)));
    CHECK_EQ_str(buf, "00:00 零点");
    CHECK(DayViewModel::FormatAllDayLine(MakeEvent(2026, 12, 13, -1, -1, "大雪"), buf,
                                         sizeof(buf)));
    CHECK_EQ_str(buf, "全天 大雪");
    CHECK(DayViewModel::FormatAllDayOverflow(2, buf, sizeof(buf)));
    CHECK_EQ_str(buf, "全天 还有 2 条");

    // ---- buf 不足 → false（不越界、不截半字） ----
    char small[8];
    CHECK(!DayViewModel::FormatTitle(2026, 12, 13, true, small, sizeof(small)));
    CHECK(!DayViewModel::FormatBlockLine(MakeEvent(2026, 12, 13, 14, 5, "评审"), small,
                                         sizeof(small)));
    CHECK(!DayViewModel::FormatAllDayLine(MakeEvent(2026, 12, 13, -1, -1, "大雪"), small,
                                          sizeof(small)));
    CHECK(!DayViewModel::FormatAllDayOverflow(2, small, sizeof(small)));
}

// ==================== 主菜单隐藏名单（工单 41：dayview 不进条目） ====================

void TestMenuModelHiddenDayview() {
    // 隐藏名单契约（工单 41 + 工单 43）：dayview（月历子视图）/ chat（被主页
    // 升格替代）/ listdemo（备忘 App 顶替其菜单位置）注册表可达（navigate/
    // screen）但菜单不追加——保持 12 条（9 槽位 + hello/memo/webcfg），
    // 网格排布 4×3 单页不翻页。
    CHECK(MenuModel::IsMenuHidden("dayview"));
    // 47 R3：chat 页拆除——隐藏名单除名（页本身已不在注册表）
    CHECK(!MenuModel::IsMenuHidden("chat"));
    CHECK(MenuModel::IsMenuHidden("listdemo"));
    CHECK(!MenuModel::IsMenuHidden("hello"));
    CHECK(!MenuModel::IsMenuHidden("memo"));
    CHECK(!MenuModel::IsMenuHidden("calendar"));
    CHECK(!MenuModel::IsMenuHidden(""));

    std::vector<std::string> log;
    PageRegistry registry;
    FakePage menu(MenuModel::kMenuPageId, &log);
    FakePage dayview("dayview", &log);
    FakePage hello("hello", &log);
    FakePage weather("weather", &log);  // 槽位页 → 走槽位段且点亮
    registry.Register(&menu);
    registry.Register(&dayview);
    registry.Register(&hello);
    registry.Register(&weather);
    MenuModel model(&registry, nullptr);
    model.Reload();
    // 9 槽位 + hello 追加 = 10（dayview 被隐藏名单排除，menu 自身排除）
    CHECK_EQ_int(model.count(), 10);
    bool found_dayview = false;
    bool found_hello = false;
    for (size_t i = 0; i < model.count(); ++i) {
        if (model.At(i).page_id == "dayview") found_dayview = true;
        if (model.At(i).page_id == "hello") found_hello = true;
    }
    CHECK(!found_dayview);
    CHECK(found_hello);
    CHECK_EQ_str(model.At(9).page_id.c_str(), "hello");  // 追加段顺序不受隐藏页影响
}

// ==================== 15. 世界时钟模型（工单 11） ====================
//
// 断言接缝：PosixTz（POSIX TZ 解析+UTC→本地换算，含 DST 切换边界）、城市表匹配、
// 等距圆柱投影、WorldClockModel 的 NVS 契约与校验。期望值全部来自独立事实源
// （timeanddate/各国法定时区规则手工核对的已知时刻），不复算实现。

using rlcd_ui::PosixTz;
using rlcd_ui::WorldCity;
using rlcd_ui::WorldClockModel;

// 已知 epoch 常量（UTC，手工核对）
constexpr int64_t kEpoch2026 = 1767225600;        // 2026-01-01T00:00:00Z（周四）
constexpr int64_t kEpoch2026Jul1Noon = 1782907200;  // 2026-07-01T12:00:00Z（周三）

PosixTz MustParse(const char* s) {
    PosixTz tz;
    if (!PosixTz::Parse(s, &tz)) {
        std::printf("FAIL: PosixTz::Parse(\"%s\") 应成功\n", s);
        ++g_failures;
        ++g_checks;
    } else {
        ++g_checks;
    }
    return tz;
}

void TestPosixTzParse() {
    PosixTz tz = MustParse("CST-8");
    CHECK_EQ_int(tz.std_offset_seconds, -8 * 3600);  // 正=西：CST-8 → 东八区
    CHECK(!tz.has_dst);

    tz = MustParse("EST5EDT");
    CHECK_EQ_int(tz.std_offset_seconds, 5 * 3600);
    // 有 dst 名但无切换规则 = DST 永不生效（glibc 同语义）
    CHECK(!tz.has_dst);

    tz = MustParse("XXX-8YYY-9,M3.2.0,M11.1.0");  // 显式 dst offset
    CHECK_EQ_int(tz.std_offset_seconds, -8 * 3600);
    CHECK(tz.has_dst);
    CHECK_EQ_int(tz.dst_offset_seconds, -9 * 3600);

    tz = MustParse("IST-5:30");  // 半小时时区
    CHECK_EQ_int(tz.std_offset_seconds, -(5 * 3600 + 1800));

    tz = MustParse("CET-1CEST,M3.5.0,M10.5.0/3");
    CHECK_EQ_int(tz.dst_offset_seconds, -2 * 3600);
    CHECK(tz.dst_start.kind == PosixTz::Rule::Kind::kMonthWeekDay);
    CHECK_EQ_int(tz.dst_start.month, 3);
    CHECK_EQ_int(tz.dst_start.week, 5);
    CHECK_EQ_int(tz.dst_start.weekday, 0);
    CHECK_EQ_int(tz.dst_start.time_seconds, 2 * 3600);  // 缺省 02:00
    CHECK_EQ_int(tz.dst_end.time_seconds, 3 * 3600);    // /3

    tz = MustParse("<+14>-14");  // 引用名（日期变更线东侧）
    CHECK_EQ_int(tz.std_offset_seconds, -14 * 3600);

    tz = MustParse("");  // 空串 = UTC
    CHECK_EQ_int(tz.std_offset_seconds, 0);
    CHECK(!tz.has_dst);

    // 非法串拒绝
    PosixTz bad;
    CHECK(!PosixTz::Parse("5", &bad));
    CHECK(!PosixTz::Parse("AB", &bad));          // 名字 <3 字母
    CHECK(!PosixTz::Parse("CST", &bad));         // 缺 offset
    CHECK(!PosixTz::Parse("CST-25", &bad));      // offset 超 24h
    CHECK(!PosixTz::Parse("CST-8CEST,M13.5.0,M10.5.0", &bad));  // 月份越界
    CHECK(!PosixTz::Parse("CST-8CEST,M3.6.0,M10.5.0", &bad));   // week 越界
    CHECK(!PosixTz::Parse("CST-8CEST,J0,M10.5.0", &bad));       // Jn 从 1 起
    CHECK(!PosixTz::Parse("CST-8CEST,J366,M10.5.0", &bad));     // Jn <=365
    CHECK(!PosixTz::Parse(nullptr, &bad));
}

void TestPosixTzNoDstCities() {
    // 北京 CST-8：2026-07-01T12:00Z → 20:00 周三
    PosixTz tz = MustParse("CST-8");
    PosixTz::LocalTime t = tz.ToLocal(kEpoch2026Jul1Noon);
    CHECK_EQ_int(t.year, 2026);
    CHECK_EQ_int(t.month, 7);
    CHECK_EQ_int(t.day, 1);
    CHECK_EQ_int(t.hour, 20);
    CHECK_EQ_int(t.minute, 0);
    CHECK_EQ_int(t.weekday, 3);  // 周三
    CHECK(!t.dst);

    // 德里 IST-5:30：同时刻 → 17:30
    tz = MustParse("IST-5:30");
    t = tz.ToLocal(kEpoch2026Jul1Noon);
    CHECK_EQ_int(t.hour, 17);
    CHECK_EQ_int(t.minute, 30);
    // 2026-01-01T00:00Z → 05:30
    t = tz.ToLocal(kEpoch2026);
    CHECK_EQ_int(t.hour, 5);
    CHECK_EQ_int(t.minute, 30);
    CHECK_EQ_int(t.day, 1);
}

void TestPosixTzBerlinDstBoundary() {
    // 柏林 CET-1CEST,M3.5.0,M10.5.0/3。2026 切换日：3/29 与 10/25（末周日）。
    PosixTz tz = MustParse("CET-1CEST,M3.5.0,M10.5.0/3");
    // 2026-03-29T00:59:59Z = 01:59:59 CET（切换前一刻）
    PosixTz::LocalTime t = tz.ToLocal(1774745999);
    CHECK_EQ_int(t.hour, 1);
    CHECK_EQ_int(t.minute, 59);
    CHECK(!t.dst);
    // 2026-03-29T01:00:00Z = 03:00:00 CEST（跳过 02:xx）
    t = tz.ToLocal(1774746000);
    CHECK_EQ_int(t.hour, 3);
    CHECK_EQ_int(t.minute, 0);
    CHECK(t.dst);
    // 2026-10-25T00:59:59Z = 02:59:59 CEST（回拨前一刻）
    t = tz.ToLocal(1792889999);
    CHECK_EQ_int(t.hour, 2);
    CHECK_EQ_int(t.minute, 59);
    CHECK(t.dst);
    // 2026-10-25T01:00:00Z = 02:00:00 CET（02:xx 重现）
    t = tz.ToLocal(1792890000);
    CHECK_EQ_int(t.hour, 2);
    CHECK_EQ_int(t.minute, 0);
    CHECK(!t.dst);
    // 2025 年切换日（3/30）：01:00Z → 03:00 CEST
    t = tz.ToLocal(1743296400);
    CHECK_EQ_int(t.hour, 3);
    CHECK(t.dst);
    // 盛夏/隆冬常态
    t = tz.ToLocal(kEpoch2026Jul1Noon);
    CHECK_EQ_int(t.hour, 14);
    CHECK(t.dst);
    t = tz.ToLocal(kEpoch2026);
    CHECK_EQ_int(t.hour, 1);
    CHECK(!t.dst);
}

void TestPosixTzSouthernHemisphere() {
    // 悉尼 AEST-10AEDT,M10.1.0,M4.1.0/3：DST 跨年份（南半球夏季）。
    PosixTz tz = MustParse("AEST-10AEDT,M10.1.0,M4.1.0/3");
    // 2026-01-10T00:00Z → 11:00 AEDT（DST 生效中）
    PosixTz::LocalTime t = tz.ToLocal(kEpoch2026 + 9 * 86400);
    CHECK_EQ_int(t.hour, 11);
    CHECK(t.dst);
    // 2026-07-01T00:00Z → 10:00 AEST
    t = tz.ToLocal(kEpoch2026Jul1Noon - 12 * 3600);
    CHECK_EQ_int(t.hour, 10);
    CHECK(!t.dst);
    // 2026 结束切换：4/5（首周日）当地 03:00 AEDT = 04-04T16:00Z
    t = tz.ToLocal(1775318399);
    CHECK_EQ_int(t.hour, 2);
    CHECK_EQ_int(t.minute, 59);
    CHECK(t.dst);
    t = tz.ToLocal(1775318400);
    CHECK_EQ_int(t.hour, 2);
    CHECK_EQ_int(t.minute, 0);
    CHECK(!t.dst);
    // 2026 开始切换：10/4（首周日）当地标准 02:00 = 10-03T16:00Z
    t = tz.ToLocal(1791043199);
    CHECK_EQ_int(t.hour, 1);
    CHECK_EQ_int(t.minute, 59);
    CHECK(!t.dst);
    t = tz.ToLocal(1791043200);
    CHECK_EQ_int(t.hour, 3);
    CHECK_EQ_int(t.minute, 0);
    CHECK(t.dst);
}

void TestPosixTzDateLine() {
    // 日期变更线两侧：+14 与 -11（跨年/跨日）
    PosixTz tz = MustParse("<+14>-14");
    PosixTz::LocalTime t = tz.ToLocal(kEpoch2026);
    CHECK_EQ_int(t.year, 2026);
    CHECK_EQ_int(t.month, 1);
    CHECK_EQ_int(t.day, 1);
    CHECK_EQ_int(t.hour, 14);

    tz = MustParse("XXX11");  // 尼乌埃 -11
    t = tz.ToLocal(kEpoch2026);
    CHECK_EQ_int(t.year, 2025);
    CHECK_EQ_int(t.month, 12);
    CHECK_EQ_int(t.day, 31);
    CHECK_EQ_int(t.hour, 13);

    // 奥克兰 NZST-12NZDT,M9.5.0,M4.1.0/3：2026-01-01T00:00Z → 13:00 NZDT
    tz = MustParse("NZST-12NZDT,M9.5.0,M4.1.0/3");
    t = tz.ToLocal(kEpoch2026);
    CHECK_EQ_int(t.hour, 13);
    CHECK_EQ_int(t.day, 1);
    CHECK(t.dst);
}

void TestPosixTzJulianAndDayOfYearRules() {
    // Jn（不计闰日）与 n（计闰日）的差异：2028 闰年
    PosixTz tz = MustParse("XXX-1YYY,J60,J300");
    // 2028-02-28T02:00 当地标准 = 01:00Z：J60=3/1，尚未切换
    PosixTz::LocalTime t = tz.ToLocal(1835395200 - 3600);  // 2028-02-28T01:00Z
    CHECK(!t.dst);
    // 2028-03-01T01:00Z = 当地 02:00 → J60（闰年跳过 2/29）切换生效
    t = tz.ToLocal(1835481600 + 3600);  // 2028-03-01T01:00Z
    CHECK(t.dst);

    tz = MustParse("XXX-1YYY,59,300");
    // 闰年 n59 = 2/29：2028-02-29T01:00Z = 当地 02:00 → 切换生效
    t = tz.ToLocal(1835395200 + 3600);  // 2028-02-29T01:00Z
    CHECK(t.dst);
    CHECK_EQ_int(t.month, 2);
    CHECK_EQ_int(t.day, 29);
    // 前一天（2/28 当地 02:00）尚未切换
    t = tz.ToLocal(1835395200 - 3600);
    CHECK(!t.dst);

    // 非闰年 n 规则：2026-03-01T07:00Z（当地 EST 02:00）→ 03:00 EDT
    tz = MustParse("EST5EDT,59,304");
    t = tz.ToLocal(1772348399);
    CHECK_EQ_int(t.hour, 1);
    CHECK(!t.dst);
    t = tz.ToLocal(1772348400);
    CHECK_EQ_int(t.hour, 3);
    CHECK(t.dst);
    // J 规则同语义：J75 = 3/16（非闰年）
    tz = MustParse("EST5EDT,J75,J305/2");
    t = tz.ToLocal(1773644400);  // 2026-03-16T07:00Z
    CHECK_EQ_int(t.hour, 3);
    CHECK(t.dst);
    // 切换时刻可超 24h：/26 = 次日 02:00（以色列式规则）
    tz = MustParse("IST-2IDT,M3.4.4/26,M10.5.0");
    // 2026-03-26（周四）26:00 = 03-27T02:00 当地 = 03-27T00:00Z
    t = tz.ToLocal(1774569599);  // 03-26T23:59:59Z
    CHECK(!t.dst);
    t = tz.ToLocal(1774569600);  // 03-27T00:00Z
    CHECK(t.dst);
}

void TestCityTableAndMatching() {
    CHECK(rlcd_ui::kWorldCityCount >= 30);
    // 中英与别名匹配
    const WorldCity* c = rlcd_ui::FindCity("北京");
    CHECK(c != nullptr);
    if (c) CHECK_EQ_str(c->zh, "北京");
    CHECK(rlcd_ui::FindCity("beijing") != nullptr);
    CHECK(rlcd_ui::FindCity("BEIJING") != nullptr);
    CHECK(rlcd_ui::FindCity("New York") != nullptr);
    CHECK(rlcd_ui::FindCity("newyork") != nullptr);   // 忽略空格
    CHECK(rlcd_ui::FindCity("new-york") != nullptr);  // 忽略连字符
    CHECK(rlcd_ui::FindCity("纽约") != nullptr);
    CHECK(rlcd_ui::FindCity("东京") != nullptr);
    CHECK(rlcd_ui::FindCity("新德里") != nullptr);
    CHECK(rlcd_ui::FindCity("德里") != nullptr);      // 别名
    CHECK(rlcd_ui::FindCity("柏林") != nullptr);
    CHECK(rlcd_ui::FindCity("  巴黎  ") != nullptr);  // 去首尾空白
    CHECK(rlcd_ui::FindCity("亚特兰蒂斯") == nullptr);
    CHECK(rlcd_ui::FindCity("") == nullptr);

    // 候选清单：包含匹配优先
    std::string cand = rlcd_ui::CityCandidates("ber");
    CHECK(cand.find("柏林") != std::string::npos);
    // 无包含关系时给全表（至少含默认三城）
    cand = rlcd_ui::CityCandidates("zzz");
    CHECK(cand.find("北京") != std::string::npos);
    CHECK(cand.find("柏林") != std::string::npos);
}

void TestProjection() {
    rlcd_ui::MapPoint p = rlcd_ui::ProjectLatLon(0.0f, 0.0f);
    CHECK_EQ_int(p.x, 200);
    CHECK_EQ_int(p.y, 94);  // (85-0)*10/9 = 94.44 → 94
    p = rlcd_ui::ProjectLatLon(85.0f, -180.0f);
    CHECK_EQ_int(p.x, 0);
    CHECK_EQ_int(p.y, 0);
    p = rlcd_ui::ProjectLatLon(-59.0f, 180.0f);
    CHECK_EQ_int(p.x, 399);  // 400 钳到画布内
    CHECK_EQ_int(p.y, 159);  // 160 钳到画布内
    // 柏林 (52.52, 13.40) → (215, 36)；北京 (39.90, 116.41) → (329, 50)
    p = rlcd_ui::ProjectLatLon(52.52f, 13.40f);
    CHECK_EQ_int(p.x, 215);
    CHECK_EQ_int(p.y, 36);
    p = rlcd_ui::ProjectLatLon(39.90f, 116.41f);
    CHECK_EQ_int(p.x, 329);
    CHECK_EQ_int(p.y, 50);
    // 越界纬度钳制（不崩、不出画布）
    p = rlcd_ui::ProjectLatLon(90.0f, 0.0f);
    CHECK(p.y >= 0 && p.y < rlcd_ui::kMapHeight);
    p = rlcd_ui::ProjectLatLon(-90.0f, 0.0f);
    CHECK(p.y >= 0 && p.y < rlcd_ui::kMapHeight);
}

void TestWorldClockModelDefaultsAndPersistence() {
    FakeSettings store;
    WorldClockModel model(&store);
    model.Reload();
    CHECK_EQ_str(model.city(0)->zh, "北京");
    CHECK_EQ_str(model.city(1)->zh, "新德里");
    CHECK_EQ_str(model.city(2)->zh, "柏林");

    std::string err;
    CHECK(model.SetCities("东京", "纽约", "巴黎", &err));
    // NVS 契约：ns=ui，key=clock.city1..3，值=规范中文名
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "clock.city1")].c_str(), "东京");
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "clock.city2")].c_str(), "纽约");
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "clock.city3")].c_str(), "巴黎");
    // 重建模型读回（掉电保持语义）
    WorldClockModel reloaded(&store);
    reloaded.Reload();
    CHECK_EQ_str(reloaded.city(0)->zh, "东京");
    CHECK_EQ_str(reloaded.city(1)->en, "New York");
    CHECK_EQ_str(reloaded.city(2)->zh, "巴黎");

    // 未知城市：整体拒绝 + 候选清单，存储不被污染
    CHECK(!model.SetCities("东京", "亚特兰蒂斯", "巴黎", &err));
    CHECK(err.find("亚特兰蒂斯") != std::string::npos);
    CHECK(err.find("候选") != std::string::npos || err.find("可用") != std::string::npos);
    CHECK_EQ_str(store.strings[FakeSettings::Key("ui", "clock.city2")].c_str(), "纽约");

    // 存储里残留未知名字 → Reload 回退缺省（不崩）
    store.strings[FakeSettings::Key("ui", "clock.city1")] = "不存在城";
    WorldClockModel fallback(&store);
    fallback.Reload();
    CHECK_EQ_str(fallback.city(0)->zh, "北京");
    CHECK_EQ_str(fallback.city(1)->zh, "纽约");  // 其余槽位正常读回

    // 无 store：安全降级
    WorldClockModel bare(nullptr);
    bare.Reload();
    CHECK_EQ_str(bare.city(0)->zh, "北京");
    CHECK(!bare.SetCities("东京", "东京", "东京", &err));
}

void TestWorldClockModelParseCityArgs() {
    std::string out[3];
    std::string err;
    CHECK(WorldClockModel::ParseCityArgs("东京 纽约 巴黎", out, &err));
    CHECK_EQ_str(out[0].c_str(), "东京");
    CHECK_EQ_str(out[1].c_str(), "纽约");
    CHECK_EQ_str(out[2].c_str(), "巴黎");
    // 多词英文名：贪心最长匹配
    CHECK(WorldClockModel::ParseCityArgs("北京 New York 柏林", out, &err));
    CHECK_EQ_str(out[0].c_str(), "北京");
    CHECK_EQ_str(out[1].c_str(), "New York");
    CHECK_EQ_str(out[2].c_str(), "柏林");
    // 数量不足/过多（无法归并）报错
    CHECK(!WorldClockModel::ParseCityArgs("东京 巴黎", out, &err));
    CHECK(!WorldClockModel::ParseCityArgs("", out, &err));
    CHECK(!WorldClockModel::ParseCityArgs("东京 纽约 巴黎 柏林", out, &err));
}

void TestWorldClockModelCityTimeAndTick() {
    // 城市本地时间：德里半小时区 + 柏林 DST
    const WorldCity* delhi = rlcd_ui::FindCity("新德里");
    CHECK(delhi != nullptr);
    PosixTz::LocalTime t = WorldClockModel::CityLocalTime(*delhi, kEpoch2026Jul1Noon);
    CHECK_EQ_int(t.hour, 17);
    CHECK_EQ_int(t.minute, 30);
    const WorldCity* berlin = rlcd_ui::FindCity("柏林");
    t = WorldClockModel::CityLocalTime(*berlin, kEpoch2026Jul1Noon);
    CHECK_EQ_int(t.hour, 14);
    CHECK(t.dst);

    // 每分钟 tick：+59s 文案不变，+60s 分钟进位
    const WorldCity* beijing = rlcd_ui::FindCity("北京");
    int64_t base = kEpoch2026Jul1Noon;  // 北京 20:00
    CHECK_EQ_str(WorldClockModel::FormatTime(
                     WorldClockModel::CityLocalTime(*beijing, base)).c_str(), "20:00");
    CHECK_EQ_str(WorldClockModel::FormatTime(
                     WorldClockModel::CityLocalTime(*beijing, base + 59)).c_str(), "20:00");
    CHECK_EQ_str(WorldClockModel::FormatTime(
                     WorldClockModel::CityLocalTime(*beijing, base + 60)).c_str(), "20:01");

    // 跨日：北京先跨日，柏林仍是前一天（日期行独立变化；R2 英文星期缩写）
    int64_t midnight = kEpoch2026Jul1Noon + 4 * 3600;  // 16:00Z = 北京 00:00(7/2)
    t = WorldClockModel::CityLocalTime(*beijing, midnight);
    CHECK_EQ_int(t.day, 2);
    CHECK_EQ_str(WorldClockModel::FormatDate(t).c_str(), "07-02 Thu");
    t = WorldClockModel::CityLocalTime(*berlin, midnight);
    CHECK_EQ_int(t.day, 1);
    CHECK_EQ_str(WorldClockModel::FormatDate(t).c_str(), "07-01 Wed");
    CHECK_EQ_str(WorldClockModel::FormatTime(t).c_str(), "18:00");
}

// ==================== 15b. 昼夜晨昏线 + 日出日落 + UTC 行（工单 45） ====================
//
// 断言接缝：ComputeDayNight / NightLevelAt* / ComposeNightPixel / CitySunInfoFor /
// Format*（worldclock_model 纯函数）。期望值来自独立事实源：
// - 昼夜分级用例按几何定义手工推算（赤道 δ≈0 时天顶角 z = |经度差|），时刻锚
//   定 2026-03-20T12:00Z（春分前 2.77h：δ≈−0.05°，subsolar≈+1.8°，均由
//   astral 参考值独立推得，见 solar_position_test）；
// - 抖动合成用例用合成 DayNightState（δ=0, subsolar=0），密度契约 16/10/4、
//   0/1/1 白点每 4×4 块 = 头文件文档常量；
// - 日出日落/昼长对 astral 3.2 机械转录值（±3 分钟，源见 gen_solar_reference.py）。

void TestWorldClockDayNightLevels() {
    // 2026-03-20T12:00:00Z（春分 14:46 UTC 前 2.77h）
    const int64_t kMar20Noon = 1774008000;
    const rlcd_ui::DayNightState st = rlcd_ui::ComputeDayNight(kMar20Noon);
    // 太阳位置接线：δ≈−0.05°（春分前，趋近 0）、subsolar≈+1.8°（EoT≈−7.3 分）
    CHECK(std::fabs(st.declination_deg) < 0.1);
    CHECK(std::fabs(st.subsolar_lon_deg - 1.8) < 0.3);

    // 赤道带分级（z = |lon − subsolar|，边界 90.833/96）：
    //   day 边界 lon ≈ 1.8−90.833 = −89.0；night 边界 ≈ 1.8−96 = −94.2
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(0, 0, st), 0);      // 几内亚湾正午侧
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(0, -80, st), 0);    // 白天（余量 9°）
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(0, -91.5f, st), 1); // 晨昏带（余量 2.5°）
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(0, -100, st), 2);   // 夜（余量 5.8°）
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(0, 180, st), 2);    // 对日点=深夜
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(0, 90, st), 0);     // 东侧仍白天（H=88.2）
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(0, 95, st), 1);     // 东侧晨昏带
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(0, 100, st), 2);    // 东侧夜

    // 像素级 = 经纬级（同一投影反算；像素中心 lon=(x+0.5)*0.9−180, lat=85−(y+0.5)*0.9）
    // x=200 → lon_c 0.45（day）；x=105 → −85.05（day）；x=97 → −92.25（twilight）；
    // x=90 → −98.55（night）；x=0 → −179.55（night，H=+178.6）
    CHECK_EQ_int(rlcd_ui::NightLevelAtPixel(200, 94, st), 0);
    CHECK_EQ_int(rlcd_ui::NightLevelAtPixel(105, 94, st), 0);
    CHECK_EQ_int(rlcd_ui::NightLevelAtPixel(97, 94, st), 1);
    CHECK_EQ_int(rlcd_ui::NightLevelAtPixel(90, 94, st), 2);
    CHECK_EQ_int(rlcd_ui::NightLevelAtPixel(0, 94, st), 2);
    // 越界钳位不崩（画布外坐标 = 边缘同级）
    CHECK_EQ_int(rlcd_ui::NightLevelAtPixel(-5, 94, st), rlcd_ui::NightLevelAtPixel(0, 94, st));
    CHECK_EQ_int(rlcd_ui::NightLevelAtPixel(500, 94, st), rlcd_ui::NightLevelAtPixel(399, 94, st));

    // 至点合成态（δ=±23.44，subsolar=0）：弯曲晨昏线 + 极区行为
    rlcd_ui::DayNightState sol;
    sol.declination_deg = 23.44;
    sol.subsolar_lon_deg = 0;
    // 夏至 70N：全天太阳不落（极昼界 ≈65.7N）——对日点（lon 180）也是白天
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(70, 180, sol), 0);
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(70, 0, sol), 0);
    // 中纬夜侧照常夜
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(40, 180, sol), 2);
    sol.declination_deg = -23.44;
    // 冬至 70N 正午：z≈93.4 → 民用晨昏（全天不亮也不全黑，正确降级）
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(70, 0, sol), 1);
    // 冬至 78N 正午：z≈101.7 → 夜
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(78, 0, sol), 2);
    // 冬至南极圈内正午 = 极昼
    CHECK_EQ_int(rlcd_ui::NightLevelAtLatLon(-70, 0, sol), 0);
}

void TestWorldClockNightDitherCompose() {
    // 合成态：δ=0、subsolar=0 → 夜边界 lon ±90.833、晨昏带至 ±96（手推几何）
    rlcd_ui::DayNightState st;
    st.declination_deg = 0;
    st.subsolar_lon_deg = 0;

    // 4×4 对齐块统计（Bayer 完整周期，密度契约与对齐无关但对齐可精确计数）
    auto count_white = [&](int x0, int y0, uint16_t base) {
        int n = 0;
        for (int y = y0; y < y0 + 4; ++y) {
            for (int x = x0; x < x0 + 4; ++x) {
                if (rlcd_ui::ComposeNightPixel(x, y, base, st) == 0xFFFF) ++n;
            }
        }
        return n;
    };
    // 块位置（像素中心 lon_c = (x+0.5)*0.9−180；Bayer 4×4 周期性 → 任意 4 连续
    // 行列窗口密度计数恒定）：
    //   x=200..203 → lon ≈ 0.45..3.15 白天；x=94..97 → −94.95..−92.25 晨昏；
    //   x=84..87 → −103.95..−101.25 夜
    CHECK_EQ_int(count_white(200, 92, 0xFFFF), 16);  // 白天陆地=原样全白
    CHECK_EQ_int(count_white(200, 92, 0x0000), 0);   // 白天海洋=原样全黑
    CHECK_EQ_int(count_white(94, 92, 0xFFFF), 10);   // 晨昏陆地=10/16 点状
    CHECK_EQ_int(count_white(94, 92, 0x0000), 1);    // 晨昏海洋=1/16 稀疏点
    CHECK_EQ_int(count_white(84, 92, 0xFFFF), 4);    // 夜陆地=4/16 稀疏点
    CHECK_EQ_int(count_white(84, 92, 0x0000), 1);    // 夜海洋=1/16 稀疏点

    // 输出仅两值（1-bit 阈值管线契约）+ 确定性（同输入逐字节同输出）
    for (int y = 88; y < 100; ++y) {
        for (int x = 80; x < 210; ++x) {
            const uint16_t base = ((x * 7 + y * 13) % 2) ? 0xFFFF : 0x0000;
            const uint16_t p1 = rlcd_ui::ComposeNightPixel(x, y, base, st);
            const uint16_t p2 = rlcd_ui::ComposeNightPixel(x, y, base, st);
            CHECK(p1 == p2 && (p1 == 0x0000 || p1 == 0xFFFF));
        }
    }
}

void TestWorldClockComposeNightMap() {
    // 全图合成：确定性（同帧两次逐字节一致）+ 标点静区 + 与逐像素口径一致
    rlcd_ui::DayNightState st;
    st.declination_deg = 0;
    st.subsolar_lon_deg = 0;

    // 合成 base：西半（x<200）全白陆、东半全黑海（构造昼夜两侧都非平凡）
    static uint8_t base[rlcd_ui::kMapWidth * rlcd_ui::kMapHeight * 2];
    for (int y = 0; y < rlcd_ui::kMapHeight; ++y) {
        for (int x = 0; x < rlcd_ui::kMapWidth; ++x) {
            const uint16_t v = (x < 200) ? 0xFFFF : 0x0000;
            base[(y * rlcd_ui::kMapWidth + x) * 2] = static_cast<uint8_t>(v & 0xFF);
            base[(y * rlcd_ui::kMapWidth + x) * 2 + 1] = static_cast<uint8_t>(v >> 8);
        }
    }
    static uint8_t out1[sizeof(base)];
    static uint8_t out2[sizeof(base)];
    rlcd_ui::MapPoint markers[2] = {{60, 94}, {300, 60}};
    rlcd_ui::ComposeNightMap(st, base, out1, rlcd_ui::kMapWidth * 2, markers, 2, 6);
    rlcd_ui::ComposeNightMap(st, base, out2, rlcd_ui::kMapWidth * 2, markers, 2, 6);
    CHECK(std::memcmp(out1, out2, sizeof(out1)) == 0);  // 同帧逐字节一致

    // 与逐像素口径一致（静区外）
    auto px = [](const uint8_t* buf, int x, int y) {
        const size_t i = (static_cast<size_t>(y) * rlcd_ui::kMapWidth + x) * 2;
        return static_cast<uint16_t>(buf[i] | (buf[i + 1] << 8));
    };
    for (int y = 40; y < 140; y += 7) {
        for (int x = 0; x < rlcd_ui::kMapWidth; x += 11) {
            const bool in_quiet =
                ((x - 60) * (x - 60) + (y - 94) * (y - 94) <= 36) ||
                ((x - 300) * (x - 300) + (y - 60) * (y - 60) <= 36);
            if (in_quiet) {
                CHECK_EQ_int(px(out1, x, y), px(base, x, y));  // 静区=base 原样
            } else {
                CHECK_EQ_int(px(out1, x, y),
                             rlcd_ui::ComposeNightPixel(x, y, px(base, x, y), st));
            }
        }
    }
    // stride 参数生效（out_stride > 图宽时逐行偏移正确）
    static uint8_t out_s[sizeof(base) + 64 * rlcd_ui::kMapHeight];
    rlcd_ui::ComposeNightMap(st, base, out_s, rlcd_ui::kMapWidth * 2 + 64,
                             markers, 2, 6);
    for (int y = 0; y < rlcd_ui::kMapHeight; ++y) {
        CHECK(std::memcmp(out_s + y * (rlcd_ui::kMapWidth * 2 + 64),
                          out1 + y * rlcd_ui::kMapWidth * 2,
                          rlcd_ui::kMapWidth * 2) == 0);
    }
}

void TestWorldClockCitySunInfo() {
    // 参考值 = astral 3.2 机械转录（tools/gen_solar_reference.py；±3 分钟）
    struct SunCase {
        const char* city;
        int64_t utc_local_noon;  // 当地正午时刻（保证落在目标民用日）
        int sr, ss, len;         // 当地墙钟分钟 / 昼长分钟
    };
    const SunCase cases[] = {
        {"北京", 1782014400, 286, 1186, 899},      // 2026-06-21（夏至）
        {"伦敦", 1797854400, 484, 953, 468},       // 2026-12-21（冬至 GMT）
        {"纽约", 1774022400, 419, 1147, 728},      // 2026-03-20（春分 EDT）
        {"悉尼", 1782007200, 420, 1013, 593},      // 2026-06-21（南半球冬 AEST）
        {"新德里", 1782887400, 327, 1162, 835},    // 2026-07-01（半小时时区）
        {"柏林", 1782900000, 288, 1292, 1004},     // 2026-07-01（CEST）
    };
    for (const auto& c : cases) {
        const WorldCity* city = rlcd_ui::FindCity(c.city);
        CHECK(city != nullptr);
        if (city == nullptr) continue;
        const rlcd_ui::CitySunInfo info = WorldClockModel::CitySunInfoFor(*city, c.utc_local_noon);
        CHECK(info.valid);
        CHECK(!info.polar_day && !info.polar_night);
        CHECK(std::abs(info.sunrise_minute - c.sr) <= 3);
        CHECK(std::abs(info.sunset_minute - c.ss) <= 3);
        CHECK(std::abs(info.day_length_minute - c.len) <= 3);
    }

    // 格式化（R2 英文化/图标化：模型出纯数字+英文兜底，图标在视图层）
    {
        const WorldCity* beijing = rlcd_ui::FindCity("北京");
        const rlcd_ui::CitySunInfo info = WorldClockModel::CitySunInfoFor(*beijing, 1782014400);
        CHECK_EQ_str(WorldClockModel::FormatSunrise(info).c_str(), "04:46");
        CHECK_EQ_str(WorldClockModel::FormatSunset(info).c_str(), "19:46");
        CHECK_EQ_str(WorldClockModel::FormatSunSpan(info).c_str(), "");
        // 昼长 = 2×H0/15 取整到分（899.5±1 → 900）；astral len_min=899 差值在
        // 上方 ±3 分钟容差内已独立验证，此处只锁格式化行为。
        CHECK_EQ_str(WorldClockModel::FormatDayLength(info).c_str(), "15:00");
    }
    {
        // 合成极区城市（城市表无极地城市，纯函数面直接构造）：斯瓦尔巴 78.22N
        const WorldCity polar_n{"极地", "Polar", "", 78.22f, 15.63f,
                                "CET-1CEST,M3.5.0,M10.5.0/3"};
        const rlcd_ui::CitySunInfo mid =
            WorldClockModel::CitySunInfoFor(polar_n, 1782036000);  // 夏至当地正午
        CHECK(mid.valid && mid.polar_day);
        CHECK_EQ_str(WorldClockModel::FormatSunSpan(mid).c_str(), "POLAR DAY");
        CHECK_EQ_str(WorldClockModel::FormatSunrise(mid).c_str(), "");
        CHECK_EQ_str(WorldClockModel::FormatDayLength(mid).c_str(), "24:00");
        const rlcd_ui::CitySunInfo win =
            WorldClockModel::CitySunInfoFor(polar_n, 1797850800);  // 冬至当地正午
        CHECK(win.valid && win.polar_night);
        CHECK_EQ_str(WorldClockModel::FormatSunSpan(win).c_str(), "POLAR NIGHT");
        CHECK_EQ_str(WorldClockModel::FormatDayLength(win).c_str(), "00:00");
    }
    {
        rlcd_ui::CitySunInfo bad;  // valid=false
        CHECK_EQ_str(WorldClockModel::FormatSunrise(bad).c_str(), "");
        CHECK_EQ_str(WorldClockModel::FormatSunSpan(bad).c_str(), "--");
        CHECK_EQ_str(WorldClockModel::FormatDayLength(bad).c_str(), "--");
    }
}

void TestWorldClockUtcLineAndDateRow() {
    // UTC 行（R2 英文星期）：2026-07-01T12:00Z → "12:00 07-01 Wed"
    CHECK_EQ_str(WorldClockModel::FormatUtcLine(kEpoch2026Jul1Noon).c_str(),
                 "12:00 07-01 Wed");
    // 跨日/跨年边界
    CHECK_EQ_str(WorldClockModel::FormatUtcLine(kEpoch2026).c_str(),
                 "00:00 01-01 Thu");
    CHECK_EQ_str(WorldClockModel::FormatUtcLine(kEpoch2026 - 1).c_str(),
                 "23:59 12-31 Wed");

    // 日期变更线两侧城市行（悉尼 vs 洛杉矶）：2026-07-01T23:00Z
    const int64_t late_utc = kEpoch2026Jul1Noon + 11 * 3600;
    const WorldCity* sydney = rlcd_ui::FindCity("悉尼");
    const WorldCity* la = rlcd_ui::FindCity("洛杉矶");
    CHECK(sydney != nullptr && la != nullptr);
    PosixTz::LocalTime t = WorldClockModel::CityLocalTime(*sydney, late_utc);
    CHECK_EQ_str(WorldClockModel::FormatDate(t).c_str(), "07-02 Thu");  // 悉尼已跨日
    CHECK_EQ_str(WorldClockModel::FormatTime(t).c_str(), "09:00");
    CHECK(!t.dst);  // 7 月悉尼 = AEST 无 DST
    t = WorldClockModel::CityLocalTime(*la, late_utc);
    CHECK_EQ_str(WorldClockModel::FormatDate(t).c_str(), "07-01 Wed");  // LA 仍前一天
    CHECK_EQ_str(WorldClockModel::FormatTime(t).c_str(), "16:00");
    CHECK(t.dst);  // 7 月 LA = PDT

    // 南半球 DST 标记：2026-01-10 悉尼 = AEDT（夏令生效）
    t = WorldClockModel::CityLocalTime(*sydney, kEpoch2026 + 9 * 86400);
    CHECK(t.dst);
    CHECK_EQ_str(WorldClockModel::FormatDate(t).c_str(), "01-10 Sat");
}

// ==================== 16. OTA server_time UTC 语义（工单 22） ====================
//
// 断言接缝：ota_server_time::ToUtcTimeval（main/ota_server_time.h，设备与宿主
// 同一事实来源）。契约：settimeofday 的值恒为 UTC epoch，服务端 timezone_offset
// 一律不得计入（显示时区走 TZ 环境变量统一入口 timezone_config.h，经
// localtime_r/PosixTz 应用；计入 offset = 时区加两遍 = NTP 失败时 +offset 跳变）。
// 期望值来自独立事实源：kEpoch2026Jul1Noon/kEpoch2026（§15 手工核对的 UTC 时刻）
// + 各时区法定偏移手工推算，不复算实现。

void TestOtaServerTimeUtcSemantics() {
    using ota_server_time::ToUtcTimeval;
    struct timeval tv;

    // 用例 1（+8 时区）：服务器发 2026-07-01T12:00:00.123Z + offset=480（CST）。
    // 系统时钟必须得到 UTC 秒/微秒，不得是 12:00Z+8h。
    constexpr int64_t kTsMs = kEpoch2026Jul1Noon * 1000 + 123;
    CHECK(ToUtcTimeval(kTsMs, 480, &tv));
    CHECK_EQ_int(tv.tv_sec, kEpoch2026Jul1Noon);
    CHECK_EQ_int(tv.tv_usec, 123000);
    // 显示链路自洽：TZ=CST-8 下该 UTC 秒 → 北京 20:00（若 offset 被计入则 04:00 次日）
    PosixTz::LocalTime t = MustParse("CST-8").ToLocal(tv.tv_sec);
    CHECK_EQ_int(t.hour, 20);
    CHECK_EQ_int(t.day, 1);

    // 用例 2（负时区）：offset=-300（美东 EST）。2026-01-01T00:00:00.000Z
    // → 系统时钟仍为 UTC；EST5EDT 显示 2025-12-31 19:00（若 offset 被计入则 14:00）
    CHECK(ToUtcTimeval(kEpoch2026 * 1000, -300, &tv));
    CHECK_EQ_int(tv.tv_sec, kEpoch2026);
    CHECK_EQ_int(tv.tv_usec, 0);
    t = MustParse("EST5EDT").ToLocal(tv.tv_sec);
    CHECK_EQ_int(t.year, 2025);
    CHECK_EQ_int(t.month, 12);
    CHECK_EQ_int(t.day, 31);
    CHECK_EQ_int(t.hour, 19);

    // 用例 3（DST 时区）：offset=120（柏林夏令 CEST）。2026-07-01T12:00Z
    // → UTC 不变；CET-1CEST 显示 14:00 CEST（若 offset 被计入则 16:00，两遍 DST）
    CHECK(ToUtcTimeval(kTsMs, 120, &tv));
    CHECK_EQ_int(tv.tv_sec, kEpoch2026Jul1Noon);
    t = MustParse("CET-1CEST,M3.5.0,M10.5.0/3").ToLocal(tv.tv_sec);
    CHECK_EQ_int(t.hour, 14);
    CHECK(t.dst);

    // 用例 4：offset 缺省（服务器未发 timezone_offset）行为与 offset=0 一致
    CHECK(ToUtcTimeval(kTsMs, 0, &tv));
    CHECK_EQ_int(tv.tv_sec, kEpoch2026Jul1Noon);

    // 用例 5：毫秒余数进 usec；非法入参拒绝且不写 out
    CHECK(ToUtcTimeval(1782907200999, 480, &tv));
    CHECK_EQ_int(tv.tv_usec, 999000);
    CHECK(!ToUtcTimeval(-1, 480, &tv));
    CHECK(!ToUtcTimeval(kTsMs, 480, nullptr));
}

// ============== 17. 天气模型（工单 12，工单 58 迁移 v1）：图标 / 降级 / 文案 / 解析 ==============
//
// 断言接缝（weather_model.h 纯函数，页面/模拟器/设备同源；期望值独立于实现：
// 官方天气现象代码表 dev.qweather.com/docs/api/weather/weather-conditions/ +
// v1 三端点文档响应示例 + spec 用户故事 17-21 + 工单验收清单归并规则）：
// - WeatherIconFromCode/Text：现象代码/文案 → 6 类点阵图标（雷阵雨→雨、
//   雨夹雪→雪、霾/沙尘→雾、未知→阴兜底；范围式映射兼容官方新增代码；
//   工单 58 三查②：v1 condition.code 与 v7 icon 同一码表，本节断言零修改）；
// - WindDirCnFromCompass：v1 16 方位代码 → 中文八向（工单 58 新增）；
// - ClassifyWeatherStatus：降级状态机（未配置引导 / 获取中 / 新鲜 / 缓存过期）；
// - Format*：缺字段 "--" 占位、极值温度、缓存前缀、年龄边界；
// - Parse*（v1）：固定样例（qweather_fixtures.h，官方文档形态手工构造）端到端
//   解析 + problem+json 错误 body/非法 JSON 拒绝 + v7 信封交叉拒绝（内联最小
//   形态——v7 样例与参照解析器已随工单 59 退役，等价性验证结论归档
//   evidence/t58/round1/parallel_verification.md）；
// - ParseWeatherCurrent 归因透传（工单 59，R4 口径：metadata.attributions 逗号
//   拼接全量透传，仅作显示门控——屏上静态 "By QWeather" 文案与门控渲染断言在
//   sim §21.9/§21 home 段，条款偏差用户裁决落档票 59 Comments）；
// - TestQWeatherV1DisplayContract：v1 解析结果 → 展示层绝对期望值（温度/风/
//   指标格/预报带/折线点集——历史等价断言 v1 侧移植，期望值=v7 时代同场景值）。

void TestWeatherIconFromCode() {
    using rlcd_ui::WeatherIcon;
    using rlcd_ui::WeatherIconFromCode;
    // 晴 / 多云系 / 阴
    CHECK(WeatherIconFromCode(100) == WeatherIcon::kClear);
    CHECK(WeatherIconFromCode(101) == WeatherIcon::kPartly);
    CHECK(WeatherIconFromCode(102) == WeatherIcon::kPartly);
    CHECK(WeatherIconFromCode(103) == WeatherIcon::kPartly);
    CHECK(WeatherIconFromCode(104) == WeatherIcon::kOvercast);
    // 雨系全表：阵雨/强阵雨/雷阵雨/强雷阵雨/冰雹/小雨..特大暴雨/冻雨/过渡段/雨
    for (int code : {300, 301, 302, 303, 304, 305, 306, 307, 308, 309, 310, 311,
                     312, 313, 314, 315, 316, 317, 318, 399}) {
        CHECK(WeatherIconFromCode(code) == WeatherIcon::kRain);
    }
    // 雪系全表：小雪..暴雪/雨夹雪/雨雪天气/阵雨夹雪/阵雪/过渡段/雪
    for (int code : {400, 401, 402, 403, 404, 405, 406, 407, 408, 409, 410, 499}) {
        CHECK(WeatherIconFromCode(code) == WeatherIcon::kSnow);
    }
    // 雾系全表：薄雾/雾/霾/扬沙/浮尘/沙尘暴/浓雾..特强浓雾/中重度霾/大雾
    for (int code : {500, 501, 502, 503, 504, 507, 508, 509, 510, 511, 512, 513,
                     514, 515}) {
        CHECK(WeatherIconFromCode(code) == WeatherIcon::kFog);
    }
    // 范围式映射：官方未来新增段内代码沿用大类（文档明示代码表会增改）
    CHECK(WeatherIconFromCode(350) == WeatherIcon::kRain);
    CHECK(WeatherIconFromCode(450) == WeatherIcon::kSnow);
    CHECK(WeatherIconFromCode(550) == WeatherIcon::kFog);
    // 热/冷/未知/越界/缺省 → 阴（中性兜底）
    CHECK(WeatherIconFromCode(900) == WeatherIcon::kOvercast);
    CHECK(WeatherIconFromCode(901) == WeatherIcon::kOvercast);
    CHECK(WeatherIconFromCode(999) == WeatherIcon::kOvercast);
    CHECK(WeatherIconFromCode(105) == WeatherIcon::kOvercast);
    CHECK(WeatherIconFromCode(-1) == WeatherIcon::kOvercast);
    CHECK(WeatherIconFromCode(12345) == WeatherIcon::kOvercast);
}

void TestWeatherIconFromText() {
    using rlcd_ui::WeatherIcon;
    using rlcd_ui::WeatherIconFromText;
    CHECK(WeatherIconFromText("晴") == WeatherIcon::kClear);
    CHECK(WeatherIconFromText("多云") == WeatherIcon::kPartly);
    CHECK(WeatherIconFromText("少云") == WeatherIcon::kPartly);
    CHECK(WeatherIconFromText("晴间多云") == WeatherIcon::kPartly);  // 含"晴"但多云优先
    CHECK(WeatherIconFromText("阴") == WeatherIcon::kOvercast);
    // 雨系（雷阵雨归雨——工单验收项）
    CHECK(WeatherIconFromText("雷阵雨") == WeatherIcon::kRain);
    CHECK(WeatherIconFromText("雷阵雨伴有冰雹") == WeatherIcon::kRain);
    CHECK(WeatherIconFromText("小雨") == WeatherIcon::kRain);
    CHECK(WeatherIconFromText("冻雨") == WeatherIcon::kRain);
    CHECK(WeatherIconFromText("毛毛雨/细雨") == WeatherIcon::kRain);
    // 雪系（雨夹雪归雪——工单验收项；含"雪"即雪，优先于"雨"）
    CHECK(WeatherIconFromText("雨夹雪") == WeatherIcon::kSnow);
    CHECK(WeatherIconFromText("雨雪天气") == WeatherIcon::kSnow);
    CHECK(WeatherIconFromText("阵雨夹雪") == WeatherIcon::kSnow);
    CHECK(WeatherIconFromText("小雪") == WeatherIcon::kSnow);
    CHECK(WeatherIconFromText("阵雪") == WeatherIcon::kSnow);
    // 雾系（霾/沙尘归雾）
    CHECK(WeatherIconFromText("雾") == WeatherIcon::kFog);
    CHECK(WeatherIconFromText("浓雾") == WeatherIcon::kFog);
    CHECK(WeatherIconFromText("霾") == WeatherIcon::kFog);
    CHECK(WeatherIconFromText("重度霾") == WeatherIcon::kFog);
    CHECK(WeatherIconFromText("沙尘暴") == WeatherIcon::kFog);
    CHECK(WeatherIconFromText("扬沙") == WeatherIcon::kFog);
    CHECK(WeatherIconFromText("浮尘") == WeatherIcon::kFog);
    // 未知/空 → 阴兜底
    CHECK(WeatherIconFromText("热") == WeatherIcon::kOvercast);
    CHECK(WeatherIconFromText("未知") == WeatherIcon::kOvercast);
    CHECK(WeatherIconFromText("") == WeatherIcon::kOvercast);
    CHECK(WeatherIconFromText(nullptr) == WeatherIcon::kOvercast);
}

void TestWeatherStatusClassify() {
    using rlcd_ui::ClassifyWeatherStatus;
    using rlcd_ui::WeatherStatus;
    // 有数据：新鲜窗口内 kLive（age<0 = 墙钟未同步，不误报缓存）
    CHECK(ClassifyWeatherStatus(true, true, 0) == WeatherStatus::kLive);
    CHECK(ClassifyWeatherStatus(true, true, 35 * 60) == WeatherStatus::kLive);  // 边界=新鲜
    CHECK(ClassifyWeatherStatus(true, true, -1) == WeatherStatus::kLive);
    // 有数据但过期：断网/超时降级 → kStale（照常显示 + 缓存标记）
    CHECK(ClassifyWeatherStatus(true, true, 35 * 60 + 1) == WeatherStatus::kStale);
    CHECK(ClassifyWeatherStatus(true, true, 3 * 3600) == WeatherStatus::kStale);
    // AI 覆盖写入的数据：未配置直连也照常展示（新鲜/过期同样判定）
    CHECK(ClassifyWeatherStatus(true, false, 60) == WeatherStatus::kLive);
    CHECK(ClassifyWeatherStatus(true, false, 99 * 3600) == WeatherStatus::kStale);
    // 无数据：已配置 = 获取中/失败；未配置 = 引导页
    CHECK(ClassifyWeatherStatus(false, true, -1) == WeatherStatus::kNoData);
    CHECK(ClassifyWeatherStatus(false, false, -1) == WeatherStatus::kUnconfigured);
}

void TestWeatherFormatters() {
    using namespace rlcd_ui;
    // 温度：四舍五入取整，极值（工单验收 -9°/40°），负零归一
    CHECK_EQ_str(FormatWeatherTemp(26.4f).c_str(), "26°");
    CHECK_EQ_str(FormatWeatherTemp(26.5f).c_str(), "27°");
    CHECK_EQ_str(FormatWeatherTemp(-9.0f).c_str(), "-9°");
    CHECK_EQ_str(FormatWeatherTemp(40.0f).c_str(), "40°");
    CHECK_EQ_str(FormatWeatherTemp(-0.2f).c_str(), "0°");
    // 湿度 / UV：缺字段 "--"
    CHECK_EQ_str(FormatWeatherHumidity(62).c_str(), "湿度 62%");
    CHECK_EQ_str(FormatWeatherHumidity(100).c_str(), "湿度 100%");
    CHECK_EQ_str(FormatWeatherHumidity(-1).c_str(), "湿度 --");
    CHECK_EQ_str(FormatWeatherUv(5).c_str(), "UV 5");
    CHECK_EQ_str(FormatWeatherUv(0).c_str(), "UV 0");
    CHECK_EQ_str(FormatWeatherUv(-1).c_str(), "UV --");
    // 风：dir 原样拼接（v7 windDir 自带"风"字），单边缺失降级
    CHECK_EQ_str(FormatWeatherWind("东北风", 33.0f).c_str(), "东北风 33km/h");
    CHECK_EQ_str(FormatWeatherWind("东北风", 33.6f).c_str(), "东北风 34km/h");
    CHECK_EQ_str(FormatWeatherWind("东北风", -1.0f).c_str(), "东北风");
    CHECK_EQ_str(FormatWeatherWind("", 12.0f).c_str(), "风速 12km/h");
    CHECK_EQ_str(FormatWeatherWind("", -1.0f).c_str(), "风 --");
    // ---- 更新时间标记（工单 40）：绝对时间方案，替换旧 FormatWeatherAge ----
    // 旧实现 %lld 在真机 nano-printf（CONFIG_LIBC_NEWLIB_NANO_FORMAT）下不支持：
    // 第二个 l 被当无效转换符原样打印、age 值从未输出 → 屏显 "ld分钟前更新"
    //（16px 小写 l ≈ 数字 1，即用户报告的 "1d分钟前更新"）。新方案只用 %d/%02d。
    // 六态：0 分钟 / 59 分钟 / 跨日 / 跨月 / 缓存超 24h / 未同步。
    // 锚点（万年历独立核算）：1796428800 = 2026-12-05T00:00Z（见 sim 13.1 注释），
    // +7d+1.5h → kNow = 2026-12-12T01:30Z = 北京 12-12 09:30；kCst = UTC+8。
    const int64_t kNow = 1797039000;
    const int kCst = 28800;
    // ① 0 分钟（age=0，当天）："更新于 HH:MM"（旧"刚刚更新"并入绝对时间）
    CHECK_EQ_str(FormatWeatherStamp(kNow, kNow, kCst, "09:30").c_str(), "更新于 09:30");
    // 当天新鲜（30 分钟前 = local 09:00，age ≤ 35min）：无缓存前缀
    CHECK_EQ_str(FormatWeatherStamp(kNow - 30 * 60, kNow, kCst, "").c_str(), "更新于 09:00");
    // ② 59 分钟前（local 08:31，age > 35min = stale）：当天 + 缓存前缀
    CHECK_EQ_str(FormatWeatherStamp(kNow - 59 * 60, kNow, kCst, "").c_str(),
                 "缓存 · 更新于 08:31");
    // ③ 跨日（fetched 昨 12-11 23:50，now 今 00:10，age 20min 新鲜）：含日期
    CHECK_EQ_str(FormatWeatherStamp(1797004200, 1797005400, kCst, "").c_str(),
                 "12-11 23:50 更新");
    // ④ 跨月（fetched 11-30 23:50，now 12-01 00:10）
    CHECK_EQ_str(FormatWeatherStamp(1796053800, 1796055000, kCst, "").c_str(),
                 "11-30 23:50 更新");
    // ⑤ 缓存超 24h（48 小时前 = 12-10 09:30）：缓存前缀 + 日期
    CHECK_EQ_str(FormatWeatherStamp(kNow - 48 * 3600, kNow, kCst, "").c_str(),
                 "缓存 · 12-10 09:30 更新");
    // 负偏移时区（UTC-5）跨日：floor-div 负数分支（now local 12-12 00:10）
    CHECK_EQ_str(FormatWeatherStamp(1797051000, 1797052200, -18000, "").c_str(),
                 "12-11 23:50 更新");
    // ⑥ 未同步兜底：fetched 未知 / now 未知 / 时钟回拨 → "<hhmm> 更新"；hhmm 空 → ""
    CHECK_EQ_str(FormatWeatherStamp(0, kNow, kCst, "07:55").c_str(), "07:55 更新");
    CHECK_EQ_str(FormatWeatherStamp(kNow, -1, kCst, "07:55").c_str(), "07:55 更新");
    CHECK_EQ_str(FormatWeatherStamp(kNow, kNow - 60, kCst, "07:55").c_str(), "07:55 更新");
    CHECK_EQ_str(FormatWeatherStamp(0, kNow, kCst, "").c_str(), "");
    CHECK_EQ_str(FormatWeatherStamp(0, kNow, kCst, nullptr).c_str(), "");
    // 预报列星期标签
    CHECK_EQ_str(FormatForecastWeekday(0, 6).c_str(), "今天");
    CHECK_EQ_str(FormatForecastWeekday(1, 0).c_str(), "明天");
    CHECK_EQ_str(FormatForecastWeekday(2, 3).c_str(), "周三");
    CHECK_EQ_str(FormatForecastWeekday(6, 1).c_str(), "周一");
    CHECK_EQ_str(FormatForecastWeekday(-1, 3).c_str(), "周三");  // 缓存跨零点：只显示星期
    CHECK_EQ_str(FormatForecastWeekday(2, 9).c_str(), "2天后");  // weekday 越界兜底
    // secret_config.h 出厂占位值判定（避免占位 Key 被当作有效配置）
    CHECK(IsWeatherPlaceholder("your_qweather_api_key_here"));
    CHECK(IsWeatherPlaceholder("your_host.re.qweatherapi.com"));
    CHECK(IsWeatherPlaceholder(""));
    CHECK(IsWeatherPlaceholder("   "));
    CHECK(!IsWeatherPlaceholder("abc123def456"));
    CHECK(!IsWeatherPlaceholder("h2a9cf3mhs.xy.qweatherapi.com"));
}

void TestWeatherWeekdayAndCity() {
    // civil 星期算法：期望值独立事实源（万年历核对）
    CHECK_EQ_int(rlcd_ui::WeekdayFromDate(2026, 12, 5), 6);   // 周六（工单 12 开工日）
    CHECK_EQ_int(rlcd_ui::WeekdayFromDate(2026, 12, 6), 0);   // 周日
    CHECK_EQ_int(rlcd_ui::WeekdayFromDate(2026, 7, 1), 3);    // 周三（与 §15 世界时钟用例同日）
    CHECK_EQ_int(rlcd_ui::WeekdayFromDate(2024, 2, 29), 4);   // 闰日 周四
    CHECK_EQ_int(rlcd_ui::WeekdayFromDate(1970, 1, 1), 4);    // epoch 周四
    CHECK_EQ_int(rlcd_ui::EpochDaysFromDate(1970, 1, 1), 0);
    CHECK_EQ_int(rlcd_ui::EpochDaysFromDate(2026, 7, 1), 20635);   // = kEpoch2026Jul1Noon/86400
    CHECK_EQ_int(rlcd_ui::EpochDaysFromDate(2026, 12, 5), 20792);  // 开工日
    CHECK_EQ_int(rlcd_ui::EpochDaysFromDate(2026, 12, 5) -
                     rlcd_ui::EpochDaysFromDate(2026, 12, 3), 2);  // 偏移差
    // 逆映射（工单 40，跨日更新戳用）：epoch 天数 → 公历，锚点独立核算 + 往返一致
    int cy = 0, cm = 0, cd = 0;
    rlcd_ui::CivilFromEpochDays(20799, &cy, &cm, &cd);          // 2026-12-12（= kNow 本地日）
    CHECK(cy == 2026 && cm == 12 && cd == 12);
    rlcd_ui::CivilFromEpochDays(0, &cy, &cm, &cd);
    CHECK(cy == 1970 && cm == 1 && cd == 1);
    rlcd_ui::CivilFromEpochDays(-1, &cy, &cm, &cd);             // epoch 前一日（负数分支）
    CHECK(cy == 1969 && cm == 12 && cd == 31);
    rlcd_ui::CivilFromEpochDays(rlcd_ui::EpochDaysFromDate(2024, 2, 29), &cy, &cm, &cd);
    CHECK(cy == 2024 && cm == 2 && cd == 29);                  // 闰日往返
    rlcd_ui::CivilFromEpochDays(rlcd_ui::EpochDaysFromDate(2100, 3, 1), &cy, &cm, &cd);
    CHECK(cy == 2100 && cm == 3 && cd == 1);                   // 世纪不闰往返
    // 城市配置：NVS weather.city（ns=ui），空白/缺失回退默认苏州
    FakeSettings store;
    CHECK_EQ_str(rlcd_ui::WeatherCityOr(&store).c_str(), "苏州");
    CHECK_EQ_str(rlcd_ui::WeatherCityOr(nullptr).c_str(), "苏州");
    store.SetString("ui", "weather.city", "杭州");
    CHECK_EQ_str(rlcd_ui::WeatherCityOr(&store).c_str(), "杭州");
    store.SetString("ui", "weather.city", "   ");
    CHECK_EQ_str(rlcd_ui::WeatherCityOr(&store).c_str(), "苏州");
}

// ---- v1 16 方位代码 → 中文八向（工单 58：wind.direction.compass 映射） ----
void TestWindDirCnFromCompass() {
    using rlcd_ui::WindDirCnFromCompass;
    // 主向直通
    CHECK_EQ_str(WindDirCnFromCompass("n").c_str(), "北风");
    CHECK_EQ_str(WindDirCnFromCompass("e").c_str(), "东风");
    CHECK_EQ_str(WindDirCnFromCompass("s").c_str(), "南风");
    CHECK_EQ_str(WindDirCnFromCompass("w").c_str(), "西风");
    // 斜向
    CHECK_EQ_str(WindDirCnFromCompass("ne").c_str(), "东北风");
    CHECK_EQ_str(WindDirCnFromCompass("se").c_str(), "东南风");
    CHECK_EQ_str(WindDirCnFromCompass("sw").c_str(), "西南风");
    CHECK_EQ_str(WindDirCnFromCompass("nw").c_str(), "西北风");
    // 半向归邻近主向（degree/45 四舍五入等价：nne 22.5°→东北、ene 67.5°→东、
    // sse 157.5°→南、wsw 247.5°→西、nnw 337.5°→北）
    CHECK_EQ_str(WindDirCnFromCompass("nne").c_str(), "东北风");
    CHECK_EQ_str(WindDirCnFromCompass("ene").c_str(), "东风");
    CHECK_EQ_str(WindDirCnFromCompass("ese").c_str(), "东南风");
    CHECK_EQ_str(WindDirCnFromCompass("sse").c_str(), "南风");
    CHECK_EQ_str(WindDirCnFromCompass("ssw").c_str(), "西南风");
    CHECK_EQ_str(WindDirCnFromCompass("wsw").c_str(), "西风");
    CHECK_EQ_str(WindDirCnFromCompass("wnw").c_str(), "西北风");
    CHECK_EQ_str(WindDirCnFromCompass("nnw").c_str(), "北风");
    // 无风向/未知/空 → ""（页面退化仅风速）
    CHECK(WindDirCnFromCompass("none").empty());
    CHECK(WindDirCnFromCompass("vrb").empty());
    CHECK(WindDirCnFromCompass("").empty());
    CHECK(WindDirCnFromCompass(nullptr).empty());
    CHECK(WindDirCnFromCompass("NE").empty());   // 大小写敏感（官方为小写代码）
    CHECK(WindDirCnFromCompass("x").empty());    // 未知代码兜底
    // 与 home_model WindDirCompass 的往返一致性（中文八向 → 罗盘缩写）：
    // v1 compass → 解析层中文 → 主页横幅缩写，链路闭环
    CHECK_EQ_str(rlcd_ui::WindDirCompass(WindDirCnFromCompass("ne")).c_str(), "NE");
    CHECK_EQ_str(rlcd_ui::WindDirCompass(WindDirCnFromCompass("nnw")).c_str(), "N");
    CHECK_EQ_str(rlcd_ui::WindDirCompass(WindDirCnFromCompass("wsw")).c_str(), "W");
    CHECK(rlcd_ui::WindDirCompass(WindDirCnFromCompass("vrb")).empty());
}

// ---- /weather/v1/current + /weather/v1/daily（工单 58 主解析链） ----
void TestQWeatherV1Parse() {
    using namespace rlcd_ui;
    // ---- current 完整样例（嵌套 .value/.unit + [0,1] 比率 + compass 风向） ----
    WeatherNow now;
    CHECK(ParseWeatherCurrent(kWxV1CurrentSample, &now));
    CHECK(now.valid);
    CHECK_EQ_str(now.text.c_str(), "多云");
    CHECK(now.temp_c == 12.34f);                       // v1 温度为两位小数浮点
    CHECK_EQ_str(FormatWeatherTemp(now.temp_c).c_str(), "12°");  // 展示层取整契约不变
    CHECK(now.feels_like_c == 4.21f);
    CHECK_EQ_int(now.humidity_percent, 100);           // 1.0 [0,1] → 100%
    CHECK_EQ_str(now.wind_dir.c_str(), "东北风");        // compass "ne" → 中文八向
    CHECK(now.wind_speed_kmh > 33.0f && now.wind_speed_kmh < 33.02f);  // 9.17 m/s ×3.6
    CHECK_EQ_int(now.icon_code, 101);                  // condition.code 字符串 → int
    // 工单 53 三字段哨兵语义保持（单位换算入解析层：hPa 直通 / m→km / 比率→%）
    CHECK_EQ_int(now.pressure_hpa, 1018);              // lround(1018.2)，海平面气压
    CHECK_EQ_int(now.visibility_km, 25);               // 25160 m → 25 km
    CHECK_EQ_int(now.cloud_percent, 40);               // 0.4 → 40%
    CHECK_EQ_int(now.uv_index, 5);                     // 票 58：current 直填（撤 7d 回填）
    CHECK_EQ_str(now.update_time.c_str(), "09:30");    // validTime 本地形态 HH:MM
    // 工单 59：归因透传（metadata.attributions 数组按空格拼接，条款完整展示）
    CHECK_EQ_str(now.attribution.c_str(),
                 "https://developer.qweather.com/attribution.html");
    // ---- 缺字段：湿度/风速/体感/code/三字段/UV 缺失 → 哨兵值；关键字段在则成功 ----
    WeatherNow minimal;
    CHECK(ParseWeatherCurrent(kWxV1CurrentMinimalSample, &minimal));
    CHECK(minimal.valid);
    CHECK(minimal.temp_c == -9.2f);
    CHECK_EQ_str(minimal.text.c_str(), "晴");
    CHECK_EQ_int(minimal.humidity_percent, -1);
    CHECK(minimal.wind_speed_kmh < 0.0f);              // wind.speed 缺失 → -1
    CHECK_EQ_str(minimal.wind_dir.c_str(), "西北风");    // direction 在 → 照常映射
    CHECK_EQ_int(minimal.icon_code, -1);               // condition.code 缺失
    CHECK_EQ_int(minimal.pressure_hpa, -1);
    CHECK_EQ_int(minimal.visibility_km, -1);
    CHECK_EQ_int(minimal.cloud_percent, -1);
    CHECK_EQ_int(minimal.uv_index, -1);                // 无 7d 回填路径 → 缺失即 -1
    CHECK(minimal.feels_like_c == -9.2f);              // 缺体感回退实况温度
    CHECK(minimal.attribution.empty());                // attributions: [] → 空串（工单 59）
    // ---- 边界形态：UTC 时间 / .unit 缺失（仅公制默认） ----
    WeatherNow utc;
    CHECK(ParseWeatherCurrent(kWxV1CurrentUtcSample, &utc));
    CHECK_EQ_str(utc.update_time.c_str(), "01:30");    // "Z" 形态 ExtractHHMM 兼容
    WeatherNow nounit;
    CHECK(ParseWeatherCurrent(kWxV1CurrentNoUnitSample, &nounit));
    CHECK(nounit.temp_c == 12.0f);                     // unit 缺失按公制 °C 接受
    CHECK(nounit.wind_speed_kmh > 33.0f && nounit.wind_speed_kmh < 33.02f);  // 缺 unit 按 m/s
    // ---- 归因边界（工单 59）：多条拼接（非字符串/空元素跳过）/ 无 metadata → 空串 ----
    WeatherNow multiattr;
    CHECK(ParseWeatherCurrent(kWxV1CurrentMultiAttrSample, &multiattr));
    CHECK_EQ_str(multiattr.attribution.c_str(),
                 "https://developer.qweather.com/attribution.html, QWeather Data");
    // 名称形态透传（R4 起屏上文案 = PageChrome 静态 "By QWeather"，本字段仅
    // 显示门控——URL/名称两形态门控语义一致：非空 → 数据态显示）
    WeatherNow nameattr;
    CHECK(ParseWeatherCurrent(kWxV1CurrentNameAttrSample, &nameattr));
    CHECK_EQ_str(nameattr.attribution.c_str(), "QWeather");
    WeatherNow nometa;
    CHECK(ParseWeatherCurrent(kWxV1CurrentNoMetaSample, &nometa));
    CHECK(nometa.valid);
    CHECK(nometa.attribution.empty());                 // 归因非关键字段：缺失不拒绝实况
    // ---- 关键字段缺失（无 temperature）/ problem+json 错误 body / v7 信封交叉拒绝 ----
    WeatherNow untouched;
    CHECK(!ParseWeatherCurrent(kWxV1CurrentNoTempSample, &untouched));
    CHECK(!ParseWeatherCurrent(kWxV1ErrUnauthorizedSample, &untouched));   // 401 纵深防御
    CHECK(!ParseWeatherCurrent(kWxV1ErrNoCreditSample, &untouched));       // 403 额度
    CHECK(!ParseWeatherCurrent(kWxV1ErrNoLocationSample, &untouched));     // 400 位置
    // v7 时代旧信封 body → 拒绝（无交叉误认；工单 59 v7 样例已删，内联最小形态）
    CHECK(!ParseWeatherCurrent(
        R"({"code":"200","now":{"temp":"12","text":"多云","windDir":"东北风"}})", &untouched));
    CHECK(!ParseWeatherCurrent(kWxBrokenSample, &untouched));
    CHECK(!ParseWeatherCurrent("", &untouched));
    CHECK(!ParseWeatherCurrent(kWxV1CurrentSample, nullptr));
    CHECK(!untouched.valid);
    // 非 JSON 对象（数组/标量）也拒绝
    CHECK(!ParseWeatherCurrent("[1,2,3]", &untouched));
    CHECK(!ParseWeatherCurrent("123", &untouched));

    // ---- daily：2 天样例 + 今天日出日落回填（UV 不再经此——票 58） ----
    std::vector<WeatherForecastDay> days;
    WeatherNow supp;
    CHECK(ParseWeatherDaily(kWxV1DailySample, 5, &days, &supp));
    CHECK_EQ_int(days.size(), 2);
    CHECK_EQ_int(days[0].year, 2026);
    CHECK_EQ_int(days[0].month, 12);
    CHECK_EQ_int(days[0].day, 5);                      // forecastStartTime 本地日期
    CHECK_EQ_str(days[0].text_day.c_str(), "多云");     // daytime.condition.text
    CHECK(days[0].temp_max_c == 14.18f);               // 全全天极值（票 58 决策）
    CHECK(days[0].temp_min_c == 8.02f);
    CHECK_EQ_int(days[0].icon_code, 101);              // daytime.condition.code
    CHECK_EQ_int(days[1].day, 6);
    CHECK(days[1].temp_min_c == -9.44f);
    CHECK_EQ_int(days[1].icon_code, 302);              // 雷阵雨（页面按映射归雨类图标）
    CHECK_EQ_str(days[1].text_day.c_str(), "雷阵雨");
    CHECK_EQ_str(supp.sunrise.c_str(), "06:32");       // astro.sunrise date-time → HH:MM
    CHECK_EQ_str(supp.sunset.c_str(), "16:51");
    CHECK_EQ_int(supp.uv_index, -1);                   // 票 58：daily 不再回填 UV
    // max_days 截断；today_supplement 可空
    days.clear();
    CHECK(ParseWeatherDaily(kWxV1DailySample, 1, &days, nullptr));
    CHECK_EQ_int(days.size(), 1);
    // 零结果 / 错误 body / v7 数组名交叉拒绝 / 非法，且不清空既有数据
    CHECK(!ParseWeatherDaily(kWxV1DailyEmptySample, 5, &days, nullptr));
    CHECK(!ParseWeatherDaily(kWxV1ErrNoLocationSample, 5, &days, nullptr));
    CHECK(!ParseWeatherDaily(                                   // v7 "daily" ≠ v1 "days"
        R"({"code":"200","daily":[{"fxDate":"2026-12-05","tempMax":"14","tempMin":"8"}]})",
        5, &days, nullptr));
    CHECK(!ParseWeatherDaily(kWxBrokenSample, 5, &days, nullptr));
    CHECK_EQ_int(days.size(), 1);
    CHECK(!ParseWeatherDaily(kWxV1DailySample, 5, nullptr, nullptr));
    CHECK(!ParseWeatherDaily(kWxV1DailySample, 0, &days, nullptr));

    // ---- /geo/v2/city/lookup：lat/lon/规范名/LocationID（票 58 不动） ----
    double lat = 0, lon = 0;
    std::string name, id;
    CHECK(ParseCityLookup(kWxGeoSample, &lat, &lon, &name, &id));
    CHECK(lat > 31.29 && lat < 31.31);
    CHECK(lon > 120.58 && lon < 120.59);
    CHECK_EQ_str(name.c_str(), "苏州");
    CHECK_EQ_str(id.c_str(), "101190401");
    CHECK(!ParseCityLookup(kWxGeoNoMatchSample, &lat, &lon, &name, &id));
    CHECK(!ParseCityLookup(kWxBrokenSample, &lat, &lon, nullptr, nullptr));
    CHECK(!ParseCityLookup(kWxGeoSample, nullptr, nullptr, nullptr, nullptr));
}

// ---- 工单 51（审计 P2）：数字严格性——strtod 宽容形态（NaN/Infinity/十六进制/
// junk 尾缀）与非有限/超 int32 界值在解析层拒绝；下游 lround/static_cast<int>
// 不再暴露 UB。裸 JSON 数字 token 非法 → 整文拒绝；字符串数值字段非法 →
// 单字段哨兵降级（-1），实况整体仍有效（与"缺字段"同语义）。 ----
void TestWeatherNumberStrictness() {
    using namespace rlcd_ui;
    WeatherNow now;

    // 合法形态零回归：负浮点 / 指数记法 / 数字字符串全串消费照常通过
    CHECK(ParseWeatherCurrent(
        R"({"validTime": "2026-12-05T09:30+08:00",
            "condition": { "text": "晴", "code": "100" },
            "temperature": { "value": -9.2, "unit": "°C" },
            "cloudCover": 4e-1,
            "uvIndex": 5 })",
        &now));
    CHECK(now.temp_c == -9.2f);
    CHECK_EQ_int(now.cloud_percent, 40);   // 4e-1 = 0.4 → 40%（合法指数记法）
    CHECK_EQ_int(now.uv_index, 5);
    CHECK_EQ_int(now.icon_code, 100);      // 字符串 "100" 全串消费

    // 字符串数值 junk 尾缀 "101junk" → 字段拒绝（icon -1），整体有效
    CHECK(ParseWeatherCurrent(
        R"({"validTime": "2026-12-05T09:30+08:00",
            "condition": { "text": "多云", "code": "101junk" },
            "temperature": { "value": "1e1", "unit": "°C" } })",
        &now));
    CHECK_EQ_int(now.icon_code, -1);
    CHECK(now.temp_c == 10.0f);            // "1e1" 字符串指数 = 10（全串消费合法）

    // 十六进制字符串 "0x10" → 拒绝（旧 strtod 会消费成 16）
    CHECK(ParseWeatherCurrent(
        R"({"validTime": "2026-12-05T09:30+08:00",
            "condition": { "text": "多云", "code": "0x10" },
            "temperature": { "value": 12.0, "unit": "°C" } })",
        &now));
    CHECK_EQ_int(now.icon_code, -1);

    // 字符串 "NaN" 于关键字段 temperature → 整体拒绝（= 缺字段语义）
    CHECK(!ParseWeatherCurrent(
        R"({"condition": { "text": "晴" }, "temperature": { "value": "NaN" } })", &now));
    // 裸 JSON token NaN / Infinity / 1e400（非有限）→ 整文拒绝
    CHECK(!ParseWeatherCurrent(
        R"({"condition": { "text": "晴" }, "temperature": { "value": NaN } })", &now));
    CHECK(!ParseWeatherCurrent(
        R"({"condition": { "text": "晴" }, "temperature": { "value": Infinity } })", &now));
    CHECK(!ParseWeatherCurrent(
        R"({"condition": { "text": "晴" }, "temperature": { "value": 1e400 } })", &now));

    // 超 int32 界：字符串形态 → 单字段哨兵（uv -1）；裸数字形态 → 整文拒绝
    CHECK(ParseWeatherCurrent(
        R"({"validTime": "2026-12-05T09:30+08:00",
            "condition": { "text": "晴" },
            "temperature": { "value": 1.0, "unit": "°C" },
            "uvIndex": "2147483648" })",
        &now));
    CHECK_EQ_int(now.uv_index, -1);
    CHECK(!ParseWeatherCurrent(
        R"({"condition": { "text": "晴" },
            "temperature": { "value": 1.0, "unit": "°C" },
            "uvIndex": 2147483648 })",
        &now));
    // 界内边界 2147483647 → 接受（lround→long(32bit)→int 全程可表示）
    CHECK(ParseWeatherCurrent(
        R"({"validTime": "2026-12-05T09:30+08:00",
            "condition": { "text": "晴" },
            "temperature": { "value": 1.0, "unit": "°C" },
            "uvIndex": 2147483647 })",
        &now));
    CHECK_EQ_int(now.uv_index, 2147483647);

    // geo：lat/lon 字符串 junk / NaN → ParseCityLookup 拒绝（定位链失败走退避）
    double lat = 0, lon = 0;
    std::string name, id;
    CHECK(!ParseCityLookup(
        R"({"code": "200", "location": [{ "name": "苏州", "id": "101190401",
            "lat": "31.3junk", "lon": "120.58" }]})",
        &lat, &lon, &name, &id));
    CHECK(!ParseCityLookup(
        R"({"code": "200", "location": [{ "name": "苏州", "id": "101190401",
            "lat": "NaN", "lon": "120.58" }]})",
        &lat, &lon, &name, &id));
}

// ---- /weather/v1/hourly（工单 44 折线图数据源，工单 58 切 v1） ----
void TestQWeatherHourlyParse() {
    using namespace rlcd_ui;
    std::vector<WeatherHour> hours;
    CHECK(ParseWeatherHourly(kWxV1HourlySample, 24, &hours));
    CHECK_EQ_int(hours.size(), 6);
    // 首条：forecastTime 本地小时 / 温度 / 降水概率 / 图标 / 文案
    CHECK_EQ_int(hours[0].hour, 10);
    CHECK(hours[0].temp_c == 12.16f);
    CHECK_EQ_int(hours[0].pop, 0);                     // probability 0 [0,1] → 0%
    CHECK_EQ_int(hours[0].icon_code, 101);             // condition.code
    CHECK_EQ_str(hours[0].text.c_str(), "多云");        // condition.text
    // 比率换算：0.1/0.2/0.8 → 10/20/80%（四舍五入无浮点毛刺）
    CHECK_EQ_int(hours[1].pop, 10);
    CHECK_EQ_int(hours[2].pop, 20);
    // 极寒条目（-9.31 → 展示 -9°）+ pop 80
    CHECK_EQ_int(hours[3].hour, 13);
    CHECK(hours[3].temp_c == -9.31f);
    CHECK_EQ_str(FormatWeatherTemp(hours[3].temp_c).c_str(), "-9°");
    CHECK_EQ_int(hours[3].pop, 80);
    // condition 缺失 → 哨兵值；precipitation 缺失 → pop 0（极热 40 条目）
    CHECK_EQ_int(hours[4].icon_code, -1);
    CHECK(hours[4].text.empty());
    CHECK_EQ_int(hours[4].pop, 0);
    CHECK(hours[4].temp_c == 40.0f);
    // probability 越界（1.5 → 150）夹取到 100
    CHECK_EQ_int(hours[5].pop, 100);
    // max_hours 截断
    hours.clear();
    CHECK(ParseWeatherHourly(kWxV1HourlySample, 3, &hours));
    CHECK_EQ_int(hours.size(), 3);
    // 空数组 / problem+json 错误 body / v7 数组名交叉拒绝 / 非法 JSON / 空串 /
    // 空指针 → false，out 不修改
    CHECK(!ParseWeatherHourly(kWxV1HourlyEmptySample, 24, &hours));
    CHECK(!ParseWeatherHourly(kWxV1ErrNoCreditSample, 24, &hours));   // 403 纵深防御
    CHECK(!ParseWeatherHourly(                                 // v7 "hourly" ≠ v1 "hours"
        R"({"code":"200","hourly":[{"fxTime":"2026-12-05T10:00+08:00","temp":"12"}]})",
        24, &hours));
    CHECK(!ParseWeatherHourly(kWxBrokenSample, 24, &hours));
    CHECK(!ParseWeatherHourly("", 24, &hours));
    CHECK(!ParseWeatherHourly(kWxV1HourlySample, 24, nullptr));
    CHECK_EQ_int(hours.size(), 3);
    // 全部条目缺 temperature（关键字段）→ 无有效条目 → false
    CHECK(!ParseWeatherHourly(kWxV1HourlyNoTempSample, 24, &hours));
    CHECK_EQ_int(hours.size(), 3);
    // max_hours<=0 拒绝
    CHECK(!ParseWeatherHourly(kWxV1HourlySample, 0, &hours));
}

// ---- 工单 51（延后项 3）：ForEachArrayObject 两份字符串感知扫描状态机收敛为
// ScanArrayElement 单实现——元素级边界行为与收敛前逐位一致（caution 纪律：49
// 流式解析刚过真机验证，本段 + 既有 v1/hourly 全量断言 = 宿主侧复验；真机
// 天气拉取/显示路径复验留 v1.4.2 候选烧录轮，见工单 51 验收框）----
void TestWeatherStreamScannerElements() {
    using namespace rlcd_ui;
    std::vector<WeatherHour> hours;

    // 最小合法元素 = temperature{value,unit(°C)}（forecastTime 可选）
    const char* e1 =
        R"({"forecastTime": "2026-12-05T10:00+08:00", )"
        R"("temperature": { "value": 12.5, "unit": "°C" }})";
    const char* e2 = R"({"temperature": { "value": -3.0, "unit": "°C" }})";

    // 1. 裸元素混杂（数字/字符串/布尔/null/嵌套数组含对象）→ 裸元素跳过、对象照解
    std::string mixed =
        std::string(R"({"hours": [ 42, "junk", true, null, [1, {"deep": 2}], )") + e1 +
        " , " + e2 + " ] }";
    CHECK(ParseWeatherHourly(mixed, 24, &hours));
    CHECK_EQ_int(hours.size(), 2);
    CHECK(hours[0].temp_c == 12.5f);
    CHECK_EQ_int(hours[0].hour, 10);
    CHECK(hours[1].temp_c == -3.0f);

    // 2. 字符串内的 ']' ',' '}' 与转义引号不破坏元素边界（字符串感知扫描）
    hours.clear();
    std::string tricky =
        std::string(R"({"hours": [ {"condition": { "text": "a]b,c}d\"e" }, )") +
        R"("temperature": { "value": 1.0, "unit": "°C" }}, )";
    tricky += std::string(R"({"condition": { "text": "\\" }, "temperature": { "value": 2.0, )") +
              R"("unit": "°C" }} ] })";
    CHECK(ParseWeatherHourly(tricky, 24, &hours));
    CHECK_EQ_int(hours.size(), 2);
    CHECK_EQ_str(hours[0].text.c_str(), "a]b,c}d\"e");
    CHECK(hours[1].temp_c == 2.0f);

    // 3. 元素内嵌套括号配平（数组套对象套数组）
    hours.clear();
    CHECK(ParseWeatherHourly(
        R"({"hours": [ {"extra": [ {"a": [1, 2]}, 3 ], )"
        R"("temperature": { "value": 2.0, "unit": "°C" }} ] })",
        24, &hours));
    CHECK_EQ_int(hours.size(), 1);

    // 4. 截断：数组未闭合 / 元素对象未闭合 → 整体拒绝
    hours.clear();
    CHECK(!ParseWeatherHourly(
        R"({"hours": [ {"temperature": { "value": 1.0, "unit": "°C" }} )", 24, &hours));
    CHECK(!ParseWeatherHourly(
        R"({"hours": [ {"temperature": { "value": 1.0 )", 24, &hours));

    // 5. 花括号失衡（元素收尾后多余 '}'）→ 零步进/畸形拒绝
    CHECK(!ParseWeatherHourly(
        R"({"hours": [ {"temperature": { "value": 1.0, "unit": "°C" }}} ] })", 24, &hours));

    // 6. 零对象数组（全裸元素）→ false（any_object 语义保持）
    CHECK(!ParseWeatherHourly(R"({"hours": [1, 2, 3]})", 24, &hours));

    // 7. hours 非数组 → false
    CHECK(!ParseWeatherHourly(R"({"hours": 42})", 24, &hours));

    // 8. daily 通道同款扫描器（共享实现）：裸元素混杂 + 正常元素
    std::vector<WeatherForecastDay> days;
    CHECK(ParseWeatherDaily(
        std::string(R"({"days": [ "skipme", 7, )") +
            R"({"forecastStartTime": "2026-12-05T06:00+08:00", )"
            R"("temperatureMax": { "value": 14.0, "unit": "°C" }, )"
            R"("temperatureMin": { "value": 8.0, "unit": "°C" }, )"
            R"("daytime": { "condition": { "text": "晴", "code": "100" } }} ] })",
        5, &days, nullptr));
    CHECK_EQ_int(days.size(), 1);
    CHECK_EQ_int(days[0].day, 5);
    CHECK(days[0].temp_max_c == 14.0f);
    CHECK_EQ_str(days[0].text_day.c_str(), "晴");
}

// ---- v1 解析结果 → 展示层契约（工单 59：TestQWeatherV7V1Equivalence 的 v1 侧
// 移植为绝对期望值——等价性验证已完成使命（票 58 Phase D 真机绿）随 V7 参照
// 退役，展示契约断言长存；期望值 = v7 时代同场景展示值，历史连续性锚点）----
void TestQWeatherV1DisplayContract() {
    using namespace rlcd_ui;
    WeatherNow now;
    CHECK(ParseWeatherCurrent(kWxV1CurrentSample, &now));
    std::vector<WeatherForecastDay> days;
    CHECK(ParseWeatherDaily(kWxV1DailySample, 5, &days, &now));  // 日出日落回填进 now
    std::vector<WeatherHour> hours;
    CHECK(ParseWeatherHourly(kWxV1HourlySample, 24, &hours));
    // 实况展示（温度/体感四舍五入取整；风 = 中文八向 + km/h 取整）
    CHECK_EQ_str(FormatWeatherTemp(now.temp_c).c_str(), "12°");        // 12.34 → "12°"
    CHECK_EQ_str(FormatWeatherTemp(now.feels_like_c).c_str(), "4°");   // 4.21 → "4°"
    CHECK_EQ_str(FormatWeatherWind(now.wind_dir, now.wind_speed_kmh).c_str(),
                 "东北风 33km/h");                                      // 9.17m/s×3.6=33.012
    CHECK_EQ_int(now.humidity_percent, 100);                           // 1.0 [0,1] → 100%
    CHECK_EQ_int(now.uv_index, 5);                                     // current 直填
    CHECK_EQ_str(now.sunrise.c_str(), "06:32");                        // daily astro 回填
    CHECK_EQ_str(now.sunset.c_str(), "16:51");
    // 头部指标格（工单 48 R2 消费端：五格短值一次核对）
    const WeatherMetricCells m = ComposeWeatherMetrics(now);
    CHECK_EQ_str(m.humidity.c_str(), "100%");
    CHECK_EQ_str(m.uv.c_str(), "UV5");
    CHECK_EQ_str(m.wind.c_str(), "东北风33");
    CHECK_EQ_str(m.sunrise.c_str(), "06:32");
    CHECK_EQ_str(m.sunset.c_str(), "16:51");
    // 主页横幅罗盘缩写链路（v1 compass → 中文八向 → WindDirCompass 闭环）
    CHECK_EQ_str(WindDirCompass(now.wind_dir).c_str(), "NE");
    // 预报带展示（5 列"高温/低温"合并行 + 雷阵雨 302 归雨类图标）
    CHECK_EQ_int(days.size(), 2);
    CHECK_EQ_str((FormatWeatherTemp(days[0].temp_max_c) + "/" +
                  FormatWeatherTemp(days[0].temp_min_c)).c_str(), "14°/8°");
    CHECK_EQ_str((FormatWeatherTemp(days[1].temp_max_c) + "/" +
                  FormatWeatherTemp(days[1].temp_min_c)).c_str(), "13°/-9°");
    CHECK(WeatherIconFromCode(days[1].icon_code) == WeatherIcon::kRain);
    // 折线点集展示 + 横幅 pop 峰值（越界 1.5 → 夹取 100）
    CHECK_EQ_int(hours.size(), 6);
    CHECK_EQ_str(FormatWeatherTemp(hours[3].temp_c).c_str(), "-9°");   // -9.31
    CHECK_EQ_str(FormatWeatherTemp(hours[4].temp_c).c_str(), "40°");
    CHECK_EQ_int(MaxPopToday(hours), 100);
}

// ---- 增强信息一行小字已随工单 48 R2 固化拆除（FormatWeatherInfoLine 移除；
// 头部整合终选 = 图标化指标格 ComposeWeatherMetrics，断言见 §24） ----

// ---- 17b. 天气单请求失败退避重试策略（工单 57：weather_retry_policy.h 纯
// 判定段，设备 qweather_client TaskMain 同源消费。期望值 = 票面 2-5 分钟窗 +
// 上限/配额核算签名，独立于实现不复算）----
void TestWeatherRetryPolicy() {
    using namespace rlcd_ui::host;
    // 退避序列：第 1/2/3 次连败 → 2min / 3.5min / 5min（票面 2-5 分钟窗三点）
    CHECK_EQ_int(WeatherRetryBackoffMs(1), 120000);
    CHECK_EQ_int(WeatherRetryBackoffMs(2), 210000);
    CHECK_EQ_int(WeatherRetryBackoffMs(3), 300000);
    // n<=0 无失败 / n>上限 exhausted → 0（不排短周期重试，交回 30min 大周期）
    CHECK_EQ_int(WeatherRetryBackoffMs(0), 0);
    CHECK_EQ_int(WeatherRetryBackoffMs(-1), 0);
    CHECK_EQ_int(WeatherRetryBackoffMs(kWeatherRetryMax + 1), 0);
    CHECK_EQ_int(WeatherRetryBackoffMs(99), 0);
    // 窗口边界：各档均月票面 [2min, 5min] 窗（改参数即破断言 → 强制重核算）
    for (int n = 1; n <= kWeatherRetryMax; ++n) {
        const uint32_t d = WeatherRetryBackoffMs(n);
        CHECK(d >= 120000 && d <= 300000);
    }
    // jitter：加性且夹取 [0, 30s]（防同步风暴 = 窗口平移，不改档位序）
    CHECK_EQ_int(WeatherRetryDelayMs(1, 0), 120000);
    CHECK_EQ_int(WeatherRetryDelayMs(1, 12345), 132345);
    CHECK_EQ_int(WeatherRetryDelayMs(1, kWeatherRetryJitterMaxMs), 150000);
    CHECK_EQ_int(WeatherRetryDelayMs(2, kWeatherRetryJitterMaxMs + 9999), 240000);
    CHECK_EQ_int(WeatherRetryDelayMs(4, 1000), 0);   // exhausted 不因 jitter 复活
    CHECK_EQ_int(WeatherRetryDelayMs(0, 1000), 0);
    // 配额核算回归签名（票 57 验收项：最坏持久失败 = 每 30min 窗大周期 3 +
    // 重试 3 轮 × 3 端点 = 12 → 576/天 → 17280/月 < 50000 免费档【58 三查①】；
    // 对照旧形态：无上限 2min 短重试同场景 >21k/天——本策略即配额/冻结保护）
    CHECK_EQ_int(WeatherRetryWorstPerWindow(), 12);
    CHECK_EQ_int(WeatherRetryWorstPerDay(), 576);
    CHECK_EQ_int(WeatherRetryWorstPerMonth(), 17280);
    CHECK(WeatherRetryWorstPerMonth() < 50000);
    CHECK_EQ_int(kWeatherRetryMax, 3);
}

// ==================== 18. 时间同步判定策略（工单 20） ====================
//
// 断言接缝：rlcd_board::time_sync 纯判定段（managers/time_sync.h，设备与宿主
// 同一事实来源；SNTP 执行/同步状态在同头文件 ESP_PLATFORM 段，仅设备编译，
// 真机行为由 t20 烧录日志验证）。
// 契约："时间有效"= 改造前 DataUpdateTask 年份检查与 DeviceClockProvider::
// IsTimeSynced 各自硬编码的唯一判据（年份 >= 2024，NTP/RTC/server_time 回退
// 任一来源均算）；重试退避序列 1s→2s→4s→8s→16s 封顶，与原
// data_update_task.cc ntp_retry_delay_ms 实现一致。期望值来自历史判据与
// 原实现常量，不复算实现。

void TestTimeSyncPolicy() {
    using namespace rlcd_board::time_sync;

    // 判据常量回归签名：历史硬编码值即 2024
    CHECK_EQ_int(kMinValidYear, 2024);

    struct tm t = {};
    // 1970（时钟未设置/首启无回退源）：无效
    t.tm_year = 1970 - 1900;
    CHECK(!IsWallClockValid(t));
    // 2023：边界-1，无效
    t.tm_year = 2023 - 1900;
    CHECK(!IsWallClockValid(t));
    // 2024：边界，有效
    t.tm_year = 2024 - 1900;
    CHECK(IsWallClockValid(t));
    // 2026（当前年代，NTP 真同步或回退源顶起）：有效
    t.tm_year = 2026 - 1900;
    CHECK(IsWallClockValid(t));
    // 2100（远未来）：有效——判据只管下限，上限异常属时间篡改检测职责
    t.tm_year = 2100 - 1900;
    CHECK(IsWallClockValid(t));

    // 退避序列：初始 1s，每次翻倍，16s 封顶（uint32 乘法不溢出、异常大值归位）
    CHECK_EQ_int(kInitialRetryBackoffMs, 1000);
    CHECK_EQ_int(kMaxRetryBackoffMs, 16000);
    CHECK_EQ_int(NextRetryBackoffMs(1000), 2000);
    CHECK_EQ_int(NextRetryBackoffMs(2000), 4000);
    CHECK_EQ_int(NextRetryBackoffMs(4000), 8000);
    CHECK_EQ_int(NextRetryBackoffMs(8000), 16000);
    CHECK_EQ_int(NextRetryBackoffMs(16000), 16000);
    CHECK_EQ_int(NextRetryBackoffMs(20000), 16000);
    CHECK_EQ_int(NextRetryBackoffMs(4000000000u), 16000);

    // ---- 工单 51（审计 D-04）：TimegmUtc——RTC 固定 UTC 存储的还原侧纯函数
    // （设备 newlib 无 timegm，自写；与写入侧 gmtime_r 对称）。已知锚点：
    auto tm_utc = [](int y, int mo, int d, int h, int mi, int s) {
        struct tm u = {};
        u.tm_year = y - 1900;
        u.tm_mon = mo - 1;
        u.tm_mday = d;
        u.tm_hour = h;
        u.tm_min = mi;
        u.tm_sec = s;
        return u;
    };
    CHECK_EQ_int(TimegmUtc(tm_utc(1970, 1, 1, 0, 0, 0)), 0);
    CHECK_EQ_int(TimegmUtc(tm_utc(2000, 2, 29, 0, 0, 0)), 951782400LL);  // 闰日
    CHECK_EQ_int(TimegmUtc(tm_utc(2026, 12, 27, 12, 34, 56)), 1798374896LL);
    CHECK_EQ_int(TimegmUtc(tm_utc(1969, 12, 31, 23, 59, 59)), -1LL);    // epoch 前
    // 与宿主 gmtime 往返一致性（任意时刻 gmtime→TimegmUtc 恒等还原；测试单线程，
    // 用 std::gmtime 即可——MinGW 默认无 gmtime_r 声明）
    for (time_t probe : {static_cast<time_t>(0), static_cast<time_t>(1700000000),
                         static_cast<time_t>(1798374896), static_cast<time_t>(2147483647)}) {
        const struct tm* g = std::gmtime(&probe);
        CHECK(g != nullptr);
        if (g != nullptr) {
            CHECK_EQ_int(TimegmUtc(*g), static_cast<long long>(probe));
        }
    }
}

// ==================== 工单 51 延后项 1：BatteryCache 共享件 ====================
// 电量 10s 采样缓存（page_chrome/home_page/menu_page 三拷贝收敛）：节流窗口、
// 首采必发、uint32 回绕安全、nullptr 守卫、Reset 语义——与合并前三份拷贝逐位一致。
namespace {
class FakeBatteryForCache : public rlcd_ui::BatteryProvider {
public:
    int level = 88;
    bool charging = false;
    int sample_count = 0;
    int GetLevelPercent() override { ++sample_count; return level; }
    bool IsCharging() override { return charging; }
};
}  // namespace

void TestBatteryCache() {
    using rlcd_ui::BatteryCache;
    FakeBatteryForCache bat;
    BatteryCache c;
    CHECK_EQ_int(c.level(), BatteryCache::kUnknown);  // -2 = 尚未采样
    CHECK_EQ_int(BatteryCache::kUnknown, -2);         // 契约回归签名
    CHECK_EQ_int(BatteryCache::kIntervalMs, 10000);
    CHECK(!c.charging());
    CHECK_EQ_int(c.display_percent(), -1);            // 未采样 → -1 哨兵（home 映射）

    // nullptr 守卫：不采样不崩溃
    c.Tick(nullptr, 0);
    CHECK_EQ_int(bat.sample_count, 0);
    CHECK_EQ_int(c.level(), BatteryCache::kUnknown);

    // 首次 Tick 必采样（now=0 也采——level==kUnknown 分支）
    c.Tick(&bat, 0);
    CHECK_EQ_int(c.level(), 88);
    CHECK_EQ_int(bat.sample_count, 1);
    CHECK_EQ_int(c.display_percent(), 88);

    // 10s 内不重采（1Hz OnRedraw 节流）
    for (uint32_t t = 1000; t <= 9999; t += 1000) {
        c.Tick(&bat, t);
    }
    CHECK_EQ_int(bat.sample_count, 1);

    // 到期重采（有符号差 >= 10000），值/充电态更新
    bat.level = 77;
    bat.charging = true;
    c.Tick(&bat, 10000);
    CHECK_EQ_int(bat.sample_count, 2);
    CHECK_EQ_int(c.level(), 77);
    CHECK(c.charging());
    CHECK_EQ_int(c.display_percent(), 77);

    // 电量未知（provider 返回 -1）与未采样（-2）不混同
    bat.level = -1;
    c.Tick(&bat, 20000);
    CHECK_EQ_int(c.level(), -1);
    CHECK_EQ_int(c.display_percent(), -1);

    // uint32 回绕安全（大跳逼近 2^32 后跨越回绕点；算式 = 三拷贝同款 int32 差）
    c.Tick(&bat, 20000u + 0x70000000u);   // last = 0x70004E20
    c.Tick(&bat, 0x70004E20u + 0x70000000u);  // last = 0xE0004E20
    c.Tick(&bat, 0xFFFFF000u);            // last = 0xFFFFF000（差为正大值）
    const int before_wrap = bat.sample_count;
    c.Tick(&bat, 0x00001000u);            // 回绕后差 8192 < 10000 → 不采
    CHECK_EQ_int(bat.sample_count, before_wrap);
    c.Tick(&bat, 0x00003000u);            // 回绕后差 16384 ≥ 10000 → 采样
    CHECK_EQ_int(bat.sample_count, before_wrap + 1);

    // Reset：回未采样态，下次 Tick 必采（页面 Destroy 重建纪律）
    c.Reset();
    CHECK_EQ_int(c.level(), BatteryCache::kUnknown);
    CHECK(!c.charging());
    const int before_reset = bat.sample_count;
    c.Tick(&bat, 0x00003500u);            // 距上次仅 1280ms——但 Reset 后必采
    CHECK_EQ_int(bat.sample_count, before_reset + 1);
}

// ==================== 工单 15：音乐 App 双源模型 =============
void TestMusicModelModes() {
    using rlcd_ui::MusicModel;
    using rlcd_ui::MusicPlayMode;

    // 模式循环：once → next → loop → once
    CHECK(MusicModel::NextMode(MusicPlayMode::kOnce) == MusicPlayMode::kNext);
    CHECK(MusicModel::NextMode(MusicPlayMode::kNext) == MusicPlayMode::kLoop);
    CHECK(MusicModel::NextMode(MusicPlayMode::kLoop) == MusicPlayMode::kOnce);

    // 文案与 key 映射（NVS/串口契约）
    CHECK_EQ_str(MusicModel::ModeText(MusicPlayMode::kOnce), "单曲");
    CHECK_EQ_str(MusicModel::ModeText(MusicPlayMode::kNext), "顺序");
    CHECK_EQ_str(MusicModel::ModeText(MusicPlayMode::kLoop), "循环");
    CHECK_EQ_str(MusicModel::ModeKey(MusicPlayMode::kOnce), "once");
    CHECK_EQ_str(MusicModel::ModeKey(MusicPlayMode::kNext), "next");
    CHECK_EQ_str(MusicModel::ModeKey(MusicPlayMode::kLoop), "loop");

    MusicPlayMode parsed = MusicPlayMode::kOnce;
    CHECK(MusicModel::ParseModeKey("once", &parsed) && parsed == MusicPlayMode::kOnce);
    CHECK(MusicModel::ParseModeKey("next", &parsed) && parsed == MusicPlayMode::kNext);
    CHECK(MusicModel::ParseModeKey("loop", &parsed) && parsed == MusicPlayMode::kLoop);
    CHECK(!MusicModel::ParseModeKey("shuffle", &parsed));
    CHECK(!MusicModel::ParseModeKey("", &parsed));

    // NVS 契约常量回归签名
    CHECK_EQ_str(MusicModel::kSettingsNs, "music");
    CHECK_EQ_str(MusicModel::kModeKey, "mode");
    CHECK(MusicModel::kDefaultMode == MusicPlayMode::kLoop);
}

void TestMusicModelTrackEndPolicy() {
    using rlcd_ui::MusicModel;
    using rlcd_ui::MusicPlayMode;

    // once：任何位置播完即停
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kOnce, 0, 3), -1);
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kOnce, 2, 3), -1);
    // next：自动切下一曲，末尾播完停止
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kNext, 0, 3), 1);
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kNext, 1, 3), 2);
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kNext, 2, 3), -1);
    // loop：回绕（单曲列表 = 重播同一曲）
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kLoop, 0, 3), 1);
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kLoop, 2, 3), 0);
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kLoop, 0, 1), 0);
    // 空列表 / 非法下标：停止，不越界
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kLoop, 0, 0), -1);
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kNext, -1, 3), -1);
    CHECK_EQ_int(MusicModel::ResolveTrackEnd(MusicPlayMode::kLoop, 5, 3), -1);

    // 手动下一曲：恒回绕（播放中语义），空列表 -1
    CHECK_EQ_int(MusicModel::ManualNextIndex(0, 3), 1);
    CHECK_EQ_int(MusicModel::ManualNextIndex(2, 3), 0);
    CHECK_EQ_int(MusicModel::ManualNextIndex(-1, 3), 0);  // 停止态 → 从头
    CHECK_EQ_int(MusicModel::ManualNextIndex(0, 0), -1);
}

void TestMusicModelLyricSplit() {
    using rlcd_ui::MusicModel;
    std::string prev, cur, next;

    // 标准三行（application.cc 拼接格式）
    MusicModel::SplitLyric("上一句歌词\n当前句歌词\n下一句歌词", &prev, &cur, &next);
    CHECK_EQ_str(prev.c_str(), "上一句歌词");
    CHECK_EQ_str(cur.c_str(), "当前句歌词");
    CHECK_EQ_str(next.c_str(), "下一句歌词");

    // 两行：prev + cur，next 空
    MusicModel::SplitLyric("第一行\n第二行", &prev, &cur, &next);
    CHECK_EQ_str(prev.c_str(), "第一行");
    CHECK_EQ_str(cur.c_str(), "第二行");
    CHECK_EQ_str(next.c_str(), "");

    // 单行（错误提示等）：只落 cur（legacy SetMusicLyric 同款语义）
    MusicModel::SplitLyric("播放失败：链接无效或网络异常", &prev, &cur, &next);
    CHECK_EQ_str(prev.c_str(), "");
    CHECK_EQ_str(cur.c_str(), "播放失败：链接无效或网络异常");
    CHECK_EQ_str(next.c_str(), "");

    // 空串：全空
    MusicModel::SplitLyric("", &prev, &cur, &next);
    CHECK_EQ_str(prev.c_str(), "");
    CHECK_EQ_str(cur.c_str(), "");
    CHECK_EQ_str(next.c_str(), "");

    // 当前句含额外换行：第二个 \n 之后全部归 next（legacy substr 行为一致）
    MusicModel::SplitLyric("a\nb\nc\nd", &prev, &cur, &next);
    CHECK_EQ_str(prev.c_str(), "a");
    CHECK_EQ_str(cur.c_str(), "b");
    CHECK_EQ_str(next.c_str(), "c\nd");
}

void TestMusicModelFormatters() {
    using rlcd_ui::MusicModel;

    // 进度文本：有总时长（legacy "%02lu:%02lu / %02lu:%02lu" 同款）
    CHECK_EQ_str(MusicModel::FormatPosition(0, 1000).c_str(), "00:00 / 00:01");
    CHECK_EQ_str(MusicModel::FormatPosition(151000, 225000).c_str(), "02:31 / 03:45");
    // pos 超 total 钳位
    CHECK_EQ_str(MusicModel::FormatPosition(300000, 225000).c_str(), "03:45 / 03:45");
    // 无总时长（dur=0，推流无歌词时 legacy 传 0/1）：只显示已播
    CHECK_EQ_str(MusicModel::FormatPosition(151000, 0).c_str(), "02:31");
    CHECK_EQ_str(MusicModel::FormatPosition(151000, 1).c_str(), "02:31");
    // >99 分钟自然扩位
    CHECK_EQ_str(MusicModel::FormatPosition(6000000, 0).c_str(), "100:00");

    // 千分比
    CHECK_EQ_int(MusicModel::ProgressPermille(0, 1000), 0);
    CHECK_EQ_int(MusicModel::ProgressPermille(500, 1000), 500);
    CHECK_EQ_int(MusicModel::ProgressPermille(1500, 1000), 1000);  // 钳位
    CHECK_EQ_int(MusicModel::ProgressPermille(100, 0), 0);         // 无总时长 = 0

    // 展示名：去目录去扩展名（大小写不敏感）
    CHECK_EQ_str(MusicModel::DisplayName("/sdcard/music/夜曲.mp3").c_str(), "夜曲");
    CHECK_EQ_str(MusicModel::DisplayName("/sdcard/music/稻香.WAV").c_str(), "稻香");
    CHECK_EQ_str(MusicModel::DisplayName("song.WaV").c_str(), "song");
    CHECK_EQ_str(MusicModel::DisplayName("/sdcard/music/live.ver.mp3").c_str(), "live.ver");
    CHECK_EQ_str(MusicModel::DisplayName("/sdcard/music/noext").c_str(), "noext");
    CHECK_EQ_str(MusicModel::DisplayName("").c_str(), "");
    CHECK_EQ_str(MusicModel::DisplayName(".mp3").c_str(), ".mp3");  // 纯扩展名不剥离

    // 状态行文案
    rlcd_ui::LocalMusicSnapshot snap;
    snap.state = rlcd_ui::LocalMusicState::kStopped;
    CHECK_EQ_str(MusicModel::StateText(snap), "已停止");
    snap.state = rlcd_ui::LocalMusicState::kPlaying;
    CHECK_EQ_str(MusicModel::StateText(snap), "播放中");
    snap.yielded = true;  // 让路中：播放态被会话压制
    CHECK_EQ_str(MusicModel::StateText(snap), "会话中 · 自动暂停");
    snap.state = rlcd_ui::LocalMusicState::kPaused;
    CHECK_EQ_str(MusicModel::StateText(snap), "已暂停");  // 手动暂停优先显示
    snap.yielded = false;
    CHECK_EQ_str(MusicModel::StateText(snap), "已暂停");

    // 空态文案（无卡 / 有卡无歌）
    CHECK_EQ_str(MusicModel::EmptyTitle(false), "未插入 SD 卡");
    CHECK_EQ_str(MusicModel::EmptyTitle(true), "music 目录暂无歌曲");
    CHECK(std::string(MusicModel::EmptyHintLine1(false)).find("/sdcard/music") !=
          std::string::npos);
    CHECK(std::string(MusicModel::EmptyHintLine2()).find("放首歌") != std::string::npos);
}

void TestMusicEnginePlayback() {
    using rlcd_ui::LocalMusicState;
    using rlcd_ui::MusicEngine;
    using rlcd_ui::MusicPlayMode;

    MusicEngine eng;
    CHECK(eng.state() == LocalMusicState::kStopped);
    CHECK_EQ_int(eng.track_count(), 0);
    CHECK_EQ_int(eng.selected(), 0);

    eng.SetTracks({"/sdcard/music/a.mp3", "/sdcard/music/b.mp3", "/sdcard/music/c.wav"});
    CHECK_EQ_int(eng.track_count(), 3);
    CHECK_EQ_int(eng.selected(), 0);

    // 选中位移动：环绕双向
    eng.MoveSelection(1);
    CHECK_EQ_int(eng.selected(), 1);
    eng.MoveSelection(-1);
    CHECK_EQ_int(eng.selected(), 0);
    eng.MoveSelection(-1);
    CHECK_EQ_int(eng.selected(), 2);  // 回绕
    eng.MoveSelection(1);
    CHECK_EQ_int(eng.selected(), 0);

    // PlayAt：越界拒绝；合法 → kPlaying、position=0、选中位同步、代数自增
    CHECK(!eng.PlayAt(5));
    CHECK(eng.state() == LocalMusicState::kStopped);
    const uint32_t gen0 = eng.generation();
    CHECK(eng.PlayAt(1));
    CHECK(eng.state() == LocalMusicState::kPlaying);
    CHECK_EQ_int(eng.playing_index(), 1);
    CHECK_EQ_int(eng.selected(), 1);
    CHECK_EQ_int(eng.position_ms(), 0);
    CHECK(eng.generation() != gen0);

    // 走时：Tick 推进 position；暂停冻结；恢复继续
    eng.SetTrackDuration(200000);
    eng.Tick(1500);
    CHECK_EQ_int(eng.position_ms(), 1500);
    eng.TogglePause();
    CHECK(eng.state() == LocalMusicState::kPaused);
    eng.Tick(5000);
    CHECK_EQ_int(eng.position_ms(), 1500);  // 暂停冻结
    eng.TogglePause();
    CHECK(eng.state() == LocalMusicState::kPlaying);
    eng.Tick(500);
    CHECK_EQ_int(eng.position_ms(), 2000);

    // 暂停不换代（同一文件续播）；手动下一曲换代并回绕重播
    const uint32_t gen_playing = eng.generation();
    eng.NextManual();
    CHECK(eng.generation() != gen_playing);
    CHECK_EQ_int(eng.playing_index(), 2);
    CHECK_EQ_int(eng.position_ms(), 0);
    CHECK_EQ_int(eng.duration_ms(), 0);  // 换曲时长清零（由播放侧重新测定）
    eng.NextManual();
    CHECK_EQ_int(eng.playing_index(), 0);  // 回绕

    // 手动下一曲在停止态 = 播放选中曲
    eng.Stop();
    CHECK(eng.state() == LocalMusicState::kStopped);
    CHECK_EQ_int(eng.playing_index(), -1);
    eng.SelectAt(2);
    eng.NextManual();
    CHECK(eng.state() == LocalMusicState::kPlaying);
    CHECK_EQ_int(eng.playing_index(), 2);

    // 快照一致性
    auto snap = eng.GetSnapshot();
    CHECK(snap.state == LocalMusicState::kPlaying);
    CHECK_EQ_int(snap.track_index, 2);
    CHECK_EQ_int(snap.selected, 2);
    CHECK_EQ_int(snap.track_count, 3);
    CHECK_EQ_str(snap.track_path.c_str(), "/sdcard/music/c.wav");
    CHECK_EQ_str(rlcd_ui::MusicModel::DisplayName(snap.track_path).c_str(), "c");
}

void TestMusicEngineTrackEndModes() {
    using rlcd_ui::LocalMusicState;
    using rlcd_ui::MusicEngine;
    using rlcd_ui::MusicPlayMode;

    // once：播完即停
    MusicEngine once;
    once.SetTracks({"a.mp3", "b.mp3"});
    once.SetMode(MusicPlayMode::kOnce);
    once.PlayAt(0);
    once.OnTrackEnded();
    CHECK(once.state() == LocalMusicState::kStopped);

    // next：自动切下一曲，末尾停止
    MusicEngine seq;
    seq.SetTracks({"a.mp3", "b.mp3"});
    seq.SetMode(MusicPlayMode::kNext);
    seq.PlayAt(0);
    seq.OnTrackEnded();
    CHECK(seq.state() == LocalMusicState::kPlaying);
    CHECK_EQ_int(seq.playing_index(), 1);
    CHECK_EQ_int(seq.position_ms(), 0);
    seq.OnTrackEnded();
    CHECK(seq.state() == LocalMusicState::kStopped);

    // loop：末尾回绕继续
    MusicEngine loop;
    loop.SetTracks({"a.mp3", "b.mp3"});
    CHECK(loop.mode() == MusicPlayMode::kLoop);  // 缺省列表循环
    loop.PlayAt(1);
    loop.OnTrackEnded();
    CHECK(loop.state() == LocalMusicState::kPlaying);
    CHECK_EQ_int(loop.playing_index(), 0);

    // 停止态 OnTrackEnded 无副作用（防御：任务退出竞态）
    loop.Stop();
    const uint32_t gen = loop.generation();
    loop.OnTrackEnded();
    CHECK(loop.state() == LocalMusicState::kStopped);
    CHECK_EQ_int(loop.generation(), gen);

    // 模式循环切换（CycleMode = NextMode 同序）
    CHECK(loop.CycleMode() == MusicPlayMode::kOnce);
    CHECK(loop.CycleMode() == MusicPlayMode::kNext);
    CHECK(loop.CycleMode() == MusicPlayMode::kLoop);
}

void TestMusicEngineYield() {
    using rlcd_ui::LocalMusicState;
    using rlcd_ui::MusicEngine;

    MusicEngine eng;
    eng.SetTracks({"a.mp3", "b.mp3"});
    eng.PlayAt(0);
    eng.Tick(1000);
    CHECK_EQ_int(eng.position_ms(), 1000);

    // 让路（对话/推流会话）：position 冻结、state 保持 kPlaying、快照可见
    eng.SetYielded(true);
    CHECK(eng.yielded());
    eng.Tick(5000);
    CHECK_EQ_int(eng.position_ms(), 1000);
    CHECK(eng.state() == LocalMusicState::kPlaying);
    auto snap = eng.GetSnapshot();
    CHECK(snap.yielded);
    CHECK_EQ_str(rlcd_ui::MusicModel::StateText(snap), "会话中 · 自动暂停");

    // 会话结束：自动恢复走时
    eng.SetYielded(false);
    eng.Tick(500);
    CHECK_EQ_int(eng.position_ms(), 1500);

    // 让路期间用户手动暂停 → 让路结束不自动恢复（用户意图优先）
    eng.SetYielded(true);
    eng.TogglePause();
    CHECK(eng.state() == LocalMusicState::kPaused);
    eng.SetYielded(false);
    eng.Tick(5000);
    CHECK_EQ_int(eng.position_ms(), 1500);  // 仍是暂停
    CHECK(eng.state() == LocalMusicState::kPaused);
    // 手动恢复后走时
    eng.TogglePause();
    eng.Tick(500);
    CHECK_EQ_int(eng.position_ms(), 2000);

    // 让路期间换曲（用户手动 Next）：允许——新曲以让路态待命，
    // 会话结束自动开播（真机解码任务在让路时不写 I2S）
    eng.SetYielded(true);
    eng.NextManual();  // playing 0 → 1
    CHECK_EQ_int(eng.playing_index(), 1);
    CHECK_EQ_int(eng.position_ms(), 0);
    eng.SetYielded(false);
    eng.Tick(300);
    CHECK_EQ_int(eng.position_ms(), 300);
}

void TestMusicEngineListMutation() {
    using rlcd_ui::LocalMusicState;
    using rlcd_ui::MusicEngine;

    MusicEngine eng;
    eng.SetTracks({"a.mp3", "b.mp3", "c.mp3"});
    eng.PlayAt(1);

    // 删除未播放曲目（在播放位之前）：播放位前移，播放不中断（不换代）
    const uint32_t gen = eng.generation();
    CHECK(eng.RemoveTrackAt(0));
    CHECK_EQ_int(eng.track_count(), 2);
    CHECK_EQ_int(eng.playing_index(), 0);  // b.mp3 现在是第 0 首
    CHECK_EQ_str(eng.current_track()->c_str(), "b.mp3");
    CHECK(eng.state() == LocalMusicState::kPlaying);
    CHECK_EQ_int(eng.generation(), gen);

    // 删除正在播放的曲目：停止（换代，任务关文件）
    CHECK(eng.RemoveTrackAt(0));
    CHECK(eng.state() == LocalMusicState::kStopped);
    CHECK_EQ_int(eng.playing_index(), -1);
    CHECK(eng.generation() != gen);
    CHECK_EQ_int(eng.track_count(), 1);

    // 选中位钳位：删到只剩 1 首时选中位不越界
    eng.SelectAt(0);
    CHECK(eng.RemoveTrackAt(0));
    CHECK_EQ_int(eng.track_count(), 0);
    CHECK_EQ_int(eng.selected(), 0);
    CHECK(eng.current_track() == nullptr);

    // 越界删除拒绝
    CHECK(!eng.RemoveTrackAt(0));

    // 空列表操作全部安全
    eng.MoveSelection(1);
    CHECK_EQ_int(eng.selected(), 0);
    CHECK(!eng.PlayAt(0));
    eng.NextManual();
    CHECK(eng.state() == LocalMusicState::kStopped);
    eng.OnTrackEnded();
    CHECK(eng.state() == LocalMusicState::kStopped);

    // 重扫保持正在播放曲目（按路径匹配）：列表顺序变化不中断播放
    eng.SetTracks({"x.mp3", "y.mp3", "z.mp3"});
    eng.PlayAt(2);  // z.mp3
    const uint32_t gen2 = eng.generation();
    eng.SetTracks({"y.mp3", "z.mp3"});  // x 被外部删除，z 还在（下标 2→1）
    CHECK_EQ_int(eng.track_count(), 2);
    CHECK_EQ_int(eng.playing_index(), 1);
    CHECK_EQ_str(eng.current_track()->c_str(), "z.mp3");
    CHECK(eng.state() == LocalMusicState::kPlaying);
    CHECK_EQ_int(eng.generation(), gen2);  // 曲目未变 → 不换代、文件续播
    eng.Tick(100);
    CHECK_EQ_int(eng.position_ms(), 100);

    // 重扫后正在播放的曲目消失 → 停止
    eng.SetTracks({"y.mp3"});
    CHECK(eng.state() == LocalMusicState::kStopped);
    CHECK_EQ_int(eng.playing_index(), -1);
}

// ==================== 19. micmap 内存守卫/堆核算（工单 29） ====================
//
// 断言接缝：rlcd_ui::host::micmap 纯判定段（ui/host/micmap_policy.h，设备与
// 宿主同一事实来源；heap_caps 采样在 control_plane.cc 设备侧，真机行为由 t29
// 烧录日志验证）。
// 契约来源（期望值取自工单 14 移交与工单 29 真机验证的实测现场，不复算实现）：
// - 阈值 = 工单 27 Comments 建议①的执行化，经 verify_a/b/c 现场标定 36KB/8KB：
//   r6 崩溃现场 internal free=30515（webcfg selftest 残留，DMA 分配失败 →
//   esp_codec_dev set_drv_fs STD 分支 *(int*)0=0 故意写空 → StoreProhibited
//   panic）必须拒绝；r6b 洁净现场 free=46087/largest=25600 与正常 idle
//   40659 必须放行（初版 40KB 曾误拒合法 idle 运行，下调至 36KB）。
// - 残留阈值 2KB：r6b 成功执行后 DMA 链滞留 −9628B（46087→36459）是双重释放
//   崩溃的前置签名，必须判定超标；正常波动（t25/t26 平台期零累积）不报。

void TestMicMapPreflightGuard() {
    using namespace rlcd_ui::host::micmap;

    // 阈值常量回归签名（工单 29 实测标定：r6 崩溃态 30515 拒绝、正常 idle
    // 40.6-46K 放行——初版 40KB 在 verify_c 现场两次误拒合法 idle 运行后下调；
    // largest 下限 8KB 强化碎片化防线，单块 DMA 需求仅 ~2KB）
    CHECK_EQ_int(kMinInternalFreeBytes, 36 * 1024);
    CHECK_EQ_int(kMinLargestBlockBytes, 8 * 1024);

    // r6 崩溃现场：webcfg selftest 残留后 free=30515 → 必须拒绝（当年即此态触发 panic）
    Preflight p = MicMapPreflight(30515, 15000);
    CHECK(!p.allowed);
    CHECK_EQ_str(p.reason, "internal_free");

    // r6b 洁净现场：free=46087 largest=25600 → 放行
    p = MicMapPreflight(46087, 25600);
    CHECK(p.allowed);
    CHECK(p.reason == nullptr);

    // verify_c 现场（2026-12-06）：正常 idle free=40659 → 必须放行（40KB 旧阈值曾误拒）
    p = MicMapPreflight(40659, 25600);
    CHECK(p.allowed);
    // verify_c 现场：webcfg selftest 残留 free=38599 largest=17408 → 放行
    // （与 r6 崩溃态 30515 的区别：余量仍足够 DMA 瞬时重分配 ~14KB）
    p = MicMapPreflight(38599, 17408);
    CHECK(p.allowed);

    // 边界：free 恰好 36KB → 放行；差 1 字节 → 拒绝
    p = MicMapPreflight(36 * 1024, 8192);
    CHECK(p.allowed);
    p = MicMapPreflight(36 * 1024 - 1, 8192);
    CHECK(!p.allowed);
    CHECK_EQ_str(p.reason, "internal_free");

    // 边界：总量够但最大连续块 <8KB（碎片化，r6 态的特征）→ 拒绝，reason 区分
    p = MicMapPreflight(50000, 8 * 1024 - 1);
    CHECK(!p.allowed);
    CHECK_EQ_str(p.reason, "largest_block");
    p = MicMapPreflight(50000, 8 * 1024);
    CHECK(p.allowed);
}

void TestMicMapHeapResidual() {
    using namespace rlcd_ui::host::micmap;

    // 阈值常量回归签名
    CHECK_EQ_int(kMaxHeapResidualBytes, 2 * 1024);

    // r6b 滞留签名：46087 → 36459（Δ=9628）→ 超标（须显式告警）
    CHECK(MicMapHeapResidualExceeded(46087, 36459));

    // 边界：残留恰 2048 → 不报；2049 → 报
    CHECK(!MicMapHeapResidualExceeded(46087, 46087 - 2048));
    CHECK(MicMapHeapResidualExceeded(46087, 46087 - 2049));

    // 结束态比开始态更宽裕（如中途 GC 了其他子系统）→ 不算残留
    CHECK(!MicMapHeapResidualExceeded(46087, 47000));
    // 零残留（修复目标态：DMA 链完整归还）
    CHECK(!MicMapHeapResidualExceeded(46087, 46087));
}

// ==================== 20. 图片浏览模型（工单 17） ====================
//
// 断言接缝：ui/apps/pics_model.h 纯函数（cover/contain 几何、列表窗口、
// 缩放+灰度、Floyd/Bayer 抖动、照片/图形分类、文件名过滤、解码预算规划）。
// 期望值全部为独立手算样例或契约性质，不复算实现：
// - 几何：整数交叉相乘比例；contain 不放大、cover 满幅居中裁剪；
// - 灰度：BT.601 整数系数 (77R+151G+28B+128)>>8（红 255→77、绿→150、蓝→28）；
// - 缩放：区域平均四舍五入（(sum + count/2)/count）；放大最近邻；
// - Floyd：1×4 全 128 灰 → [白,黑,白,黑]（系数 7/16 截断除法手算）；
// - Bayer：阈值 = 4×4 矩阵值*16+8，gray ≥ 阈值 → 白（均匀灰 8 → 仅 (0,0) 白；
//   均匀灰 136 → 9/16 白；128 → 8/16 白 = 50%）；
// - 分类：中间调(64..192)占比 ≥15% → 照片，否则图形。

void TestPicGeometryContain() {
    using rlcd_ui::PicComputeGeometry;
    using rlcd_ui::PicFit;

    // 横图 800×600 → 框 400×240：高受限（240/600 < 400/800），dst=320×240 水平居中
    rlcd_ui::PicGeometry g = PicComputeGeometry(800, 600, 400, 240, PicFit::kContain);
    CHECK_EQ_int(g.src_x, 0);
    CHECK_EQ_int(g.src_y, 0);
    CHECK_EQ_int(g.src_w, 800);
    CHECK_EQ_int(g.src_h, 600);
    CHECK_EQ_int(g.dst_w, 320);
    CHECK_EQ_int(g.dst_h, 240);
    CHECK_EQ_int(g.dst_x, 40);
    CHECK_EQ_int(g.dst_y, 0);

    // 更宽的图 900×300：宽受限（400/900 < 240/300），dst=400×133 垂直居中
    g = PicComputeGeometry(900, 300, 400, 240, PicFit::kContain);
    CHECK_EQ_int(g.dst_w, 400);
    CHECK_EQ_int(g.dst_h, 133);  // 300*400/900 = 133.33 → 133
    CHECK_EQ_int(g.dst_x, 0);
    CHECK_EQ_int(g.dst_y, 53);   // (240-133)/2

    // 小图不放大：100×50 原尺寸居中
    g = PicComputeGeometry(100, 50, 400, 240, PicFit::kContain);
    CHECK_EQ_int(g.dst_w, 100);
    CHECK_EQ_int(g.dst_h, 50);
    CHECK_EQ_int(g.dst_x, 150);
    CHECK_EQ_int(g.dst_y, 95);

    // 恰好等于框
    g = PicComputeGeometry(400, 240, 400, 240, PicFit::kContain);
    CHECK_EQ_int(g.dst_w, 400);
    CHECK_EQ_int(g.dst_h, 240);
    CHECK_EQ_int(g.dst_x, 0);
    CHECK_EQ_int(g.dst_y, 0);

    // 极端长宽比：1000×1 → dst_h 钳位 ≥1
    g = PicComputeGeometry(1000, 1, 400, 240, PicFit::kContain);
    CHECK_EQ_int(g.dst_w, 400);
    CHECK_EQ_int(g.dst_h, 1);
    CHECK_EQ_int(g.dst_y, 119);

    // 退化输入 → 全零几何
    g = PicComputeGeometry(0, 600, 400, 240, PicFit::kContain);
    CHECK_EQ_int(g.dst_w, 0);
    CHECK_EQ_int(g.dst_h, 0);
    g = PicComputeGeometry(800, 600, 400, 0, PicFit::kContain);
    CHECK_EQ_int(g.dst_w, 0);
    CHECK_EQ_int(g.dst_h, 0);
}

void TestPicGeometryCover() {
    using rlcd_ui::PicComputeGeometry;
    using rlcd_ui::PicFit;

    // 800×600 → 框 400×240（5:3）：源 4:3 更"高"，裁上下：crop=800×480，src_y=60
    rlcd_ui::PicGeometry g = PicComputeGeometry(800, 600, 400, 240, PicFit::kCover);
    CHECK_EQ_int(g.src_x, 0);
    CHECK_EQ_int(g.src_y, 60);
    CHECK_EQ_int(g.src_w, 800);
    CHECK_EQ_int(g.src_h, 480);
    CHECK_EQ_int(g.dst_w, 400);
    CHECK_EQ_int(g.dst_h, 240);
    CHECK_EQ_int(g.dst_x, 0);
    CHECK_EQ_int(g.dst_y, 0);

    // 竖图 300×900：裁成 300×180，src_y=(900-180)/2=360
    g = PicComputeGeometry(300, 900, 400, 240, PicFit::kCover);
    CHECK_EQ_int(g.src_x, 0);
    CHECK_EQ_int(g.src_y, 360);
    CHECK_EQ_int(g.src_w, 300);
    CHECK_EQ_int(g.src_h, 180);
    CHECK_EQ_int(g.dst_w, 400);
    CHECK_EQ_int(g.dst_h, 240);

    // 小图 100×100：crop=100×60（居中，src_y=20），目标满幅（放大由最近邻承担）
    g = PicComputeGeometry(100, 100, 400, 240, PicFit::kCover);
    CHECK_EQ_int(g.src_x, 0);
    CHECK_EQ_int(g.src_y, 20);
    CHECK_EQ_int(g.src_w, 100);
    CHECK_EQ_int(g.src_h, 60);
    CHECK_EQ_int(g.dst_w, 400);
    CHECK_EQ_int(g.dst_h, 240);

    // 退化输入 → 全零
    g = PicComputeGeometry(800, 0, 400, 240, PicFit::kCover);
    CHECK_EQ_int(g.dst_w, 0);
    CHECK_EQ_int(g.dst_h, 0);
}

void TestPicListWindow() {
    using rlcd_ui::PicListWindowStart;
    // 条目数 ≤ 行数：窗口恒 0
    CHECK_EQ_int(PicListWindowStart(5, 3, 7), 0);
    CHECK_EQ_int(PicListWindowStart(7, 6, 7), 0);
    // 20 条 7 行：选中行尽量居中，两端钳位
    CHECK_EQ_int(PicListWindowStart(20, 0, 7), 0);
    CHECK_EQ_int(PicListWindowStart(20, 3, 7), 0);   // 3-3=0
    CHECK_EQ_int(PicListWindowStart(20, 6, 7), 3);   // 6-3=3
    CHECK_EQ_int(PicListWindowStart(20, 10, 7), 7);  // 10-3=7
    CHECK_EQ_int(PicListWindowStart(20, 16, 7), 13); // 16-3=13 → 钳到 20-7
    CHECK_EQ_int(PicListWindowStart(20, 19, 7), 13);
    // 防御：空列表
    CHECK_EQ_int(PicListWindowStart(0, 0, 7), 0);
}

void TestPicFileNameFilter() {
    using rlcd_ui::PicIsJpegFileName;
    CHECK(PicIsJpegFileName("a.jpg"));
    CHECK(PicIsJpegFileName("A.JPG"));
    CHECK(PicIsJpegFileName("photo.jpeg"));
    CHECK(PicIsJpegFileName("PHOTO.JPEG"));
    CHECK(PicIsJpegFileName("x.JpG"));
    CHECK(PicIsJpegFileName("度假照片 001.JPG"));  // LFN 中文/空格
    CHECK(!PicIsJpegFileName("a.png"));
    CHECK(!PicIsJpegFileName("a.jpg.exe"));        // 多重扩展名伪装
    CHECK(!PicIsJpegFileName(".hidden.jpg"));      // 点文件（FAT 卷标/系统残留）
    CHECK(!PicIsJpegFileName("noext"));
    CHECK(!PicIsJpegFileName(""));
    CHECK(!PicIsJpegFileName("a.jpg "));           // 尾空格 ≠ 合法扩展名结尾
    CHECK(!PicIsJpegFileName("a.jpe"));
    CHECK(!PicIsJpegFileName("jpg"));
}

void TestPicToGrayScaled() {
    using rlcd_ui::PicComputeGeometry;
    using rlcd_ui::PicFit;
    using rlcd_ui::PicGeometry;
    using rlcd_ui::PicToGrayScaled;

    // --- 1:1 灰度转换（BT.601 整数系数，手算期望值） ---
    // 黑=0 白=255 红=(77*255+128)>>8=77 绿=(151*255+128)>>8=150 蓝=(28*255+128)>>8=28
    const uint8_t kPixels[5][3] = {
        {0, 0, 0}, {255, 255, 255}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255},
    };
    const uint8_t kExpected[5] = {0, 255, 77, 150, 28};
    for (int i = 0; i < 5; ++i) {
        PicGeometry g = PicComputeGeometry(1, 1, 1, 1, PicFit::kContain);
        uint8_t gray = 0xAA;
        PicToGrayScaled(kPixels[i], 1, 1, g, &gray);
        CHECK_EQ_int(gray, kExpected[i]);
    }

    // --- 2×2 → 1×1 区域平均：黑/白/128灰/64灰 → (0+255+128+64+2)/4 = 112 ---
    const uint8_t rgb2x2[12] = {
        0, 0, 0,         255, 255, 255,
        128, 128, 128,   64, 64, 64,
    };
    {
        PicGeometry g = PicComputeGeometry(2, 2, 1, 1, PicFit::kContain);
        CHECK_EQ_int(g.dst_w, 1);
        CHECK_EQ_int(g.dst_h, 1);
        uint8_t gray = 0;
        PicToGrayScaled(rgb2x2, 2, 2, g, &gray);
        CHECK_EQ_int(gray, 112);
    }

    // --- 2×2 → 4×4 最近邻放大（cover）：每个源像素铺满一个 2×2 象限 ---
    {
        PicGeometry g = PicComputeGeometry(2, 2, 4, 4, PicFit::kCover);
        CHECK_EQ_int(g.dst_w, 4);
        CHECK_EQ_int(g.dst_h, 4);
        uint8_t out[16] = {};
        PicToGrayScaled(rgb2x2, 2, 2, g, out);
        CHECK_EQ_int(out[0], 0);      // 左上象限 = 黑
        CHECK_EQ_int(out[1], 0);
        CHECK_EQ_int(out[4], 0);
        CHECK_EQ_int(out[5], 0);
        CHECK_EQ_int(out[3], 255);    // 右上象限 = 白
        CHECK_EQ_int(out[6], 255);
        CHECK_EQ_int(out[12], 128);   // 左下象限 = 128 灰
        CHECK_EQ_int(out[15], 64);    // 右下象限 = 64 灰
    }

    // --- cover 裁剪偏移取样：4×2 源（左半黑右半白）→ 2×2 框。
    //     crop = 居中 2 列（src_x=1 = 黑列+白列），dst 1:1 →
    //     输出列 0 = 源列 1（黑）、列 1 = 源列 2（白）---
    {
        uint8_t rgb4x2[24];
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 4; ++x) {
                uint8_t v = (x < 2) ? 0 : 255;
                rgb4x2[(y * 4 + x) * 3 + 0] = v;
                rgb4x2[(y * 4 + x) * 3 + 1] = v;
                rgb4x2[(y * 4 + x) * 3 + 2] = v;
            }
        }
        PicGeometry g = PicComputeGeometry(4, 2, 2, 2, PicFit::kCover);
        CHECK_EQ_int(g.src_x, 1);   // crop_w = 2*2/2=2 → src_x=(4-2)/2=1
        CHECK_EQ_int(g.src_w, 2);
        CHECK_EQ_int(g.dst_w, 2);
        CHECK_EQ_int(g.dst_h, 2);
        uint8_t out[4] = {};
        PicToGrayScaled(rgb4x2, 4, 2, g, out);
        CHECK_EQ_int(out[0], 0);    // (0,0) ← 源列 1 = 黑
        CHECK_EQ_int(out[1], 255);  // (1,0) ← 源列 2 = 白
        CHECK_EQ_int(out[2], 0);
        CHECK_EQ_int(out[3], 255);
    }

    // --- 区域平均：4×4 源（黑白列相间 x%2）→ 2×2 框，crop = 全图，
    //     每输出像素 = 2×2 区域（2黑2白）平均 = (510+2)/4 = 128 ---
    {
        uint8_t rgb4x4[48];
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                uint8_t v = (x % 2 == 0) ? 0 : 255;
                rgb4x4[(y * 4 + x) * 3 + 0] = v;
                rgb4x4[(y * 4 + x) * 3 + 1] = v;
                rgb4x4[(y * 4 + x) * 3 + 2] = v;
            }
        }
        PicGeometry g = PicComputeGeometry(4, 4, 2, 2, PicFit::kCover);
        CHECK_EQ_int(g.src_x, 0);
        CHECK_EQ_int(g.src_w, 4);
        uint8_t out[4] = {};
        PicToGrayScaled(rgb4x4, 4, 4, g, out);
        for (int i = 0; i < 4; ++i) {
            CHECK_EQ_int(out[i], 128);
        }
    }

    // --- 非法几何不写输出 ---
    {
        uint8_t gray = 0x5A;
        PicGeometry zero;  // 全零
        PicToGrayScaled(rgb2x2, 2, 2, zero, &gray);
        CHECK_EQ_int(gray, 0x5A);
    }
}

void TestPicDither() {
    using rlcd_ui::PicDitherBayer;
    using rlcd_ui::PicDitherFloyd;

    // --- Floyd：全黑/全白不变 ---
    {
        const int N = 16;
        std::vector<uint8_t> black(N, 0), white(N, 255), out(N, 0x5A);
        std::vector<int32_t> scratch(2 * 4);
        PicDitherFloyd(black.data(), 4, 4, out.data(), scratch.data());
        for (int i = 0; i < N; ++i) CHECK_EQ_int(out[i], 0);
        PicDitherFloyd(white.data(), 4, 4, out.data(), scratch.data());
        for (int i = 0; i < N; ++i) CHECK_EQ_int(out[i], 255);
    }

    // --- Floyd：1×4 均匀灰 128 → [白,黑,白,黑]（系数 7/16 截断除法手算：
    //     x0: 128≥128→白 e=-127 → 右邻 -889/16=-55；x1: 73→黑 e=73 → +511/16=31；
    //     x2: 159→白 e=-96 → -672/16=-42；x3: 86→黑） ---
    {
        const uint8_t strip[4] = {128, 128, 128, 128};
        uint8_t out[4] = {};
        std::vector<int32_t> scratch(2 * 4);
        PicDitherFloyd(strip, 4, 1, out, scratch.data());
        CHECK_EQ_int(out[0], 255);
        CHECK_EQ_int(out[1], 0);
        CHECK_EQ_int(out[2], 255);
        CHECK_EQ_int(out[3], 0);
    }

    // --- Floyd：确定性（同图同参两次逐字节一致）+ 原地安全 + 不改输入 ---
    {
        std::vector<uint8_t> gray(64 * 48);
        for (size_t i = 0; i < gray.size(); ++i) {
            gray[i] = static_cast<uint8_t>((i * 37) % 256);  // 确定性伪纹理
        }
        std::vector<uint8_t> copy = gray;
        std::vector<uint8_t> a(gray.size()), b(gray.size());
        std::vector<int32_t> scratch(2 * 64);
        PicDitherFloyd(gray.data(), 64, 48, a.data(), scratch.data());
        PicDitherFloyd(gray.data(), 64, 48, b.data(), scratch.data());
        CHECK(a == b);
        CHECK(gray == copy);  // 输入未被修改
        // 原地（out == gray 缓冲）与分离缓冲结果一致
        std::vector<uint8_t> inplace = copy;
        PicDitherFloyd(inplace.data(), 64, 48, inplace.data(), scratch.data());
        CHECK(inplace == a);
        // 输出只有 0/255 两值
        for (uint8_t v : a) CHECK(v == 0 || v == 255);
    }

    // --- Bayer：全黑/全白不变 ---
    {
        const int N = 16;
        std::vector<uint8_t> black(N, 0), white(N, 255), out(N, 0x5A);
        PicDitherBayer(black.data(), 4, 4, out.data());
        for (int i = 0; i < N; ++i) CHECK_EQ_int(out[i], 0);
        PicDitherBayer(white.data(), 4, 4, out.data());
        for (int i = 0; i < N; ++i) CHECK_EQ_int(out[i], 255);
    }

    // --- Bayer：阈值 = 矩阵值*16+8，矩阵值 0..15 各出现一次（4×4 周期）---
    // 均匀灰 8：仅阈值 8（矩阵值 0）的 (0,0) 为白
    {
        std::vector<uint8_t> gray(16, 8), out(16, 0x5A);
        PicDitherBayer(gray.data(), 4, 4, out.data());
        int whites = 0;
        for (int i = 0; i < 16; ++i) {
            if (out[i] == 255) ++whites;
        }
        CHECK_EQ_int(whites, 1);
        CHECK_EQ_int(out[0], 255);  // 矩阵值 0 在 (0,0)
    }
    // 均匀灰 136：矩阵值 ≤8 → 9/16 白
    {
        std::vector<uint8_t> gray(16, 136), out(16, 0);
        PicDitherBayer(gray.data(), 4, 4, out.data());
        int whites = 0;
        for (int i = 0; i < 16; ++i) {
            if (out[i] == 255) ++whites;
        }
        CHECK_EQ_int(whites, 9);
    }
    // 均匀灰 128（中灰）：矩阵值 ≤7 → 8/16 白 = 50% 占空比
    {
        std::vector<uint8_t> gray(16, 128), out(16, 0);
        PicDitherBayer(gray.data(), 4, 4, out.data());
        int whites = 0;
        for (int i = 0; i < 16; ++i) {
            if (out[i] == 255) ++whites;
        }
        CHECK_EQ_int(whites, 8);
    }
    // 确定性 + 原地安全
    {
        std::vector<uint8_t> gray(64 * 48);
        for (size_t i = 0; i < gray.size(); ++i) {
            gray[i] = static_cast<uint8_t>((i * 53) % 256);
        }
        std::vector<uint8_t> a(gray.size()), b(gray.size());
        PicDitherBayer(gray.data(), 64, 48, a.data());
        PicDitherBayer(gray.data(), 64, 48, b.data());
        CHECK(a == b);
        std::vector<uint8_t> inplace = gray;
        PicDitherBayer(inplace.data(), 64, 48, inplace.data());
        CHECK(inplace == a);
    }
}

void TestPicClassify() {
    using rlcd_ui::PicClass;
    using rlcd_ui::PicClassify;
    using rlcd_ui::PicDither;
    using rlcd_ui::PicResolveDither;

    // 平滑渐变（照片类）：中间调占比 ~50% → kPhoto
    {
        std::vector<uint8_t> grad(64 * 64);
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) {
                grad[y * 64 + x] = static_cast<uint8_t>(x * 4);  // 0..252
            }
        }
        CHECK(PicClassify(grad.data(), 64, 64) == PicClass::kPhoto);
    }
    // 双峰线稿（图形类）：90% 白 + 10% 黑，零中间调 → kGraphics
    {
        std::vector<uint8_t> lines(100 * 100, 255);
        for (int y = 90; y < 100; ++y) {
            for (int x = 0; x < 100; ++x) lines[y * 100 + x] = 0;
        }
        CHECK(PicClassify(lines.data(), 100, 100) == PicClass::kGraphics);
    }
    // 中间调占比 10%（< 15% 阈值）→ 仍判图形
    {
        std::vector<uint8_t> sparse(100 * 100, 255);
        for (int i = 0; i < 1000; ++i) sparse[i * 10] = 128;
        CHECK(PicClassify(sparse.data(), 100, 100) == PicClass::kGraphics);
    }
    // 空图 → 保守判图形
    CHECK(PicClassify(nullptr, 0, 0) == PicClass::kGraphics);

    // 自动解析：照片→Floyd，图形→Bayer；手动锁定不受分类影响
    CHECK(PicResolveDither(PicDither::kAuto, PicClass::kPhoto) == PicDither::kFloyd);
    CHECK(PicResolveDither(PicDither::kAuto, PicClass::kGraphics) == PicDither::kBayer);
    CHECK(PicResolveDither(PicDither::kFloyd, PicClass::kGraphics) == PicDither::kFloyd);
    CHECK(PicResolveDither(PicDither::kBayer, PicClass::kPhoto) == PicDither::kBayer);
}

void TestPicDecodeScalePlan() {
    using rlcd_ui::PicPlanDecodeScale8;

    // 小图整幅解码已在预算内 → 无需降采样
    {
        int sw = -1, sh = -1;
        CHECK(!PicPlanDecodeScale8(400, 300, 400, 244, 600000, &sw, &sh));
        CHECK_EQ_int(sw, -1);  // false 时不写输出
    }

    // 大图 2400×1800（整幅 RGB888 = 12.6MB）预算 600KB → 必须降采样，
    // 且满足契约性质：8 倍数 / ≥ ceil8(orig/8) / ≤ orig / 预算内
    {
        int sw = 0, sh = 0;
        CHECK(PicPlanDecodeScale8(2400, 1800, 400, 244, 600000, &sw, &sh));
        CHECK_EQ_int(sw % 8, 0);
        CHECK_EQ_int(sh % 8, 0);
        CHECK(sw >= 304);          // ceil8(ceil(2400/8)=300) = 304
        CHECK(sh >= 232);          // ceil8(ceil(1800/8)=225) = 232
        CHECK(sw <= 2400 && sh <= 1800);
        CHECK(static_cast<int64_t>(sw) * sh * 3 <= 600000);
    }

    // 预算小到 1/8 下限仍超 → 返回下限值（函数全定义；硬拒绝归调用方）
    {
        int sw = 0, sh = 0;
        CHECK(PicPlanDecodeScale8(2400, 1800, 400, 244, 100000, &sw, &sh));
        CHECK_EQ_int(sw, 304);
        CHECK_EQ_int(sh, 232);
    }

    // 退化输入 → false（不降采样；解码方按原尺寸处理或报错）
    {
        int sw = -1, sh = -1;
        CHECK(!PicPlanDecodeScale8(0, 100, 400, 244, 600000, &sw, &sh));
    }
}

void TestPicLabels() {
    using rlcd_ui::PicDither;
    using rlcd_ui::PicDitherModeLabel;
    using rlcd_ui::PicFit;
    using rlcd_ui::PicFitLabel;
    CHECK_EQ_str(PicFitLabel(PicFit::kContain), "适配");
    CHECK_EQ_str(PicFitLabel(PicFit::kCover), "填充");
    CHECK_EQ_str(PicDitherModeLabel(PicDither::kAuto), "自动");
    CHECK_EQ_str(PicDitherModeLabel(PicDither::kFloyd), "Floyd");
    CHECK_EQ_str(PicDitherModeLabel(PicDither::kBayer), "Bayer");
}

// 共享管线耗时实测（工单 17 性能验收的宿主侧数据；信息性输出非断言——
// 真机解码/上屏耗时由 PicStore/PicsPage 日志在带 SD 卡真机采集，见工单
// Comments 人工尾项）。1600×1200 RGB888 → contain 325×244 缩放灰度 + 分类
// + Floyd 抖动，与设备同一份源码（std::chrono 宿主墙钟）。
void TestPicPipelineTiming() {
    using namespace std::chrono;
    const int src_w = 1600, src_h = 1200;
    std::vector<uint8_t> rgb(static_cast<size_t>(src_w) * src_h * 3);
    for (size_t i = 0; i < rgb.size(); i += 3) {
        const size_t p = i / 3;
        const int x = static_cast<int>(p % src_w);
        const int y = static_cast<int>(p / src_w);
        rgb[i] = static_cast<uint8_t>((x * 180 / src_w + 30) & 0xFF);
        rgb[i + 1] = static_cast<uint8_t>((y * 180 / src_h + 30) & 0xFF);
        rgb[i + 2] = static_cast<uint8_t>(((x + y) * 90 / (src_w + src_h) + 40) & 0xFF);
    }
    const rlcd_ui::PicGeometry g =
        rlcd_ui::PicComputeGeometry(src_w, src_h, 400, 244, rlcd_ui::PicFit::kContain);
    std::vector<uint8_t> gray(static_cast<size_t>(g.dst_w) * g.dst_h);
    std::vector<int32_t> scratch(static_cast<size_t>(g.dst_w) * 2);

    const auto t0 = steady_clock::now();
    rlcd_ui::PicToGrayScaled(rgb.data(), src_w, src_h, g, gray.data());
    const auto t1 = steady_clock::now();
    const rlcd_ui::PicClass cls = rlcd_ui::PicClassify(gray.data(), g.dst_w, g.dst_h);
    const auto t2 = steady_clock::now();
    rlcd_ui::PicDitherFloyd(gray.data(), g.dst_w, g.dst_h, gray.data(), scratch.data());
    const auto t3 = steady_clock::now();

    const double ms_scale = duration_cast<microseconds>(t1 - t0).count() / 1000.0;
    const double ms_class = duration_cast<microseconds>(t2 - t1).count() / 1000.0;
    const double ms_dither = duration_cast<microseconds>(t3 - t2).count() / 1000.0;
    std::printf("pics pipeline timing (host): scale %d->%dx%d %.2fms, classify %.2fms, "
                "floyd %.2fms (class=%d)\n",
                src_w * src_h, g.dst_w, g.dst_h, ms_scale, ms_class, ms_dither,
                static_cast<int>(cls));
    // 仅 sanity：管线产出有效（非断言耗时阈值——宿主速度不代表设备）
    CHECK(g.dst_w > 0 && g.dst_h > 0);
}

}  // namespace

// ==================== 工单 16：录音机纯逻辑（RecorderModel） ====================
//
// 测试接缝（与工单 16 验收对应）：
// - WAV 头写入：44 字节 RIFF/WAVE/fmt/data 逐字节断言（独立事实源 = RIFF 规范
//   手工推算的字面量，非用实现反推）；
// - WAV 头解析：往返一致 + 坏头（魔数/长度/非 PCM）拒绝；
// - 序号滚动：rec_NNNN 递增取最大+1、空列表=1、非录音名忽略、9999 满员=-1；
// - 空间守卫：<2MB 拒录的边界（2MB-1 / 2MB）；
// - 时长上限：10 分钟强制收尾的边界（599999 / 600000）与 时长↔字节 换算；
// - 格式化：MM:SS / H:MM:SS、B/KB/MB、电平条段数钳位。

void TestRecorderWavHeaderBytes() {
    using rlcd_ui::RecorderModel;
    // 10 秒 16kHz/16bit/mono = 320000 字节数据段（手工推算的独立事实源）：
    // RIFF chunk size = 36 + 320000 = 320036 = 0x0004E224（小端 24 E2 04 00）
    const std::string h = RecorderModel::BuildWavHeader(320000);
    CHECK_EQ_int(h.size(), 44);
    const auto* b = reinterpret_cast<const uint8_t*>(h.data());
    CHECK(b[0] == 'R' && b[1] == 'I' && b[2] == 'F' && b[3] == 'F');
    CHECK(b[4] == 0x24 && b[5] == 0xE2 && b[6] == 0x04 && b[7] == 0x00);
    CHECK(b[8] == 'W' && b[9] == 'A' && b[10] == 'V' && b[11] == 'E');
    CHECK(b[12] == 'f' && b[13] == 'm' && b[14] == 't' && b[15] == ' ');
    CHECK(b[16] == 16 && b[17] == 0 && b[18] == 0 && b[19] == 0);   // fmt 段长
    CHECK(b[20] == 1 && b[21] == 0);                                  // PCM=1
    CHECK(b[22] == 1 && b[23] == 0);                                  // mono
    CHECK(b[24] == 0x80 && b[25] == 0x3E && b[26] == 0 && b[27] == 0);// 16000
    CHECK(b[28] == 0x00 && b[29] == 0x7D && b[30] == 0 && b[31] == 0);// 32000 B/s
    CHECK(b[32] == 2 && b[33] == 0);                                  // block align
    CHECK(b[34] == 16 && b[35] == 0);                                 // 16bit
    CHECK(b[36] == 'd' && b[37] == 'a' && b[38] == 't' && b[39] == 'a');
    CHECK(b[40] == 0x00 && b[41] == 0xE2 && b[42] == 0x04 && b[43] == 0x00);  // 320000

    // 0 字节数据段（占位头，收尾时回填）
    const std::string z = RecorderModel::BuildWavHeader(0);
    CHECK_EQ_int(z.size(), 44);
    CHECK(static_cast<uint8_t>(z[4]) == 36 && z[5] == 0 && z[6] == 0 && z[7] == 0);
    CHECK(z[40] == 0 && z[41] == 0 && z[42] == 0 && z[43] == 0);
}

void TestRecorderWavHeaderParse() {
    using rlcd_ui::RecorderModel;
    // 往返：不同数据段大小
    for (uint32_t size : {0u, 1u, 64000u, 0xFFFFFF00u}) {
        const std::string h = RecorderModel::BuildWavHeader(size);
        auto info = RecorderModel::ParseWavHeader(h.data(), h.size());
        CHECK(info.valid);
        CHECK_EQ_int(info.sample_rate, 16000);
        CHECK_EQ_int(info.channels, 1);
        CHECK_EQ_int(info.bits_per_sample, 16);
        CHECK_EQ_int(info.data_size, size);
    }
    // 坏头拒绝
    const std::string good = RecorderModel::BuildWavHeader(3200);
    CHECK(!RecorderModel::ParseWavHeader(good.data(), good.size() - 1).valid);  // 长度不足
    std::string magic = good;
    magic[0] = 'X';
    CHECK(!RecorderModel::ParseWavHeader(magic.data(), magic.size()).valid);    // RIFF 魔数坏
    std::string wave = good;
    wave[8] = 'x';
    CHECK(!RecorderModel::ParseWavHeader(wave.data(), wave.size()).valid);      // WAVE 魔数坏
    std::string fmt = good;
    fmt[20] = 3;  // audio_format=3（IEEE float）→ 非 PCM 拒绝
    CHECK(!RecorderModel::ParseWavHeader(fmt.data(), fmt.size()).valid);
    CHECK(!RecorderModel::ParseWavHeader(nullptr, 44).valid);
    CHECK(!RecorderModel::ParseWavHeader(good.data(), 0).valid);
}

// ===== WAV 头解析统一（工单 34 第 3 项：wav_format 单一实现） =====
// - 内存版：规范 44 字节头往返 / 坏头拒绝（RecorderModel::ParseWavHeader 契约不变）；
// - chunk 链走查：JUNK+LIST 附加 chunk（含奇数 pad）的音乐 WAV 形态
//  （合并前 music_player 解析器行为）；
// - FILE 版：完整文件不钳制；截断文件按 actual_size 钳制（= 原 fstat 分支语义）；
// - 真机两来源样本：rec_*.wav（录音机产物，只读）经 FILE/内存两入口解析，
//   字段逐一相等；样本目录缺失时提示跳过（不计失败，check_all 环境自适应）。
void TestWavFormatUnified() {
    using rlcd_ui::RecorderModel;

    // ---- 1. 内存版往返：BuildWavHeader 规范头（16kHz/16bit/mono）----
    for (uint32_t size : {0u, 320000u, 0xFFFFFF00u}) {
        const std::string h = RecorderModel::BuildWavHeader(size);
        const rlcd_ui::WavFormatInfo f = rlcd_ui::ParseWavHeaderMemory(h.data(), h.size());
        CHECK(f.valid);
        CHECK_EQ_int(f.channels, 1);
        CHECK_EQ_int(f.sample_rate, 16000);
        CHECK_EQ_int(f.byte_rate, 32000);
        CHECK_EQ_int(f.bits_per_sample, 16);
        CHECK_EQ_int(f.data_offset, 44);
        CHECK_EQ_int(f.data_size, size);
        // 公开契约 RecorderModel::ParseWavHeader（委托后）逐字段一致
        const auto r = RecorderModel::ParseWavHeader(h.data(), h.size());
        CHECK(r.valid == f.valid);
        CHECK_EQ_int(r.channels, f.channels);
        CHECK_EQ_int(r.sample_rate, f.sample_rate);
        CHECK_EQ_int(r.bits_per_sample, f.bits_per_sample);
        CHECK_EQ_int(r.data_size, f.data_size);
    }

    // ---- 2. 内存版坏头拒绝（与 RecorderModel 原固定偏移解析同判据）----
    {
        const std::string good = RecorderModel::BuildWavHeader(3200);
        CHECK(!rlcd_ui::ParseWavHeaderMemory(good.data(), good.size() - 1).valid);  // 长度不足
        std::string magic = good;
        magic[0] = 'X';
        CHECK(!rlcd_ui::ParseWavHeaderMemory(magic.data(), magic.size()).valid);    // RIFF 坏
        std::string wave = good;
        wave[8] = 'x';
        CHECK(!rlcd_ui::ParseWavHeaderMemory(wave.data(), wave.size()).valid);      // WAVE 坏
        std::string fmt = good;
        fmt[20] = 3;  // IEEE float → 非 PCM 拒绝
        CHECK(!rlcd_ui::ParseWavHeaderMemory(fmt.data(), fmt.size()).valid);
        CHECK(!rlcd_ui::ParseWavHeaderMemory(nullptr, 44).valid);
    }

    // ---- 3. chunk 链走查：JUNK（偶数）+ LIST（奇数带 pad）附加 chunk ----
    {
        auto put_u32 = [](std::string* s, uint32_t v) {
            s->push_back(static_cast<char>(v & 0xFF));
            s->push_back(static_cast<char>((v >> 8) & 0xFF));
            s->push_back(static_cast<char>((v >> 16) & 0xFF));
            s->push_back(static_cast<char>((v >> 24) & 0xFF));
        };
        auto put_u16 = [](std::string* s, uint16_t v) {
            s->push_back(static_cast<char>(v & 0xFF));
            s->push_back(static_cast<char>((v >> 8) & 0xFF));
        };
        std::string w;
        w.append("RIFF");
        put_u32(&w, 0);  // 总长回填占位
        w.append("WAVE");
        w.append("JUNK");                       // 偶数长度附加 chunk（无 pad）
        put_u32(&w, 6);
        w.append(6, '\0');
        w.append("fmt ");                       // 44.1kHz 立体声 16bit PCM（音乐侧形态）
        put_u32(&w, 16);
        put_u16(&w, 1);
        put_u16(&w, 2);
        put_u32(&w, 44100);
        put_u32(&w, 176400);
        put_u16(&w, 4);
        put_u16(&w, 16);
        w.append("LIST");                       // 奇数长度 → 1 字节 pad
        put_u32(&w, 5);
        w.append(5, 'x');
        w.push_back('\0');
        const uint32_t kDataSize = 1000;
        w.append("data");
        put_u32(&w, kDataSize);
        w.append(kDataSize, '\x01');
        for (int k = 0; k < 4; ++k) {           // 回填 RIFF 总长 = 文件长 - 8
            w[4 + k] = static_cast<char>((w.size() - 8) >> (8 * k));
        }
        const rlcd_ui::WavFormatInfo f = rlcd_ui::ParseWavHeaderMemory(w.data(), w.size());
        CHECK(f.valid);
        CHECK_EQ_int(f.channels, 2);
        CHECK_EQ_int(f.sample_rate, 44100);
        CHECK_EQ_int(f.byte_rate, 176400);
        CHECK_EQ_int(f.bits_per_sample, 16);
        // data 负载起点 = 12(RIFF头)+14(JUNK)+24(fmt)+14(LIST含pad)+8(data头) = 72
        CHECK_EQ_int(f.data_offset, 72);
        CHECK_EQ_int(f.data_size, kDataSize);
        // fmt 前出现 data（顺序违规）→ 无效
        std::string bad = "RIFF";
        put_u32(&bad, 36);
        bad.append("WAVE");
        bad.append("data");
        put_u32(&bad, 0);
        bad.append("fmt ");
        put_u32(&bad, 16);
        CHECK(!rlcd_ui::ParseWavHeaderMemory(bad.data(), bad.size()).valid);
    }

    // ---- 4. FILE 版：完整文件 + 截断钳制（tmpfile 临时盘文件）----
    {
        FILE* tf = std::tmpfile();
        CHECK(tf != nullptr);
        if (tf != nullptr) {
            const std::string h = RecorderModel::BuildWavHeader(3200);
            std::fwrite(h.data(), 1, h.size(), tf);
            const std::string payload(3200, '\x55');
            std::fwrite(payload.data(), 1, payload.size(), tf);
            std::fflush(tf);
            std::rewind(tf);
            const rlcd_ui::WavFormatInfo f = rlcd_ui::ParseWavHeaderFile(tf, 44 + 3200);
            CHECK(f.valid);
            CHECK_EQ_int(f.data_offset, 44);
            CHECK_EQ_int(f.data_size, 3200);  // 未截断：声明值原样
            std::fclose(tf);
        }
        FILE* tt = std::tmpfile();
        CHECK(tt != nullptr);
        if (tt != nullptr) {
            const std::string h = RecorderModel::BuildWavHeader(320000);
            std::fwrite(h.data(), 1, h.size(), tt);
            const std::string payload(1000, '\x77');  // 声明 320000 实写 1000 = 截断
            std::fwrite(payload.data(), 1, payload.size(), tt);
            std::fflush(tt);
            std::rewind(tt);
            const rlcd_ui::WavFormatInfo t = rlcd_ui::ParseWavHeaderFile(tt, 44 + 1000);
            CHECK(t.valid);
            CHECK_EQ_int(t.data_size, 1000);  // = 合并前 fstat 钳制分支语义
            std::rewind(tt);
            const rlcd_ui::WavFormatInfo n = rlcd_ui::ParseWavHeaderFile(tt, 0);
            CHECK(n.valid);
            CHECK_EQ_int(n.data_size, 320000);  // actual_size 未知 → 不钳制
            std::fclose(tt);
        }
        CHECK(!rlcd_ui::ParseWavHeaderFile(nullptr, 0).valid);
    }

    // ---- 4b. 畸形大 size 样本（工单 51 / 审计 P2：u32 回绕绕过截断钳制）----
    {
        auto put_u32 = [](std::string* s, uint32_t v) {
            s->push_back(static_cast<char>(v & 0xFF));
            s->push_back(static_cast<char>((v >> 8) & 0xFF));
            s->push_back(static_cast<char>((v >> 16) & 0xFF));
            s->push_back(static_cast<char>((v >> 24) & 0xFF));
        };
        auto put_u16 = [](std::string* s, uint16_t v) {
            s->push_back(static_cast<char>(v & 0xFF));
            s->push_back(static_cast<char>((v >> 8) & 0xFF));
        };
        // fmt(16) + data 声明 size=0xFFFFFFF0：offset(44)+size 在 u32 里回绕成
        // 0x1C——旧算式对任何 actual_size≥28 都不钳制，data_size 输出 4G-16 伪值
        std::string w;
        w.append("RIFF");
        put_u32(&w, 0xFFFFFFFFu);
        w.append("WAVE");
        w.append("fmt ");
        put_u32(&w, 16);
        put_u16(&w, 1);
        put_u16(&w, 1);
        put_u32(&w, 16000);
        put_u32(&w, 32000);
        put_u16(&w, 2);
        put_u16(&w, 16);
        w.append("data");
        put_u32(&w, 0xFFFFFFF0u);
        w.append(228, '\x33');  // 实际负载 228B（全文件 44+228=272）
        FILE* tf = std::tmpfile();
        CHECK(tf != nullptr);
        if (tf != nullptr) {
            std::fwrite(w.data(), 1, w.size(), tf);
            std::fflush(tf);
            std::rewind(tf);
            // a) data_end=44+0xFFFFFFF0（u64 不回绕）> actual 272 → 钳制剩余 228
            const rlcd_ui::WavFormatInfo a = rlcd_ui::ParseWavHeaderFile(tf, 272);
            CHECK(a.valid);
            CHECK_EQ_int(a.data_offset, 44);
            CHECK_EQ_int(a.data_size, 228);
            // b) actual < data_offset（声明负载起点越过 EOF）→ 畸形整体无效
            std::rewind(tf);
            CHECK(!rlcd_ui::ParseWavHeaderFile(tf, 30).valid);
            // c) actual == data_offset → 钳 0（保留"剩余为准"语义，valid）
            std::rewind(tf);
            const rlcd_ui::WavFormatInfo c = rlcd_ui::ParseWavHeaderFile(tf, 44);
            CHECK(c.valid);
            CHECK_EQ_int(c.data_size, 0);
            std::fclose(tf);
        }
        // d) 非 data chunk 巨大 size：跳过目标超 long 可表示范围 → 走查终止无效
        //   （旧式 u32 回绕成小值继续从伪位置扫描垃圾字节）
        std::string j;
        j.append("RIFF");
        put_u32(&j, 0xFFFFFFFFu);
        j.append("WAVE");
        j.append("JUNK");
        put_u32(&j, 0xFFFFFFF0u);
        j.append(8, '\0');
        const rlcd_ui::WavFormatInfo d = rlcd_ui::ParseWavHeaderMemory(j.data(), j.size());
        CHECK(!d.valid);
    }

    // ---- 5. 真机来源样本：rec_*.wav（录音机产物；目录只读，缺失时跳过）----
    {
        std::string dir;
        const char* env = std::getenv("RLCD_WAV_SAMPLES");
        if (env != nullptr && env[0] != '\0') {
            dir = env;
        }
        std::string probe = (dir.empty() ? std::string("test/testfile/record") : dir) +
                            "/rec_0001.wav";
        FILE* fp = std::fopen(probe.c_str(), "rb");
        if (fp == nullptr) {
            std::printf("[note] WAV 样本目录不可用（%s），真机样本断言跳过\n", probe.c_str());
        } else {
            std::fclose(fp);
            const std::string sample_dir =
                (dir.empty() ? std::string("test/testfile/record") : dir);
            int n_files = 0;
            DIR* d = opendir(sample_dir.c_str());
            CHECK(d != nullptr);
            if (d != nullptr) {
                for (struct dirent* e; (e = readdir(d)) != nullptr;) {
                    const std::string name = e->d_name;
                    if (name.size() < 4 || name.compare(name.size() - 4, 4, ".wav") != 0) {
                        continue;
                    }
                    const std::string path = sample_dir + "/" + name;
                    FILE* f2 = std::fopen(path.c_str(), "rb");
                    if (f2 == nullptr) continue;
                    // 文件大小用 fseek/ftell 探测（宿主 fstat(fileno) 不可靠，实测）
                    std::fseek(f2, 0, SEEK_END);
                    const long fsz = std::ftell(f2);
                    std::rewind(f2);
                    char head[44];
                    const size_t got = std::fread(head, 1, sizeof(head), f2);
                    std::rewind(f2);
                    const rlcd_ui::WavFormatInfo fv =
                        rlcd_ui::ParseWavHeaderFile(f2, fsz > 0 ? static_cast<uint64_t>(fsz) : 0);
                    std::fclose(f2);
                    ++n_files;
                    CHECK_EQ_int(got, 44);
                    CHECK(fv.valid);
                    CHECK_EQ_int(fv.sample_rate, 16000);  // 录音契约：16kHz/16bit/mono
                    CHECK_EQ_int(fv.channels, 1);
                    CHECK_EQ_int(fv.bits_per_sample, 16);
                    CHECK_EQ_int(fv.byte_rate, 32000);
                    CHECK_EQ_int(fv.data_offset, 44);
                    // 正常收尾的录音：FinalizeInTask 回填实际字节数 → 声明=文件长-44
                    CHECK(fsz >= 44);
                    CHECK_EQ_int(fv.data_size, static_cast<uint32_t>(fsz - 44));
                    // 内存版（recorder 回放同款 44 字节路径）与 FILE 版逐字段一致
                    const rlcd_ui::WavFormatInfo mv = rlcd_ui::ParseWavHeaderMemory(head, 44);
                    CHECK(mv.valid);
                    CHECK_EQ_int(mv.data_size, fv.data_size);
                    CHECK_EQ_int(mv.sample_rate, fv.sample_rate);
                    CHECK_EQ_int(mv.channels, fv.channels);
                    CHECK_EQ_int(mv.bits_per_sample, fv.bits_per_sample);
                    // 公开契约（RecorderModel）同结果
                    const auto rm = RecorderModel::ParseWavHeader(head, 44);
                    CHECK(rm.valid);
                    CHECK_EQ_int(rm.data_size, fv.data_size);
                }
                closedir(d);
            }
            CHECK(n_files >= 1);
            std::printf("[note] 真机 rec_*.wav 样本解析 %d 个（两来源入口一致）\n", n_files);
        }
    }
}


void TestRecorderNextFileIndex() {
    using rlcd_ui::RecorderModel;
    CHECK_EQ_int(RecorderModel::NextFileIndex({}), 1);
    CHECK_EQ_int(RecorderModel::NextFileIndex({"rec_0001.wav"}), 2);
    // 取最大+1（空洞不复用：删除 rec_0002 后新录音仍往后排，避免覆盖联想）
    CHECK_EQ_int(RecorderModel::NextFileIndex({"rec_0001.wav", "rec_0005.wav", "rec_0003.wav"}), 6);
    // 非录音文件名忽略（目录里的杂项不干扰序号）
    CHECK_EQ_int(RecorderModel::NextFileIndex({"notes.txt", "rec_x.wav", "REC_0002.WAV"}), 1);
    CHECK_EQ_int(RecorderModel::NextFileIndex({"rec_9999.wav"}), -1);  // 满员
    // 全量 1..9999 占满 → -1（序号滚动上界）
    std::vector<std::string> full;
    for (int i = 1; i <= 9999; ++i) {
        full.push_back(RecorderModel::FormatFileName(i));
    }
    CHECK_EQ_int(RecorderModel::NextFileIndex(full), -1);

    CHECK_EQ_str(RecorderModel::FormatFileName(1).c_str(), "rec_0001.wav");
    CHECK_EQ_str(RecorderModel::FormatFileName(42).c_str(), "rec_0042.wav");
    CHECK_EQ_str(RecorderModel::FormatFileName(9999).c_str(), "rec_9999.wav");
}

void TestRecorderSpaceAndTimeGuards() {
    using rlcd_ui::RecorderModel;
    // 空间守卫：<2MB 拒录（边界：恰好 2MB 允许）
    CHECK(!RecorderModel::HasSpace(2ull * 1024 * 1024 - 1));
    CHECK(RecorderModel::HasSpace(2ull * 1024 * 1024));
    CHECK(RecorderModel::HasSpace(16ull * 1024 * 1024 * 1024));
    // 时长上限：10 分钟强制收尾（边界）
    CHECK(!RecorderModel::ReachedTimeCap(RecorderModel::kMaxRecordingMs - 1));
    CHECK(RecorderModel::ReachedTimeCap(RecorderModel::kMaxRecordingMs));
    CHECK(RecorderModel::ReachedTimeCap(RecorderModel::kMaxRecordingMs + 1));
    // 时长↔字节换算（16kHz/16bit/mono = 32000 B/s，独立手算）
    CHECK_EQ_int(RecorderModel::DataSizeFromDurationMs(1000), 32000);
    CHECK_EQ_int(RecorderModel::DataSizeFromDurationMs(600000), 19200000);  // 10 分钟
    CHECK_EQ_int(RecorderModel::DataSizeFromDurationMs(31), 992);          // 截断
    CHECK_EQ_int(RecorderModel::DurationMsFromDataSize(32000), 1000);
    CHECK_EQ_int(RecorderModel::DurationMsFromDataSize(31999), 999);       // 截断
    CHECK_EQ_int(RecorderModel::DurationMsFromDataSize(19200000), 600000);
}

void TestRecorderFormatters() {
    using rlcd_ui::RecorderModel;
    // 时长：MM:SS；≥1 小时 H:MM:SS
    CHECK_EQ_str(RecorderModel::FormatDuration(0).c_str(), "00:00");
    CHECK_EQ_str(RecorderModel::FormatDuration(9).c_str(), "00:09");
    CHECK_EQ_str(RecorderModel::FormatDuration(65).c_str(), "01:05");
    CHECK_EQ_str(RecorderModel::FormatDuration(599).c_str(), "09:59");
    CHECK_EQ_str(RecorderModel::FormatDuration(600).c_str(), "10:00");
    CHECK_EQ_str(RecorderModel::FormatDuration(3599).c_str(), "59:59");
    CHECK_EQ_str(RecorderModel::FormatDuration(3600).c_str(), "1:00:00");
    CHECK_EQ_str(RecorderModel::FormatDuration(3661).c_str(), "1:01:01");
    // 大小：B / KB（整数）/ MB（1 位小数，≥10MB 整数）
    CHECK_EQ_str(RecorderModel::FormatSize(0).c_str(), "0B");
    CHECK_EQ_str(RecorderModel::FormatSize(512).c_str(), "512B");
    CHECK_EQ_str(RecorderModel::FormatSize(1023).c_str(), "1023B");
    CHECK_EQ_str(RecorderModel::FormatSize(1536).c_str(), "2KB");
    CHECK_EQ_str(RecorderModel::FormatSize(870400).c_str(), "850KB");
    CHECK_EQ_str(RecorderModel::FormatSize(2831155).c_str(), "2.7MB");
    CHECK_EQ_str(RecorderModel::FormatSize(19200044).c_str(), "18MB");
    // 电平条段数：四舍五入 + 钳位 [0, segments]
    CHECK_EQ_int(RecorderModel::LevelSegments(0, 20), 0);
    CHECK_EQ_int(RecorderModel::LevelSegments(100, 20), 20);
    CHECK_EQ_int(RecorderModel::LevelSegments(50, 20), 10);
    CHECK_EQ_int(RecorderModel::LevelSegments(4, 20), 1);    // 0.8 → 1
    CHECK_EQ_int(RecorderModel::LevelSegments(2, 20), 0);    // 0.4 → 0
    CHECK_EQ_int(RecorderModel::LevelSegments(150, 20), 20); // 越上界钳位
    CHECK_EQ_int(RecorderModel::LevelSegments(-5, 20), 0);   // 越下界钳位
}

void TestRecorderStateText() {
    using rlcd_ui::RecorderModel;
    using rlcd_ui::RecorderState;
    CHECK_EQ_str(RecorderModel::StateText(RecorderState::kIdle), "空闲");
    CHECK_EQ_str(RecorderModel::StateText(RecorderState::kRecording), "录音中");
    CHECK_EQ_str(RecorderModel::StateText(RecorderState::kPaused), "已暂停（对话中）");
    CHECK_EQ_str(RecorderModel::StateText(RecorderState::kPlaying), "播放中");
}

// ==================== 工单 39：JPEG 内容探测（PicProbeJpeg） ====================
//
// 独立事实源 = JPEG 规范（ITU T.81）段结构 + esp_new_jpeg README FAQ
//（"only support decoding baseline JPEG"）。测试向量复刻用户实测 4 文件
//（evidence/t38/）的头部模式：sample1/3 = SOF2 progressive、Sample4 = AVIF
// 改名 .jpg（ftyp box）、sample2 = SOF0 baseline（唯一能显示）。

namespace {

// 拼一个最小 JPEG 段序列：SOI + [可选段] + SOF + (SOS 截尾)
std::string MakeJpeg(uint8_t sof_marker, uint8_t precision, int w, int h,
                     uint8_t components, bool with_sos) {
    std::string s;
    auto put = [&](std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) s.push_back(static_cast<char>(b));
    };
    put({0xFF, 0xD8});                                   // SOI
    put({0xFF, 0xE0, 0x00, 0x10});                       // APP0 (JFIF, len=16)
    for (int i = 0; i < 14; ++i) put({0x00});            // APP0 负载
    put({0xFF, 0xDB, 0x00, 0x04, 0x00, 0x01});           // DQT 短段
    put({0xFF, sof_marker, 0x00, 0x11});                 // SOF len=17
    put({precision});
    put({static_cast<uint8_t>(h >> 8), static_cast<uint8_t>(h & 0xFF)});
    put({static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w & 0xFF)});
    put({components});
    for (int c = 0; c < components; ++c) put({static_cast<uint8_t>(c + 1), 0x11, 0x00});
    if (with_sos) put({0xFF, 0xDA, 0x00, 0x04, 0x00});   // SOS（熵数据起点）
    return s;
}

}  // namespace

void TestPicProbeJpegBaseline() {
    using rlcd_ui::PicJpegFlavor;
    using rlcd_ui::PicProbeJpeg;
    // sample2.jpg 模式：SOF0 8-bit 3 分量 701x438（用户实测唯一可显示）
    const std::string j = MakeJpeg(0xC0, 8, 701, 438, 3, true);
    const auto p = PicProbeJpeg(reinterpret_cast<const uint8_t*>(j.data()), j.size());
    CHECK(p.flavor == PicJpegFlavor::kBaseline);
    CHECK_EQ_int(p.width, 701);
    CHECK_EQ_int(p.height, 438);
    CHECK_EQ_int(p.precision, 8);
    CHECK_EQ_int(p.components, 3);
    CHECK_EQ_int(p.sof_marker, 0xC0);
    // 灰度（1 分量）baseline 同样可显示（esp_new_jpeg "one and three channels"）
    const std::string g = MakeJpeg(0xC0, 8, 64, 48, 1, true);
    CHECK(PicProbeJpeg(reinterpret_cast<const uint8_t*>(g.data()), g.size()).flavor ==
          PicJpegFlavor::kBaseline);
    CHECK_EQ_str(rlcd_ui::PicJpegFlavorMessage(PicJpegFlavor::kBaseline), "");
}

void TestPicProbeJpegProgressive() {
    using rlcd_ui::PicJpegFlavor;
    using rlcd_ui::PicProbeJpeg;
    // sample1.jpg 模式：SOF2 progressive 8-bit 3 分量 400x611
    const std::string j = MakeJpeg(0xC2, 8, 400, 611, 3, true);
    const auto p = PicProbeJpeg(reinterpret_cast<const uint8_t*>(j.data()), j.size());
    CHECK(p.flavor == PicJpegFlavor::kProgressive);
    CHECK_EQ_int(p.sof_marker, 0xC2);
    CHECK_EQ_int(p.width, 400);
    CHECK_EQ_int(p.height, 611);
    // 其它 SOF 变体：SOF1 扩展顺序 / SOF3 无损 / SOF9 算术编码
    const std::string s1 = MakeJpeg(0xC1, 8, 100, 100, 3, true);
    CHECK(PicProbeJpeg(reinterpret_cast<const uint8_t*>(s1.data()), s1.size()).flavor ==
          PicJpegFlavor::kUnsupportedSof);
    const std::string s3 = MakeJpeg(0xC3, 8, 100, 100, 3, true);
    CHECK(PicProbeJpeg(reinterpret_cast<const uint8_t*>(s3.data()), s3.size()).flavor ==
          PicJpegFlavor::kUnsupportedSof);
    const std::string s9 = MakeJpeg(0xC9, 8, 100, 100, 3, true);
    CHECK(PicProbeJpeg(reinterpret_cast<const uint8_t*>(s9.data()), s9.size()).flavor ==
          PicJpegFlavor::kUnsupportedSof);
}

void TestPicProbeJpegDepthAndComponents() {
    using rlcd_ui::PicJpegFlavor;
    using rlcd_ui::PicProbeJpeg;
    // 12-bit baseline（专业档）
    const std::string d12 = MakeJpeg(0xC0, 12, 100, 100, 3, true);
    CHECK(PicProbeJpeg(reinterpret_cast<const uint8_t*>(d12.data()), d12.size()).flavor ==
          PicJpegFlavor::kUnsupportedDepth);
    // CMYK 4 分量（印刷输出，SOF0）
    const std::string cmyk = MakeJpeg(0xC0, 8, 100, 100, 4, true);
    CHECK(PicProbeJpeg(reinterpret_cast<const uint8_t*>(cmyk.data()), cmyk.size()).flavor ==
          PicJpegFlavor::kUnsupportedComponents);
}

void TestPicProbeNotJpeg() {
    using rlcd_ui::PicJpegFlavor;
    using rlcd_ui::PicProbeJpeg;
    auto probe = [](const std::string& s) {
        return PicProbeJpeg(reinterpret_cast<const uint8_t*>(s.data()), s.size()).flavor;
    };
    // Sample4.jpg 模式：AVIF 改名（ISO-BMFF ftyp box，真实头部 24 字节）
    const std::string avif("\x00\x00\x00\x1c" "ftypavif" "\x00\x00\x00\x00" "mif1avif", 24);
    CHECK(probe(avif) == PicJpegFlavor::kNotJpegIsoBmff);
    // HEIC 同容器
    const std::string heic("\x00\x00\x00\x18" "ftypheic" "\x00\x00\x00\x00", 16);
    CHECK(probe(heic) == PicJpegFlavor::kNotJpegIsoBmff);
    // PNG / WebP / BMP / GIF / 未知（含内嵌 NUL 的必须显式传长度）
    CHECK(probe("\x89PNG\r\n\x1a\n----") == PicJpegFlavor::kNotJpegPng);
    const std::string webp("RIFF\x24\x00\x00\x00WEBPVP8 ", 16);
    CHECK(probe(webp) == PicJpegFlavor::kNotJpegWebp);
    CHECK(probe("BM\x36\x00\x00\x00") == PicJpegFlavor::kNotJpegBmpGif);
    CHECK(probe("GIF89a\x01\x00") == PicJpegFlavor::kNotJpegBmpGif);
    CHECK(probe("PK\x03\x04zipfile") == PicJpegFlavor::kNotJpegUnknown);
    // 文案非空且 ≤ 错误标签两行容量（360px/16px 字体 ≈ 44 半角）
    for (PicJpegFlavor f : {PicJpegFlavor::kProgressive, PicJpegFlavor::kNotJpegIsoBmff,
                            PicJpegFlavor::kNotJpegPng, PicJpegFlavor::kNotJpegWebp,
                            PicJpegFlavor::kNotJpegBmpGif, PicJpegFlavor::kNotJpegUnknown,
                            PicJpegFlavor::kUnsupportedSof, PicJpegFlavor::kUnsupportedDepth,
                            PicJpegFlavor::kUnsupportedComponents, PicJpegFlavor::kTruncated}) {
        const char* msg = rlcd_ui::PicJpegFlavorMessage(f);
        CHECK(msg != nullptr && msg[0] != '\0');
        CHECK(std::strlen(msg) <= 66);  // 22 全角 × 3 字节 UTF-8
    }
}

void TestPicProbeTruncated() {
    using rlcd_ui::PicJpegFlavor;
    using rlcd_ui::PicProbeJpeg;
    auto probe = [](const std::string& s) {
        return PicProbeJpeg(reinterpret_cast<const uint8_t*>(s.data()), s.size()).flavor;
    };
    CHECK(probe("") == PicJpegFlavor::kTruncated);
    CHECK(probe("\xFF") == PicJpegFlavor::kTruncated);
    // SOI 后直接 EOI（0 字节"图片"）
    CHECK(probe("\xFF\xD8\xFF\xD9") == PicJpegFlavor::kTruncated);
    // SOI 后段长截断（内嵌 NUL 显式传长度）
    const std::string seg_cut("\xFF\xD8\xFF\xE0\x00", 5);
    CHECK(probe(seg_cut) == PicJpegFlavor::kTruncated);
    // SOF 头被截（段长声明 17 但数据不足）
    const std::string cut = MakeJpeg(0xC0, 8, 100, 100, 3, true).substr(0, 30);
    CHECK(probe(cut) == PicJpegFlavor::kTruncated);
    // sim fixture broken.jpg 同类：非空但无 SOF → 优雅拒绝不崩溃
    CHECK(probe(std::string(512, '\x42')) == PicJpegFlavor::kNotJpegUnknown);
    CHECK(PicProbeJpeg(nullptr, 100).flavor == PicJpegFlavor::kTruncated);
}

// ==================== 21. 主页模型（工单 43：表情/几何/时钟带/状态行/规则引擎） ====================
//
// 断言接缝：FaceSpecFor 映射表全覆盖 + 未知回退、FaceGeometryFor 全情绪两尺寸
// 包围盒不越界（大小同体系）、ComposeClockTexts 两态文案 + 未同步/无天气降级、
// ComposeStatusRow 常驻/条件图标组合与固定顺序 + 行宽预算、HomeRuleSelect
// 优先级层与参数层、HasImminentSchedule 复用月历时间窗契约。
// 期望值来自工单 43 定稿规格（映射表/布局 ASCII/状态行规格），不复算实现。

void TestFaceSpecMapping() {
    using rlcd_ui::EyeStyle;
    using rlcd_ui::FaceExtra;
    using rlcd_ui::FaceSpecFor;
    using rlcd_ui::MouthStyle;

    CHECK_EQ_int(rlcd_ui::kFaceEmotionCount, 24);  // 21 基础 + 3 扩展

    // 全情绪清单逐个可查（映射表覆盖；未知回退仅对清单外名字生效）
    for (size_t i = 0; i < rlcd_ui::kFaceEmotionCount; ++i) {
        const std::string name = rlcd_ui::kFaceEmotions[i];
        const rlcd_ui::FaceSpec& spec = FaceSpecFor(name.c_str());
        // 每个命名情绪都有明确定义：要么与 neutral 有可辨差异，要么就是 neutral 自身
        const rlcd_ui::FaceSpec& neutral = FaceSpecFor("neutral");
        const bool is_neutral = (name == "neutral");
        const bool differs =
            spec.eye != neutral.eye || spec.eye_scale != neutral.eye_scale ||
            spec.eye_tilt != neutral.eye_tilt || spec.eye_dx != neutral.eye_dx ||
            spec.eye_dy != neutral.eye_dy || spec.eye_gap_scale != neutral.eye_gap_scale ||
            spec.wink != neutral.wink || spec.asym_eyes != neutral.asym_eyes ||
            spec.mouth != neutral.mouth || spec.mouth_scale != neutral.mouth_scale ||
            spec.extra != neutral.extra;
        CHECK(is_neutral || differs);
    }

    // 未知/空/null → neutral 规格（与 EmotionText"待命"回退同语义）
    CHECK(&FaceSpecFor("") == &FaceSpecFor("neutral"));
    CHECK(&FaceSpecFor(nullptr) == &FaceSpecFor("neutral"));
    CHECK(&FaceSpecFor("not_an_emotion") == &FaceSpecFor("neutral"));

    // 默认无嘴纪律：neutral/thinking 无嘴
    CHECK(FaceSpecFor("neutral").mouth == MouthStyle::kNone);
    CHECK(FaceSpecFor("thinking").mouth == MouthStyle::kNone);
    // 关键映射抽查（工单 43 定稿表）
    CHECK(FaceSpecFor("happy").mouth == MouthStyle::kSmile);
    CHECK(FaceSpecFor("laughing").eye == EyeStyle::kArcDown);
    CHECK(FaceSpecFor("laughing").mouth == MouthStyle::kOpen);
    CHECK(FaceSpecFor("crying").eye == EyeStyle::kArcUp);
    CHECK(FaceSpecFor("crying").extra == FaceExtra::kTear);
    CHECK(FaceSpecFor("winking").wink);
    CHECK(FaceSpecFor("cool").eye == EyeStyle::kBar);
    CHECK(FaceSpecFor("sleepy").extra == FaceExtra::kZzz);
    CHECK(FaceSpecFor("loving").extra == FaceExtra::kHeart);
    CHECK(FaceSpecFor("surprised").eye == EyeStyle::kDot);
    CHECK(FaceSpecFor("shocked").eye_scale > FaceSpecFor("surprised").eye_scale);
    CHECK(FaceSpecFor("silly").asym_eyes);
    CHECK(FaceSpecFor("angry").eye_tilt > 0);
    CHECK(FaceSpecFor("sad").eye_tilt < 0);
}

void TestFaceGeometry() {
    using rlcd_ui::FaceGeometryFor;
    using rlcd_ui::FaceSpecFor;
    using rlcd_ui::MouthStyle;

    const int sizes[] = {64, 96};  // 空闲态 / 对话态两尺寸
    for (int box : sizes) {
        for (size_t i = 0; i < rlcd_ui::kFaceEmotionCount; ++i) {
            const rlcd_ui::FaceGeometry g =
                FaceGeometryFor(FaceSpecFor(rlcd_ui::kFaceEmotions[i]), box);
            // 脸板占满 box
            CHECK_EQ_int(g.plate_w, box);
            CHECK_EQ_int(g.plate_h, box);
            CHECK(g.plate_radius > 0 && g.plate_radius <= box / 2);
            // 眼包围盒在 box 内
            CHECK(g.eye_lx >= 0 && g.eye_ly >= 0);
            CHECK(g.eye_lx + g.eye_lw <= box && g.eye_ly + g.eye_lh <= box);
            CHECK(g.eye_rx >= 0 && g.eye_ry >= 0);
            CHECK(g.eye_rx + g.eye_rw <= box && g.eye_ry + g.eye_rh <= box);
            CHECK(g.eye_lw > 0 && g.eye_lh > 0 && g.eye_rw > 0 && g.eye_rh > 0);
            // 嘴：无嘴 = 宽 0；有嘴在 box 内
            const bool has_mouth = (FaceSpecFor(rlcd_ui::kFaceEmotions[i]).mouth !=
                                    MouthStyle::kNone);
            if (!has_mouth) {
                CHECK_EQ_int(g.mouth_w, 0);
            } else {
                CHECK(g.mouth_w > 0 && g.mouth_h > 0);
                CHECK(g.mouth_x >= 0 && g.mouth_y >= 0);
                CHECK(g.mouth_x + g.mouth_w <= box && g.mouth_y + g.mouth_h <= box);
            }
            // 点缀在 box 内
            if (g.extra_size > 0) {
                CHECK(g.extra_x >= 0 && g.extra_y >= 0);
                CHECK(g.extra_x + g.extra_size <= box);
                CHECK(g.extra_y + g.extra_size <= box);
            }
        }
    }
    // 大小同体系：96px 眼宽 > 64px 眼宽（等比放大）
    const rlcd_ui::FaceGeometry small = FaceGeometryFor(FaceSpecFor("neutral"), 64);
    const rlcd_ui::FaceGeometry big = FaceGeometryFor(FaceSpecFor("neutral"), 96);
    CHECK(big.eye_lw > small.eye_lw);
    CHECK(big.eye_lh > small.eye_lh);
    // 非法 box 不崩（钳到 1）
    const rlcd_ui::FaceGeometry tiny = FaceGeometryFor(FaceSpecFor("neutral"), 0);
    CHECK(tiny.plate_w >= 1);
}

void TestHomeClockTexts() {
    using rlcd_ui::ComposeClockTexts;
    using rlcd_ui::ComposeClockTextsUnsynced;
    using rlcd_ui::HomeClockTexts;
    using rlcd_ui::WeatherNow;

    struct tm t {};
    t.tm_hour = 14;
    t.tm_min = 30;
    t.tm_wday = 0;       // Sun
    t.tm_year = 126;     // 2026
    t.tm_mon = 11;       // 12 月
    t.tm_mday = 13;

    WeatherNow w;
    w.valid = true;
    w.text = "晴";
    w.temp_c = 25.0f;
    w.sunrise = "06:32";
    w.sunset = "17:45";

    const HomeClockTexts x = ComposeClockTexts(t, true, w);
    CHECK_EQ_str(x.big_time.c_str(), "14:30");
    CHECK_EQ_str(x.date_line.c_str(), "Sun 2026-12-13");
    CHECK_EQ_str(x.small_line.c_str(), "14:30 Sun 12-13 晴 25°");
    CHECK_EQ_str(x.weather_chip.c_str(), "晴 25°");
    CHECK(x.sun_line.find("06:32") != std::string::npos);
    CHECK(x.sun_line.find("17:45") != std::string::npos);

    // 未同步降级：占位文案（PageChrome "--:--" 同纪律）
    const HomeClockTexts y = ComposeClockTextsUnsynced(w);
    CHECK_EQ_str(y.big_time.c_str(), "--:--");
    CHECK(y.small_line.find("--:--") == 0);
    CHECK(!y.weather_chip.empty());  // 天气部件与对时独立

    // 无天气数据：chip/sun 空，小态仅时间日期
    WeatherNow none;
    const HomeClockTexts z = ComposeClockTexts(t, true, none);
    CHECK(z.weather_chip.empty());
    CHECK(z.sun_line.empty());
    CHECK_EQ_str(z.small_line.c_str(), "14:30 Sun 12-13");

    // 负温格式化（weather_model 单一实现）
    WeatherNow cold;
    cold.valid = true;
    cold.temp_c = -9.4f;
    const HomeClockTexts c = ComposeClockTexts(t, true, cold);
    CHECK_EQ_str(c.weather_chip.c_str(), "-9°");
}

void TestStatusRowCompose() {
    using rlcd_ui::ComposeStatusRow;
    using rlcd_ui::StatusIconId;
    using rlcd_ui::StatusRowInputs;
    using rlcd_ui::StatusRowWidth;
    using rlcd_ui::WifiLevel;

    // 默认：仅常驻两图标（WiFi 满格 + 电池未知空文本）
    StatusRowInputs in;
    auto row = ComposeStatusRow(in);
    CHECK_EQ_int(row.size(), 2);
    CHECK(row[0].icon == StatusIconId::kWifi);
    CHECK_EQ_int(row[0].variant, 2);
    CHECK(row[1].icon == StatusIconId::kBattery);
    CHECK(row[1].text.empty());

    // 电池档位与 % 文本
    in.battery_percent = 85;
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row[1].variant, 2);
    CHECK_EQ_str(row[1].text.c_str(), "85%");
    in.battery_percent = 50;
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row[1].variant, 1);
    in.battery_percent = 10;
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row[1].variant, 0);
    in.charging = true;  // 充电优先（闪电）
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row[1].variant, 3);
    CHECK_EQ_str(row[1].text.c_str(), "10%");
    in.charging = false;

    // WiFi 三态
    in.wifi = WifiLevel::kOff;
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row[0].variant, 0);
    in.wifi = WifiLevel::kLow;
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row[0].variant, 1);
    in.wifi = WifiLevel::kGood;

    // 条件图标仅运行时出现，固定顺序 rec → webcfg → pomo
    in.battery_percent = 85;
    CHECK_EQ_int(ComposeStatusRow(in).size(), 2);
    in.recorder_active = true;
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row.size(), 3);
    CHECK(row[2].icon == StatusIconId::kRecorder);
    in.webcfg_running = true;
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row.size(), 4);
    CHECK(row[3].icon == StatusIconId::kWebcfg);
    in.pomodoro_active = true;
    row = ComposeStatusRow(in);
    CHECK_EQ_int(row.size(), 5);
    CHECK(row[4].icon == StatusIconId::kPomodoro);
    // 全态行宽不超屏（400 - 两侧余量）
    CHECK(StatusRowWidth(row) <= 400 - 16);
    // 停运行即消失
    in.recorder_active = in.webcfg_running = in.pomodoro_active = false;
    CHECK_EQ_int(ComposeStatusRow(in).size(), 2);
}

void TestHomeRuleEngine() {
    using rlcd_ui::HomeCenterMode;
    using rlcd_ui::HomeRuleInputs;
    using rlcd_ui::HomeRuleParams;
    using rlcd_ui::HomeRuleSelect;
    using rlcd_ui::kHomeComboDashboard;

    HomeRuleInputs in;
    HomeRuleParams params;
    // 默认层
    auto d = HomeRuleSelect(in, params);
    CHECK(d.mode == HomeCenterMode::kDefault);
    CHECK_EQ_str(d.combination_id, kHomeComboDashboard);
    // 优先级层 2：imminent
    in.has_imminent = true;
    d = HomeRuleSelect(in, params);
    CHECK(d.mode == HomeCenterMode::kImminent);
    // 优先级层 1 > 层 2：对话中压过 imminent
    in.chat_active = true;
    d = HomeRuleSelect(in, params);
    CHECK(d.mode == HomeCenterMode::kChat);
    in.has_imminent = false;
    d = HomeRuleSelect(in, params);
    CHECK(d.mode == HomeCenterMode::kChat);
    in.chat_active = false;
    // 参数层：禁用层级 → 降级
    in.chat_active = true;
    in.has_imminent = true;
    params.chat_layer_enabled = false;
    d = HomeRuleSelect(in, params);
    CHECK(d.mode == HomeCenterMode::kImminent);
    params.imminent_layer_enabled = false;
    d = HomeRuleSelect(in, params);
    CHECK(d.mode == HomeCenterMode::kDefault);
    // 参数层：默认组合可替换（未来新组合零改框架）
    params.default_combination = "combo_future";
    d = HomeRuleSelect(in, params);
    CHECK_EQ_str(d.combination_id, "combo_future");
    params.default_combination = nullptr;  // 空参数兜底
    d = HomeRuleSelect(in, params);
    CHECK_EQ_str(d.combination_id, kHomeComboDashboard);
}

void TestHasImminentSchedule() {
    using rlcd_ui::CalendarEvent;
    using rlcd_ui::CalendarNow;
    using rlcd_ui::HasImminentSchedule;

    const CalendarNow now = {2026, 12, 13, 14, 30};
    auto mk = [](int h, int mi, const char* c) {
        CalendarEvent e;
        e.year = 2026; e.month = 12; e.day = 13;
        e.hour = h; e.minute = mi; e.content = c;
        return e;
    };
    // 30 分钟后开始 → imminent
    CHECK(HasImminentSchedule({mk(15, 0, "开会")}, now));
    // 90 分钟后 → 不 imminent
    CHECK(!HasImminentSchedule({mk(16, 0, "晚会")}, now));
    // 全天条目永不 imminent
    CalendarEvent allday;
    allday.year = 2026; allday.month = 12; allday.day = 13;
    allday.hour = -1; allday.minute = -1; allday.content = "节气";
    CHECK(!HasImminentSchedule({allday}, now));
    // 已过时段不算（UpcomingIndices 滤过期）
    CHECK(!HasImminentSchedule({mk(14, 0, "已过")}, now));
    // 4 条外（仅看接下来 3 条）的 imminent 不命中
    std::vector<CalendarEvent> far = {mk(20, 0, "a"), mk(21, 0, "b"), mk(22, 0, "c"),
                                      mk(23, 0, "d")};
    CalendarEvent imm = mk(15, 10, "近");
    // imm 排第一时命中；放第四位（前三条占满窗口）不命中
    std::vector<CalendarEvent> with_imm = {imm, far[0], far[1], far[2]};
    CHECK(HasImminentSchedule(with_imm, now));
}

// ==================== 22. 备忘模型（工单 43：校验/显示窗口/格式化） ====================

void TestMemoModelValidate() {
    using rlcd_ui::MemoModel;

    CHECK(MemoModel::ValidateContent("买牛奶"));
    CHECK(MemoModel::ValidateContent("buy milk"));
    CHECK(!MemoModel::ValidateContent(""));
    CHECK(!MemoModel::ValidateContent("   "));
    CHECK(!MemoModel::ValidateContent(nullptr));
    // 48 字节上限（16 汉字）：边界内过、超界拒
    const std::string ok16(16, 'x');            // 16 ASCII 字节
    CHECK(MemoModel::ValidateContent(ok16.c_str()));
    std::string cjk16;
    for (int i = 0; i < 16; ++i) cjk16 += "买";  // 48 字节
    CHECK(MemoModel::ValidateContent(cjk16.c_str()));
    std::string cjk17 = cjk16 + "买";            // 51 字节
    CHECK(!MemoModel::ValidateContent(cjk17.c_str()));
    // 首尾空白清理
    CHECK_EQ_str(MemoModel::TrimContent("  买牛奶 \t").c_str(), "买牛奶");
    // 追加闸门：满 8 条拒
    std::vector<rlcd_ui::MemoItem> full(MemoModel::kMaxItems);
    CHECK(!MemoModel::CanAdd(full, "新条目"));
    full.pop_back();
    CHECK(MemoModel::CanAdd(full, "新条目"));
}

void TestMemoModelDisplay() {
    using rlcd_ui::MemoItem;
    using rlcd_ui::MemoModel;

    std::vector<MemoItem> items = {
        {"给妈打电话", false},
        {"交周报", true},       // 已完成 → 主页不显示
        {"买牛奶", false},
        {"修电脑", false},
    };
    // 未完成下标（插入序）
    const auto undone = MemoModel::UndoneIndices(items);
    CHECK_EQ_int(undone.size(), 3);
    CHECK_EQ_int(undone[0], 0);
    CHECK_EQ_int(undone[1], 2);
    CHECK_EQ_int(undone[2], 3);
    // 主页显示窗口（空闲 2 行）+ 溢出
    const auto home2 = MemoModel::HomeDisplayIndices(items, MemoModel::kHomeRowsIdle);
    CHECK_EQ_int(home2.size(), 2);
    CHECK_EQ_int(home2[1], 2);
    CHECK_EQ_int(MemoModel::HomeOverflowCount(items, MemoModel::kHomeRowsIdle), 1);
    // 对话态 5 行窗口：全显示、无溢出
    const auto home5 = MemoModel::HomeDisplayIndices(items, MemoModel::kHomeRowsChat);
    CHECK_EQ_int(home5.size(), 3);
    CHECK_EQ_int(MemoModel::HomeOverflowCount(items, MemoModel::kHomeRowsChat), 0);

    // 行格式化：主页 "· 内容" / App "[x]|[ ] 内容"
    CHECK_EQ_str(MemoModel::FormatHomeLine(items[0], 36).c_str(), "· 给妈打电话");
    CHECK_EQ_str(MemoModel::FormatAppLine(items[0], 44).c_str(), "[ ] 给妈打电话");
    CHECK_EQ_str(MemoModel::FormatAppLine(items[1], 44).c_str(), "[x] 交周报");
    // 截尾 UTF-8 边界（不切半字）：预算 6 字节 = 2 汉字
    CHECK_EQ_str(MemoModel::FormatHomeLine(items[0], 9).c_str(), "· 给妈");
    // list 文本：1 起始编号 + 完成标记
    const std::string list = MemoModel::FormatListText(items);
    CHECK(list.find("1. [ ] 给妈打电话") != std::string::npos);
    CHECK(list.find("2. [x] 交周报") != std::string::npos);
    CHECK(MemoModel::FormatListText({}).find("暂无备忘") != std::string::npos);
}

// ==================== 22b. 家长留言板纯逻辑（ParentBoardModel / 备忘来源） ====================

void TestParentBoardModelValidation() {
    using rlcd_ui::ParentBoardModel;
    std::string out;
    std::string err;

    // URL 归一化：scheme/host 小写、去尾部 '/'、保留路径大小写、端口保留
    CHECK(ParentBoardModel::NormalizeBaseUrl("http://192.168.1.10:8787/", &out, &err));
    CHECK_EQ_str(out.c_str(), "http://192.168.1.10:8787");
    CHECK(ParentBoardModel::NormalizeBaseUrl("https://board.example.com/base/", &out, &err));
    CHECK_EQ_str(out.c_str(), "https://board.example.com/base");
    CHECK(ParentBoardModel::NormalizeBaseUrl("  HTTPS://Board.Example.com:8443/Path/ ", &out,
                                             &err));
    CHECK_EQ_str(out.c_str(), "https://board.example.com:8443/Path");
    // 空/空白 = 清除配置
    CHECK(ParentBoardModel::NormalizeBaseUrl("", &out, &err));
    CHECK(out.empty());
    CHECK(ParentBoardModel::NormalizeBaseUrl("   ", &out, &err));
    CHECK(out.empty());
    // 拒绝非 http(s)/无主机/userinfo/query/fragment/空白/超长/坏端口
    for (const char* bad : {"ftp://host", "example.com", "http://", "https://user:pw@host",
                            "http://host/path?x=1", "http://host/#frag", "http://ho st",
                            "http://host/a b", "http://host:\n", "http://host:",
                            "http://host:99999", "http://host:abc", "http:///path"}) {
        out = "keep";
        CHECK(!ParentBoardModel::NormalizeBaseUrl(bad, &out, &err));
        CHECK(out == "keep");  // 失败不覆盖输出
    }
    const std::string too_long = "http://host/" + std::string(200, 'a');
    CHECK(!ParentBoardModel::NormalizeBaseUrl(too_long, &out, &err));

    // 令牌：8..64 可打印 ASCII，无空白/控制符/非 ASCII
    CHECK(ParentBoardModel::ValidateToken("12345678"));
    CHECK(ParentBoardModel::ValidateToken("dev-token-0123456789abcdef"));
    CHECK(ParentBoardModel::ValidateToken(std::string(64, 'a')));
    CHECK(!ParentBoardModel::ValidateToken(""));
    CHECK(!ParentBoardModel::ValidateToken("1234567"));
    CHECK(!ParentBoardModel::ValidateToken(std::string(65, 'a')));
    CHECK(!ParentBoardModel::ValidateToken("abcdefg h"));
    CHECK(!ParentBoardModel::ValidateToken("abcdefg\th"));
    CHECK(!ParentBoardModel::ValidateToken("令牌令牌令牌令牌"));

    // URL 组装（容忍尾部 '/'）
    CHECK_EQ_str(ParentBoardModel::BuildMessagesUrl("http://h:8787", 0).c_str(),
                 "http://h:8787/api/messages?since=0");
    CHECK_EQ_str(ParentBoardModel::BuildMessagesUrl("https://h/base/", 42).c_str(),
                 "https://h/base/api/messages?since=42");

    // 游标解析
    long long cur = -1;
    CHECK(ParentBoardModel::ParseCursor("", &cur));
    CHECK_EQ_int(cur, 0);
    CHECK(ParentBoardModel::ParseCursor(" 42 ", &cur));
    CHECK_EQ_int(cur, 42);
    CHECK(ParentBoardModel::ParseCursor("0042", &cur));
    CHECK_EQ_int(cur, 42);
    CHECK(!ParentBoardModel::ParseCursor("-1", &cur));
    CHECK(!ParentBoardModel::ParseCursor("1a", &cur));
    CHECK(!ParentBoardModel::ParseCursor("99999999999999999999", &cur));

    // 失败退避
    CHECK_EQ_int(ParentBoardModel::NextDelayMs(true, 9), 20000);
    CHECK_EQ_int(ParentBoardModel::NextDelayMs(false, 0), 20000);
    CHECK_EQ_int(ParentBoardModel::NextDelayMs(false, 1), 20000);
    CHECK_EQ_int(ParentBoardModel::NextDelayMs(false, 2), 40000);
    CHECK_EQ_int(ParentBoardModel::NextDelayMs(false, 3), 80000);
    CHECK_EQ_int(ParentBoardModel::NextDelayMs(false, 4), 160000);
    CHECK_EQ_int(ParentBoardModel::NextDelayMs(false, 5), 300000);
    CHECK_EQ_int(ParentBoardModel::NextDelayMs(false, 6), 300000);

    // 接收计划：正常多条
    auto plan = ParentBoardModel::PlanIngest({{2, "第二"}, {3, " 第三 "}}, 1, 5, 3);
    CHECK_EQ_int(plan.accepted.size(), 2);
    CHECK_EQ_int(plan.accepted[0].seq, 2);
    CHECK_EQ_str(plan.accepted[1].content.c_str(), "第三");
    CHECK_EQ_int(plan.next_cursor, 3);
    CHECK_EQ_int(plan.deferred, 0);
    CHECK_EQ_int(plan.skipped_invalid, 0);

    // 无效内容跳过并推进游标；48 字节边界接受
    std::string cjk48;
    for (int i = 0; i < 16; ++i) cjk48 += "买";
    std::string cjk51 = cjk48 + "买";
    plan = ParentBoardModel::PlanIngest({{2, "   "}, {3, cjk51}, {4, cjk48}}, 1, 5, 4);
    CHECK_EQ_int(plan.accepted.size(), 1);
    CHECK_EQ_int(plan.accepted[0].seq, 4);
    CHECK_EQ_str(plan.accepted[0].content.c_str(), cjk48.c_str());
    CHECK_EQ_int(plan.skipped_invalid, 2);
    CHECK_EQ_int(plan.next_cursor, 4);
    CHECK_EQ_int(plan.deferred, 0);

    // 容量不足（v2 策略 A）：不再暂缓，所有合法留言都进入 accepted 由设备覆盖写入
    plan = ParentBoardModel::PlanIngest({{2, "a"}, {3, "b"}, {4, "c"}}, 1, 1, 4);
    CHECK_EQ_int(plan.accepted.size(), 3);
    CHECK_EQ_int(plan.accepted[0].seq, 2);
    CHECK_EQ_int(plan.accepted[2].seq, 4);
    CHECK_EQ_int(plan.deferred, 0);
    CHECK_EQ_int(plan.next_cursor, 4);

    // 空消息 + 保留裁剪 → 游标推进到 latest；free_slots=0 也接收全部（覆盖）
    plan = ParentBoardModel::PlanIngest({}, 3, 5, 10);
    CHECK_EQ_int(plan.accepted.size(), 0);
    CHECK_EQ_int(plan.next_cursor, 10);
    plan = ParentBoardModel::PlanIngest({{4, "a"}}, 3, 0, 4);
    CHECK_EQ_int(plan.accepted.size(), 1);
    CHECK_EQ_int(plan.accepted[0].seq, 4);
    CHECK_EQ_int(plan.deferred, 0);
    CHECK_EQ_int(plan.next_cursor, 4);

    // 乱序/重复：按 seq 稳定处理，忽略 <= cursor 的旧消息
    plan = ParentBoardModel::PlanIngest({{4, "d"}, {2, "b"}, {2, "dup"}, {1, "old"}, {3, "c"}},
                                       1, 5, 4);
    CHECK_EQ_int(plan.accepted.size(), 3);
    CHECK_EQ_int(plan.accepted[0].seq, 2);
    CHECK_EQ_int(plan.accepted[1].seq, 3);
    CHECK_EQ_int(plan.accepted[2].seq, 4);
    CHECK_EQ_str(plan.accepted[0].content.c_str(), "b");
    CHECK_EQ_int(plan.next_cursor, 4);
}

void TestMemoParentOverwriteSelection() {
    using rlcd_ui::MemoItem;
    using rlcd_ui::MemoModel;
    const int kParent = MemoItem::kSourceParent;
    const int kUser = MemoItem::kSourceUser;

    CHECK_EQ_int(MemoModel::SelectParentOverwriteVictim({}), -1);
    // ① 最旧家长留言（含已勾选）：优先于更旧的普通未完成/已完成
    std::vector<MemoItem> a = {
        {"普通未完成", false, kUser},
        {"家长一", false, kParent},
        {"普通已完成", true, kUser},
        {"家长二", true, kParent},
        {"普通未完成2", false, kUser},
    };
    CHECK_EQ_int(MemoModel::SelectParentOverwriteVictim(a), 1);
    // 已勾选家长留言也先于普通已完成备忘
    std::vector<MemoItem> b = {
        {"普通已完成", true, kUser},
        {"普通未完成", false, kUser},
        {"家长已完成", true, kParent},
    };
    CHECK_EQ_int(MemoModel::SelectParentOverwriteVictim(b), 2);
    // ② 无家长留言 → 最旧已完成普通备忘
    std::vector<MemoItem> c = {
        {"普通未完成", false, kUser},
        {"普通已完成一", true, kUser},
        {"普通已完成二", true, kUser},
    };
    CHECK_EQ_int(MemoModel::SelectParentOverwriteVictim(c), 1);
    // ③ 无家长留言且无已完成 → 最旧未完成普通备忘
    std::vector<MemoItem> d = {
        {"普通未完成一", false, kUser},
        {"普通未完成二", false, kUser},
    };
    CHECK_EQ_int(MemoModel::SelectParentOverwriteVictim(d), 0);
    // 全部家长留言 → 最旧家长（含已完成）
    std::vector<MemoItem> e = {
        {"家长已完成", true, kParent},
        {"家长未完成", false, kParent},
    };
    CHECK_EQ_int(MemoModel::SelectParentOverwriteVictim(e), 0);
}

class MemoStoreSpy : public rlcd_ui::MemoStore {
public:
    int add_calls = 0;
    std::vector<rlcd_ui::MemoItem> items;
    std::vector<rlcd_ui::MemoItem> List() override { return items; }
    bool Add(const std::string& content) override {
        ++add_calls;
        items.push_back({content, false, rlcd_ui::MemoItem::kSourceUser});
        return true;
    }
    bool SetDone(size_t, bool) override { return true; }
    bool RemoveAt(size_t) override { return true; }
    void Clear() override { items.clear(); }
};

void TestMemoParentSource() {
    using rlcd_ui::MemoItem;
    using rlcd_ui::MemoModel;

    // MemoStore::AddFrom 默认实现委托 Add（既有 Mock/实现零改动兼容）
    MemoStoreSpy spy;
    CHECK(spy.AddFrom("x", MemoItem::kSourceParent));
    CHECK_EQ_int(spy.add_calls, 1);
    CHECK_EQ_int(spy.items.size(), 1);
    CHECK_EQ_str(spy.items[0].content.c_str(), "x");
    // AddParentMessage 默认实现委托 AddFrom（旧实现零改动兼容）
    CHECK(spy.AddParentMessage("y", nullptr));
    CHECK_EQ_int(spy.add_calls, 2);
    CHECK_EQ_int(spy.items.size(), 2);

    MemoItem normal{"普通一", false};
    CHECK_EQ_int(normal.source, MemoItem::kSourceUser);
    std::vector<MemoItem> items = {
        {"普通一", false, MemoItem::kSourceUser},
        {"家长一", false, MemoItem::kSourceParent},
        {"已完成普通", true, MemoItem::kSourceUser},
        {"家长二", false, MemoItem::kSourceParent},
        {"普通二", false, MemoItem::kSourceUser},
    };
    // 待机（空闲 2 行）：家长未完成项优先，最新在前
    const auto home2 = MemoModel::HomeDisplayIndices(items, MemoModel::kHomeRowsIdle);
    CHECK_EQ_int(home2.size(), 2);
    CHECK_EQ_int(home2[0], 3);
    CHECK_EQ_int(home2[1], 1);
    CHECK_EQ_int(MemoModel::HomeOverflowCount(items, MemoModel::kHomeRowsIdle), 2);
    // 对话态 5 行：家长（3,1）→ 普通（0,4）
    const auto home5 = MemoModel::HomeDisplayIndices(items, MemoModel::kHomeRowsChat);
    CHECK_EQ_int(home5.size(), 4);
    CHECK_EQ_int(home5[0], 3);
    CHECK_EQ_int(home5[1], 1);
    CHECK_EQ_int(home5[2], 0);
    CHECK_EQ_int(home5[3], 4);
    CHECK_EQ_int(MemoModel::HomeOverflowCount(items, MemoModel::kHomeRowsChat), 0);
    // 既有普通项顺序/格式不变；家长项带 "家· " 前缀
    CHECK_EQ_str(MemoModel::FormatHomeLine(items[0], 36).c_str(), "· 普通一");
    CHECK_EQ_str(MemoModel::FormatHomeLine(items[1], 36).c_str(), "家· 家长一");
    CHECK_EQ_str(MemoModel::FormatAppLine(items[0], 44).c_str(), "[ ] 普通一");
    CHECK_EQ_str(MemoModel::FormatAppLine(items[1], 44).c_str(), "[ ] 家· 家长一");
    CHECK_EQ_str(MemoModel::FormatAppLine(items[3], 44).c_str(), "[ ] 家· 家长二");
    // UTF-8 边界：budget=10 → "家· " 7B + 家 3B
    CHECK_EQ_str(MemoModel::FormatHomeLine(items[1], 10).c_str(), "家· 家");
    CHECK_EQ_str(MemoModel::FormatAppLine(MemoItem{"家长一", true, MemoItem::kSourceParent}, 44)
                     .c_str(),
                 "[x] 家· 家长一");
}

void TestParentBoardConfigKeys() {
    using Kind = WebConfigModel::KeyKind;
    CHECK(WebConfigModel::ClassifyKey("parent.url") == Kind::kText);
    CHECK(WebConfigModel::ClassifyKey("parent.token") == Kind::kText);
    CHECK(WebConfigModel::ClassifyKey("parent.enabled") == Kind::kText);

    const auto* ku = WebConfigModel::FindTextKey("parent.url");
    CHECK(ku != nullptr);
    CHECK_EQ_str(ku->ns, "parent");
    CHECK_EQ_str(ku->nvs_key, "url");
    CHECK_EQ_int(ku->max_len, 160);
    CHECK(!ku->secret);
    const auto* kt = WebConfigModel::FindTextKey("parent.token");
    CHECK(kt != nullptr);
    CHECK_EQ_str(kt->ns, "parent");
    CHECK_EQ_str(kt->nvs_key, "token");
    CHECK_EQ_int(kt->max_len, 64);
    CHECK(kt->secret);
    const auto* ke = WebConfigModel::FindTextKey("parent.enabled");
    CHECK(ke != nullptr);
    CHECK_EQ_str(ke->ns, "parent");
    CHECK_EQ_str(ke->nvs_key, "enabled");
    CHECK_EQ_int(ke->max_len, 1);
    CHECK(!ke->secret);
    for (const char* wk : {"parent.url", "parent.token", "parent.enabled"}) {
        const auto* tk = WebConfigModel::FindTextKey(wk);
        CHECK(tk != nullptr);
        CHECK(std::strlen(tk->nvs_key) <= 15);
        CHECK(std::strlen(tk->ns) <= 15);
        CHECK(WebConfigModel::TextKeysList().find(wk) != std::string::npos);
    }
    CHECK(WebConfigModel::IsSecretTextKey("parent.token"));
    CHECK(!WebConfigModel::IsSecretTextKey("parent.url"));
    CHECK(!WebConfigModel::IsSecretTextKey("parent.enabled"));

    FakeSettings store;
    std::string err;
    CHECK(WebConfigModel::SetTextValue(&store, "parent.url",
                                       " HTTPS://Board.Example.com:8443/Path/ ", &err));
    CHECK_EQ_str(store.strings[FakeSettings::Key("parent", "url")].c_str(),
                 "https://board.example.com:8443/Path");
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "parent.url").c_str(),
                 "https://board.example.com:8443/Path");
    // 非法 URL 拒写且旧值保留
    CHECK(!WebConfigModel::SetTextValue(&store, "parent.url", "ftp://bad", &err));
    CHECK(WebConfigModel::GetTextValue(&store, "parent.url") ==
          "https://board.example.com:8443/Path");
    // 令牌写入/掩码写回保护/清除
    CHECK(WebConfigModel::SetTextValue(&store, "parent.token",
                                       "dev-token-0123456789abcdef", &err));
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "parent.token").c_str(),
                 "dev-token-0123456789abcdef");
    CHECK(!WebConfigModel::SetTextValue(&store, "parent.token", "dev-***", &err));
    CHECK(!WebConfigModel::SetTextValue(&store, "parent.token", "short", &err));
    CHECK(WebConfigModel::GetTextValue(&store, "parent.token") == "dev-token-0123456789abcdef");
    CHECK(WebConfigModel::SetTextValue(&store, "parent.token", "", &err));
    CHECK(WebConfigModel::GetTextValue(&store, "parent.token").empty());
    // enabled 仅 0/1/空
    CHECK(WebConfigModel::SetTextValue(&store, "parent.enabled", "1", &err));
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "parent.enabled").c_str(), "1");
    CHECK(!WebConfigModel::SetTextValue(&store, "parent.enabled", "yes", &err));
    CHECK(WebConfigModel::SetTextValue(&store, "parent.enabled", "0", &err));
    CHECK_EQ_str(WebConfigModel::GetTextValue(&store, "parent.enabled").c_str(), "0");
    CHECK(WebConfigModel::SetTextValue(&store, "parent.enabled", "", &err));
    CHECK(WebConfigModel::GetTextValue(&store, "parent.enabled").empty());
}

// 工单 43：主页即对话页——粘性根页模式下对话结束不跳页（kExitChat 被抑制），
// 自动进入语义保留；非粘性（默认）行为零回归。
void TestChatFlowPolicySticky() {
    using rlcd_ui::ChatFlowPolicy;
    using Action = rlcd_ui::ChatFlowPolicy::Action;

    ChatFlowPolicy sticky;
    sticky.SetStickyChatPage(true);
    CHECK(sticky.sticky_chat_page());
    // 其它页对话激活 → 自动进入（语义保留）
    CHECK(sticky.OnTick(true, false) == Action::kEnterChat);
    CHECK(sticky.OnTick(true, true) == Action::kNone);
    // 对话结束 + 宽限期满 → 不返回 kExitChat（不跳页），清自动标记
    CHECK(sticky.OnTick(false, true) == Action::kNone);
    CHECK(sticky.OnTick(false, true) == Action::kNone);
    CHECK(sticky.OnTick(false, true) == Action::kNone);
    CHECK(!sticky.auto_entered());
    // 下一轮对话仍可自动进入
    CHECK(sticky.OnTick(true, false) == Action::kEnterChat);

    // 非粘性回归：默认策略宽限期满仍 kExitChat（工单 06 语义不变）
    ChatFlowPolicy plain;
    CHECK(plain.OnTick(true, false) == Action::kEnterChat);
    plain.OnTick(true, true);
    plain.OnTick(false, true);
    plain.OnTick(false, true);
    CHECK(plain.OnTick(false, true) == Action::kExitChat);
}

// 工单 50 回归：对话激活时用户本就停在对话页（工单 43 后主页即对话页，
// BOOT 双击原地进对话是最常见入口）→ 对话中第一次切页不得被自动进入顶回
// （旧版该路径 auto_entered_/suppressed_ 均不置位，首切必回弹；真机日志
// evidence/t50/repro1：89610 screen weather → 90430 chat flow auto enter home）。
void TestChatFlowPolicyNoBounceOnFirstLeave() {
    using rlcd_ui::ChatFlowPolicy;
    using Action = rlcd_ui::ChatFlowPolicy::Action;
    ChatFlowPolicy sticky;  // 设备形态：对话页=主页（粘性根页）
    sticky.SetStickyChatPage(true);

    // 用户停在对话页（主页）空闲
    CHECK(sticky.OnTick(false, true) == Action::kNone);
    // 双击原地进对话：激活且已在对话页 → 不触发 enter（合法）
    CHECK(sticky.OnTick(true, true) == Action::kNone);
    CHECK(sticky.OnTick(true, true) == Action::kNone);
    // 对话中第一次切页：用户显式导航优先 → 不回弹（旧版此处返回 kEnterChat）
    CHECK(sticky.OnTick(true, false) == Action::kNone);
    CHECK(sticky.suppressed());
    // 本轮对话内继续切页同样不拉回
    CHECK(sticky.OnTick(true, false) == Action::kNone);
    CHECK(sticky.OnTick(true, false) == Action::kNone);
    // 对话结束（用户在别页）→ suppress 解除
    CHECK(sticky.OnTick(false, false) == Action::kNone);
    CHECK(!sticky.suppressed());
    // 新一轮对话、用户在别页 → 自动进入依旧触发（合法语义保留）
    CHECK(sticky.OnTick(true, false) == Action::kEnterChat);
    // 自动进入后切页 → 仍 suppress（auto_entered_ 老路径零回归）
    CHECK(sticky.OnTick(true, true) == Action::kNone);
    CHECK(sticky.OnTick(true, false) == Action::kNone);
    CHECK(sticky.suppressed());
}


// ==================== 23. 24h 折线图模型（工单 44）：Y 轴自适应刻度 / 坐标映射 / 标签抽稀 ====================
// （段号注：工单 43 合并占用 §21/§22，本段按"后来者让位"惯例顺延为 §23）
// 期望值全部手工核算（独立事实源）：几何契约见 hour_chart_model.h 头注释。

void TestHourChartScale() {
    using rlcd_ui::HourChartModel;
    int lo = 0, hi = 0, step = 0;
    // 常规区间 8..14：span=6 → step2，端点已是 2 的整数倍不扩张
    HourChartModel::NiceScale(8.0f, 14.0f, &lo, &hi, &step);
    CHECK_EQ_int(lo, 8); CHECK_EQ_int(hi, 14); CHECK_EQ_int(step, 2);
    // 恒温 12..12：span=1 → step1，零跨度（TempToY 走中线分支）
    HourChartModel::NiceScale(12.0f, 12.0f, &lo, &hi, &step);
    CHECK_EQ_int(lo, 12); CHECK_EQ_int(hi, 12); CHECK_EQ_int(step, 1);
    // 全零下 -9..-2：span=7 → step2；floor(-9/2)*2=-10（向下取整到步长倍数）
    HourChartModel::NiceScale(-9.0f, -2.0f, &lo, &hi, &step);
    CHECK_EQ_int(lo, -10); CHECK_EQ_int(hi, -2); CHECK_EQ_int(step, 2);
    // 极值跨度 -9..40：span=49 → step10 → [-10,40]
    HourChartModel::NiceScale(-9.0f, 40.0f, &lo, &hi, &step);
    CHECK_EQ_int(lo, -10); CHECK_EQ_int(hi, 40); CHECK_EQ_int(step, 10);
    // 小数温度 5.4..9.2：span=ceil(9.2)-floor(5.4)=10-5=5 → step2 → [4,10]
    HourChartModel::NiceScale(5.4f, 9.2f, &lo, &hi, &step);
    CHECK_EQ_int(lo, 4); CHECK_EQ_int(hi, 10); CHECK_EQ_int(step, 2);
    // 大跨度 step5 档：0..15 → span15 → step5 → [0,15]
    HourChartModel::NiceScale(0.0f, 15.0f, &lo, &hi, &step);
    CHECK_EQ_int(lo, 0); CHECK_EQ_int(hi, 15); CHECK_EQ_int(step, 5);
    // 入参颠倒（防御）：按 [min,max] 归一处理
    HourChartModel::NiceScale(14.0f, 8.0f, &lo, &hi, &step);
    CHECK_EQ_int(lo, 8); CHECK_EQ_int(hi, 14); CHECK_EQ_int(step, 2);
}

void TestHourChartMapping() {
    using rlcd_ui::HourChartModel;
    // 温度→y：区间 [8,14] 映射到 top=0,h=44 → 14→y0（顶）、8→y44（底）、11→中线 y22
    CHECK_EQ_int(HourChartModel::TempToY(14.0f, 8, 14, 0, 44), 0);
    CHECK_EQ_int(HourChartModel::TempToY(8.0f, 8, 14, 0, 44), 44);
    CHECK_EQ_int(HourChartModel::TempToY(11.0f, 8, 14, 0, 44), 22);
    // 非零 top 平移：区间 [8,14] top=212,h=44 → 14→212、8→256
    CHECK_EQ_int(HourChartModel::TempToY(14.0f, 8, 14, 212, 44), 212);
    CHECK_EQ_int(HourChartModel::TempToY(8.0f, 8, 14, 212, 44), 256);
    // 恒温（scale 零跨度）→ 绘图区中线
    CHECK_EQ_int(HourChartModel::TempToY(12.0f, 12, 12, 0, 44), 22);
    // 越界温度夹取到绘图区（防御，正常经 NiceScale 不会发生）
    CHECK_EQ_int(HourChartModel::TempToY(20.0f, 8, 14, 0, 44), 0);
    CHECK_EQ_int(HourChartModel::TempToY(0.0f, 8, 14, 0, 44), 44);
    // 负温区间 [-10,-2]：-2→顶、-10→底、-6→中线
    CHECK_EQ_int(HourChartModel::TempToY(-2.0f, -10, -2, 0, 44), 0);
    CHECK_EQ_int(HourChartModel::TempToY(-10.0f, -10, -2, 0, 44), 44);
    CHECK_EQ_int(HourChartModel::TempToY(-6.0f, -10, -2, 0, 44), 22);

    // 索引→x：24 样本 x0=4 w=384 → 槽宽 16，取槽中心：i0→12、i23→380
    CHECK_EQ_int(HourChartModel::IndexToX(0, 24, 4, 384), 12);
    CHECK_EQ_int(HourChartModel::IndexToX(3, 24, 4, 384), 60);
    CHECK_EQ_int(HourChartModel::IndexToX(23, 24, 4, 384), 380);
    // count<=0 防御 → x0
    CHECK_EQ_int(HourChartModel::IndexToX(0, 0, 4, 384), 4);
}

void TestHourChartNowMarker() {
    using rlcd_ui::HourChartModel;
    // base=10（首样本 10 时），现在 13:30 → f=3.5 → x = 4 + 16*(3.5+0.5) = 68
    CHECK_EQ_int(HourChartModel::NowToX(10, 13, 30, 24, 4, 384), 68);
    // 整点 13:00 与 IndexToX(3) 一致（标记压在样本点上）
    CHECK_EQ_int(HourChartModel::NowToX(10, 13, 0, 24, 4, 384),
                 HourChartModel::IndexToX(3, 24, 4, 384));
    // 跨零点：base=22，现在 01:15 → diff=3 → f=3.25 → x = 4 + 16*3.75 = 64
    CHECK_EQ_int(HourChartModel::NowToX(22, 1, 15, 24, 4, 384), 64);
    // 现在早于 base（时钟落后于数据首条）→ -1 隐藏（diff=23 > 12）
    CHECK_EQ_int(HourChartModel::NowToX(10, 9, 59, 24, 4, 384), -1);
    // 数据窗只有 6 条（base=10 → 至 15 时），现在 17 时 → 超出窗 -1
    CHECK_EQ_int(HourChartModel::NowToX(10, 17, 0, 6, 4, 384), -1);
    // 分钟非法（负）按 0 处理
    CHECK_EQ_int(HourChartModel::NowToX(10, 10, -5, 24, 4, 384), 12);
    // count<=0 → -1
    CHECK_EQ_int(HourChartModel::NowToX(10, 10, 0, 0, 4, 384), -1);
}

void TestHourChartPopAndLabels() {
    using rlcd_ui::HourChartModel;
    // 降水概率→柱高（0..100% 线性比例到 0..max_h，四舍五入）
    CHECK_EQ_int(HourChartModel::PopToBarH(0, 14), 0);
    CHECK_EQ_int(HourChartModel::PopToBarH(50, 14), 7);
    CHECK_EQ_int(HourChartModel::PopToBarH(100, 14), 14);
    CHECK_EQ_int(HourChartModel::PopToBarH(10, 14), 1);   // 1.4 → 1
    CHECK_EQ_int(HourChartModel::PopToBarH(150, 14), 14); // 越界夹取
    CHECK_EQ_int(HourChartModel::PopToBarH(-5, 14), 0);   // 负值按 0
    // 标签抽稀：每 3h 一个（0/3/6/.../21）
    CHECK(HourChartModel::IsLabelIndex(0));
    CHECK(!HourChartModel::IsLabelIndex(1));
    CHECK(HourChartModel::IsLabelIndex(3));
    CHECK(HourChartModel::IsLabelIndex(21));
    CHECK(!HourChartModel::IsLabelIndex(23));
    // 标签文案 "HH"（两位补零，mod 24 归一）
    char buf[8];
    HourChartModel::FormatHourLabel(9, buf, sizeof(buf));
    CHECK_EQ_str(buf, "09");
    HourChartModel::FormatHourLabel(0, buf, sizeof(buf));
    CHECK_EQ_str(buf, "00");
    HourChartModel::FormatHourLabel(23, buf, sizeof(buf));
    CHECK_EQ_str(buf, "23");
    HourChartModel::FormatHourLabel(25, buf, sizeof(buf));
    CHECK_EQ_str(buf, "01");
    // buf 太小 → 不写半截（返回不崩溃，内容置空）
    char tiny[2];
    HourChartModel::FormatHourLabel(9, tiny, sizeof(tiny));
    CHECK_EQ_str(tiny, "");
}

void TestHourChartExtremes() {
    using rlcd_ui::HourChartModel;
    auto mk = [](int hour, float temp, int pop) {
        rlcd_ui::WeatherHour h;
        h.hour = hour; h.temp_c = temp; h.pop = pop;
        return h;
    };
    std::vector<rlcd_ui::WeatherHour> hours = {
        mk(10, 12.0f, 0), mk(11, 13.0f, 10), mk(12, 14.0f, 20),
        mk(13, -9.0f, 80), mk(14, 40.0f, 0), mk(15, 15.0f, 100),
    };
    CHECK_EQ_int(HourChartModel::ArgMaxTemp(hours), 4);  // 40° 首现
    CHECK_EQ_int(HourChartModel::ArgMinTemp(hours), 3);  // -9° 首现
    // 平票取首现
    std::vector<rlcd_ui::WeatherHour> flat = {mk(0, 5.0f, 0), mk(1, 5.0f, 0),
                                              mk(2, 3.0f, 0), mk(3, 3.0f, 0)};
    CHECK_EQ_int(HourChartModel::ArgMaxTemp(flat), 0);
    CHECK_EQ_int(HourChartModel::ArgMinTemp(flat), 2);
    // 空 → -1
    CHECK_EQ_int(HourChartModel::ArgMaxTemp({}), -1);
    CHECK_EQ_int(HourChartModel::ArgMinTemp({}), -1);
}

// ==================== 24. 头部指标格 + 时钟带日出日落原值（工单 48） ====================
//
// 断言接缝：weather_model ComposeWeatherMetrics（天气页头部整合候选 W1/W2
// 共用的图标化短值格纯函数）+ home_model ComposeClockTexts 的 sunrise/sunset
// 原值直通（主页候选布局的图标化日出日落行消费）。占位纪律与
// FormatWeatherInfoLine 一致：湿度/UV/风 恒非空（"--"），日出/日落 空串 = 隐藏。
void TestWeatherMetricCells() {
    using namespace rlcd_ui;
    WeatherNow now;
    now.humidity_percent = 62;
    now.uv_index = 5;
    now.wind_dir = "东北风";
    now.wind_speed_kmh = 12.4f;
    now.sunrise = "06:32";
    now.sunset = "16:51";
    const WeatherMetricCells c = ComposeWeatherMetrics(now);
    CHECK_EQ_str(c.humidity.c_str(), "62%");
    CHECK_EQ_str(c.uv.c_str(), "UV5");
    CHECK_EQ_str(c.wind.c_str(), "东北风12");  // 取整 + v7 windDir 自带"风"字
    CHECK_EQ_str(c.sunrise.c_str(), "06:32");
    CHECK_EQ_str(c.sunset.c_str(), "16:51");
    // 缺字段：湿度/UV/风 "--" 占位（格永不空）；日出/日落空串（页面逐项隐藏）
    WeatherNow bare;
    const WeatherMetricCells b = ComposeWeatherMetrics(bare);
    CHECK_EQ_str(b.humidity.c_str(), "--");
    CHECK_EQ_str(b.uv.c_str(), "UV--");
    CHECK_EQ_str(b.wind.c_str(), "--");
    CHECK(b.sunrise.empty());
    CHECK(b.sunset.empty());
    // 只风向 / 只风速（FormatWeatherWind 同语义）
    WeatherNow dironly;
    dironly.wind_dir = "北风";
    CHECK_EQ_str(ComposeWeatherMetrics(dironly).wind.c_str(), "北风");
    WeatherNow speedonly;
    speedonly.wind_speed_kmh = 33.0f;
    CHECK_EQ_str(ComposeWeatherMetrics(speedonly).wind.c_str(), "33km/h");
    // 四舍五入：12.6 → 13
    WeatherNow roundup;
    roundup.wind_dir = "东南风";
    roundup.wind_speed_kmh = 12.6f;
    CHECK_EQ_str(ComposeWeatherMetrics(roundup).wind.c_str(), "东南风13");
    // UV 两位 / 湿度饱和边界（格宽上限复核用样例）
    WeatherNow uv11;
    uv11.uv_index = 11;
    CHECK_EQ_str(ComposeWeatherMetrics(uv11).uv.c_str(), "UV11");
    WeatherNow sat;
    sat.humidity_percent = 100;
    CHECK_EQ_str(ComposeWeatherMetrics(sat).humidity.c_str(), "100%");
}

// 主页时钟带文案：日出日落行终选 = Unifont 箭头文字形态（工单 48 R2 用户批注：
// 候选①布局 + 日出落改文字；↑/↓ = font_uni16_global 增补字形，1bpp 逐像素精确）
void TestHomeClockSunFields() {
    using namespace rlcd_ui;
    struct tm t {};
    t.tm_hour = 14; t.tm_min = 30; t.tm_wday = 0;
    t.tm_year = 126; t.tm_mon = 11; t.tm_mday = 13;
    WeatherNow w;
    w.valid = true;
    w.text = "晴";
    w.temp_c = 25.0f;
    w.sunrise = "06:32";
    w.sunset = "17:45";
    const HomeClockTexts x = ComposeClockTexts(t, true, w);
    CHECK_EQ_str(x.sun_line.c_str(), "↑06:32 ↓17:45");
    // 无天气 → 空（页面隐藏日出落行，两态一致）
    const HomeClockTexts y = ComposeClockTexts(t, true, WeatherNow{});
    CHECK(y.sun_line.empty());
    // 日出/日落单项缺失 → 逐项省略（行内仅存项）
    WeatherNow half;
    half.valid = true;
    half.sunrise = "05:59";
    CHECK_EQ_str(ComposeClockTexts(t, true, half).sun_line.c_str(), "↑05:59");
    WeatherNow half2;
    half2.valid = true;
    half2.sunset = "18:01";
    CHECK_EQ_str(ComposeClockTexts(t, true, half2).sun_line.c_str(), "↓18:01");
}

// ==================== 25. 横幅多指标格（工单 52） ====================
//
// 断言接缝：WindDirCompass（中文风向→罗盘缩写，最长匹配优先）/ MaxPopToday
// （24h 峰值聚合）/ ComposeHomeBandCells（六指标短值 + 逐项降级）/
// ComposeClockTexts.temp_chip（纯温度 chip）。
void TestHomeBandCells() {
    using namespace rlcd_ui;
    // 风向八向 + 最长匹配（"东南风" 不得误判为 "南风"）+ 无风向/未知
    CHECK_EQ_str(WindDirCompass("东南风").c_str(), "SE");
    CHECK_EQ_str(WindDirCompass("东北风").c_str(), "NE");
    CHECK_EQ_str(WindDirCompass("西南风").c_str(), "SW");
    CHECK_EQ_str(WindDirCompass("西北风").c_str(), "NW");
    CHECK_EQ_str(WindDirCompass("北风").c_str(), "N");
    CHECK_EQ_str(WindDirCompass("南风").c_str(), "S");
    CHECK_EQ_str(WindDirCompass("东风").c_str(), "E");
    CHECK_EQ_str(WindDirCompass("西风").c_str(), "W");
    CHECK_EQ_str(WindDirCompass("无风向").c_str(), "");
    CHECK_EQ_str(WindDirCompass("").c_str(), "");
    // 24h 峰值 pop：空 → -1；全 0 → 0；取最大
    CHECK_EQ_int(MaxPopToday({}), -1);
    CHECK_EQ_int(MaxPopToday({rlcd_ui::WeatherHour{}}), 0);
    std::vector<rlcd_ui::WeatherHour> hours(3);
    hours[0].pop = 10; hours[1].pop = 80; hours[2].pop = 30;
    CHECK_EQ_int(MaxPopToday(hours), 80);
    // 六指标全数据
    WeatherNow now;
    now.valid = true;
    now.text = "晴";
    now.temp_c = 25.0f;
    now.feels_like_c = 24.4f;
    now.humidity_percent = 55;
    now.uv_index = 3;
    now.wind_dir = "东南风";
    now.wind_speed_kmh = 12.6f;
    now.sunrise = "06:32";
    now.sunset = "17:45";
    now.pressure_hpa = 1013;    // 工单 53 三字段
    now.visibility_km = 9;
    now.cloud_percent = 60;
    WeatherForecastDay today;
    today.year = 2026; today.month = 12; today.day = 16;
    today.temp_min_c = 8.0f;
    today.temp_max_c = 15.0f;
    const HomeBandCells c = ComposeHomeBandCells(now, &today, 40);
    CHECK_EQ_str(c.feels.c_str(), "24°");       // 四舍五入
    CHECK_EQ_str(c.humidity.c_str(), "55%");
    CHECK_EQ_str(c.uv.c_str(), "UV3");
    CHECK_EQ_str(c.wind.c_str(), "SE13");       // 罗盘缩写 + 取整风速
    CHECK_EQ_str(c.pop.c_str(), "40%");
    CHECK_EQ_str(c.range.c_str(), "8°/15°");
    CHECK_EQ_str(c.pressure.c_str(), "1013hPa");   // 工单 53：单位标注 hPa
    CHECK_EQ_str(c.visibility.c_str(), "9km");     // km
    CHECK_EQ_str(c.cloud.c_str(), "60%");          // %
    // 逐项降级：缺字段 → 空串（页面逐项隐藏）
    WeatherNow bare;
    bare.valid = true;
    const HomeBandCells b = ComposeHomeBandCells(bare, nullptr, -1);
    CHECK(b.feels.empty() == false);            // 体感恒有（valid 即有值，0° 合法）
    CHECK(b.humidity.empty());
    CHECK(b.uv.empty());
    CHECK(b.wind.empty());
    CHECK(b.pop.empty());
    CHECK(b.range.empty());
    CHECK(b.pressure.empty());                  // 工单 53 逐项降级
    CHECK(b.visibility.empty());
    CHECK(b.cloud.empty());
    // 无天气：now 侧指标全空（pop/range 独立数据源，仍可供——页面显隐由
    // weather.valid 总闸裁决）
    const HomeBandCells n = ComposeHomeBandCells(WeatherNow{}, &today, 40);
    CHECK(n.feels.empty());
    CHECK(n.humidity.empty());
    CHECK_EQ_str(n.pop.c_str(), "40%");
    CHECK_EQ_str(n.range.c_str(), "8°/15°");    // range 只依赖 forecast（独立降级）
    // 纯温度 chip（候选档 chip 只含温度；现象拆独立 label）
    struct tm t {};
    t.tm_hour = 14; t.tm_min = 30;
    const HomeClockTexts x = ComposeClockTexts(t, true, now);
    CHECK_EQ_str(x.temp_chip.c_str(), "25°");
    CHECK_EQ_str(x.weather_chip.c_str(), "晴 25°");
    const HomeClockTexts y = ComposeClockTexts(t, true, WeatherNow{});
    CHECK(y.temp_chip.empty());
}

// ==================== 26. 按键语义标签单一事实源（工单 54） ====================
// 提示行与长按/双击文字牌同源消费 KeySemantics：拼装黄金串、待删常量恒等、
// 大写取词、公告板发布/覆盖/清理、"两处一致"结构性审计。
void TestKeySemanticsCompose() {
    using rlcd_ui::KeySemantics;
    // 空声明 → 空串
    CHECK(rlcd_ui::ComposeHintLine(KeySemantics{}).empty());
    // 段序黄金串：lead → Hold B → Hold K → 2x B → 2x K → tail（双空格分隔）
    const KeySemantics full{/*lead=*/"B/K nav", /*boot_long=*/"menu",
                            /*user_long=*/"enter", /*boot_double=*/"chat",
                            /*user_double=*/"play", /*tail=*/"B cancel  4s auto"};
    CHECK_EQ_str(rlcd_ui::ComposeHintLine(full).c_str(),
                 "B/K nav  Hold B menu  Hold K enter  2x B chat  2x K play  B cancel  4s auto");
    // 部分声明：只拼非空段
    const KeySemantics partial{nullptr, "menu", nullptr, "chat", nullptr, nullptr};
    CHECK_EQ_str(rlcd_ui::ComposeHintLine(partial).c_str(), "Hold B menu  2x B chat");
    // DeleteRhythm 待删常量恒等（单一事实源：kPendingHint == Compose(kPendingSem)，
    // 两处漂移即此断言失败）
    CHECK_EQ_str(rlcd_ui::ComposeHintLine(rlcd_ui::DeleteRhythm::kPendingSem).c_str(),
                 rlcd_ui::DeleteRhythm::kPendingHint);
    // 5×7 提示行宽度预算（adv 6px，400px → ≤66 字符）：全部迁移页最长串核算
    const KeySemantics longest{/*lead=*/"B next day  K prev day", nullptr,
                               /*user_long=*/"back", nullptr,
                               /*user_double=*/"scroll", nullptr};
    CHECK(rlcd_ui::ComposeHintLine(longest).size() <= 66);
    const KeySemantics calendish{/*lead=*/"B month+  K month-", /*boot_long=*/"menu",
                                 /*user_long=*/"day", nullptr,
                                 /*user_double=*/"bar", nullptr};
    CHECK(rlcd_ui::ComposeHintLine(calendish).size() <= 66);
}

void TestKeySemanticsPlateWord() {
    using rlcd_ui::KeyAction;
    using rlcd_ui::Key;
    using rlcd_ui::KeySemantics;
    const KeySemantics sem{nullptr, "menu", "on/off", "chat", "local list", nullptr};
    // 文字牌词 = word 的 ASCII 大写（hookby 风格）；两处同源：与提示行同一声明
    CHECK_EQ_str(rlcd_ui::PlateWordFor(sem, Key::kBoot, KeyAction::kLongPress).c_str(), "MENU");
    CHECK_EQ_str(rlcd_ui::PlateWordFor(sem, Key::kUser, KeyAction::kLongPress).c_str(), "ON/OFF");
    CHECK_EQ_str(rlcd_ui::PlateWordFor(sem, Key::kBoot, KeyAction::kDoubleClick).c_str(), "CHAT");
    CHECK_EQ_str(rlcd_ui::PlateWordFor(sem, Key::kUser, KeyAction::kDoubleClick).c_str(),
                 "LOCAL LIST");
    // 短按/原始事件无牌词
    CHECK(rlcd_ui::PlateWordFor(sem, Key::kBoot, KeyAction::kShortPress).empty());
    CHECK(rlcd_ui::PlateWordFor(sem, Key::kBoot, KeyAction::kPressDown).empty());
    // 未声明的动作 → 空（渲染层不出牌）
    const KeySemantics no_dbl{nullptr, "menu", "enter", nullptr, nullptr, nullptr};
    CHECK(rlcd_ui::SemanticsWordFor(no_dbl, Key::kBoot, KeyAction::kDoubleClick) == nullptr);
    CHECK(rlcd_ui::PlateWordFor(no_dbl, Key::kUser, KeyAction::kDoubleClick).empty());
    // 一致性结构断言：每个声明的长按词都以 "Hold <键> <词>" 形态出现在提示行
    const std::string hint = rlcd_ui::ComposeHintLine(sem);
    CHECK(hint.find("Hold B menu") != std::string::npos);
    CHECK(hint.find("Hold K on/off") != std::string::npos);
    CHECK(hint.find("2x B chat") != std::string::npos);
    CHECK(hint.find("2x K local list") != std::string::npos);
}

void TestKeySemanticsBoard() {
    using rlcd_ui::KeySemantics;
    auto& board = rlcd_ui::KeySemanticsBoard::Instance();
    board.ClearAll();
    const KeySemantics a{nullptr, "menu", "enter", nullptr, nullptr, nullptr};
    const KeySemantics b{nullptr, "list", "stop", nullptr, nullptr, nullptr};
    KeySemantics out;
    CHECK(!board.Get("music", &out));            // 未发布 → false，out 不变
    board.Publish("music", a);
    CHECK(board.Get("music", &out));
    CHECK_EQ_str(out.boot_long, "menu");
    board.Publish("recorder", b);
    board.Publish("music", b);                   // 同 id 覆盖（视图切换语义）
    CHECK(board.Get("music", &out));
    CHECK_EQ_str(out.user_long, "stop");
    CHECK_EQ_int(board.Size(), 2);
    CHECK(board.Get("recorder", &out));
    CHECK_EQ_str(out.boot_long, "list");
    board.Clear("music");
    CHECK(!board.Get("music", &out));
    CHECK_EQ_int(board.Size(), 1);
    CHECK(!board.Get(nullptr, &out));            // 空入参安全
    board.Publish(nullptr, a);                   // 空 id 拒绝，不崩
    CHECK_EQ_int(board.Size(), 1);
    board.ClearAll();
    CHECK_EQ_int(board.Size(), 0);
}

// ==================== 27. 按键视觉反馈模型时序（工单 54） ====================
// 票面 Part 1/2/3 时序契约：按下即现 / 阈值瞬间牌出（长按动作同瞬执行——
// 状态机在阈值 Tick 即发 kLongPress，现状审计结论）/ 牌 0.5s 自动消失 /
// 松手弹簧回弹 / 长按后短按抑制 / 双击第二击长按抑制 / 回绕安全。
namespace t54 {

rlcd_ui::KeyEvent MakeEvent(rlcd_ui::Key key, rlcd_ui::KeyAction action, uint32_t ts) {
    rlcd_ui::KeyEvent ev;
    ev.key = key;
    ev.action = action;
    ev.timestamp_ms = ts;
    return ev;
}

}  // namespace t54

void TestKeyFeedbackModelPressRamp() {
    using namespace t54;
    using rlcd_ui::Key;
    using rlcd_ui::KeyAction;
    using rlcd_ui::KeyFeedbackModel;
    KeyFeedbackModel m;
    // 静息：无凸起无牌
    CHECK_EQ_int(m.State(Key::kBoot, 1000).depth, 0);
    CHECK(!m.State(Key::kBoot, 1000).plate_visible);
    CHECK(!m.Active(1000));
    // 按下瞬间（t=1000）：凸起立即冒头 = kDepthMinPx（即时反馈，票面 Part 1）
    m.OnKey(MakeEvent(Key::kBoot, KeyAction::kPressDown, 1000));
    CHECK(m.Active(1000));
    CHECK_EQ_int(m.State(Key::kBoot, 1000).depth, KeyFeedbackModel::kDepthMinPx);
    CHECK(m.State(Key::kBoot, 1000).held);
    // 按压渐进：单调不减，阈值时刻到达 kDepthMaxPx（easeOutCubic 前快后慢）
    int prev = KeyFeedbackModel::kDepthMinPx;
    for (uint32_t t = 1050; t <= 1800; t += 50) {
        const int d = m.State(Key::kBoot, t).depth;
        CHECK(d >= prev);
        CHECK(d >= KeyFeedbackModel::kDepthMinPx);
        CHECK(d <= KeyFeedbackModel::kDepthMaxPx);
        prev = d;
    }
    CHECK_EQ_int(prev, KeyFeedbackModel::kDepthMaxPx);
    // easeOutCubic 前快后慢（阈值 550ms，2026-12-19 用户调优两轮终值）：held 200ms
    // （≈0.36 阈值）深度已达 6，held 250ms ≥7（线性同刻仅 ~4/5）
    CHECK(m.State(Key::kBoot, 1200).depth >= 5);
    CHECK(m.State(Key::kBoot, 1250).depth >= 6);
    // KEY 阈值同 BOOT = 550（双键统一，用户调优轮）
    KeyFeedbackModel m2;
    m2.OnKey(MakeEvent(Key::kUser, KeyAction::kPressDown, 0));
    CHECK_EQ_int(m2.State(Key::kUser, 550).depth, KeyFeedbackModel::kDepthMaxPx);
    CHECK(m2.State(Key::kUser, 300).depth < KeyFeedbackModel::kDepthMaxPx);
    // 无长按事件则不出牌
    CHECK(!m.State(Key::kBoot, 1800).plate_visible);
}

void TestKeyFeedbackModelLongPressPlate() {
    using namespace t54;
    using rlcd_ui::Key;
    using rlcd_ui::KeyAction;
    using rlcd_ui::KeyFeedbackModel;
    KeyFeedbackModel m;
    m.OnKey(MakeEvent(Key::kUser, KeyAction::kPressDown, 5000));
    // 阈值瞬间（KEY 550ms → t=5550）：牌同瞬浮出 + 长按动作同瞬执行
    //（执行侧 = KeyStateMachine 阈值 Tick 即发 kLongPress，见联动测试）
    m.OnKey(MakeEvent(Key::kUser, KeyAction::kLongPress, 5550));
    auto st = m.State(Key::kUser, 5550);
    CHECK(st.plate_visible);
    CHECK(st.plate_source == KeyFeedbackModel::PlateSource::kLong);
    CHECK(st.breathing);                       // 顶点呼吸中（终选开档）
    CHECK_EQ_int(st.plate_until, 5550 + KeyFeedbackModel::kPlateMs);
    // 0.5s 悬停自动消失（票面 Part 2）：500ms 内可见，到点消失
    CHECK(m.State(Key::kUser, 6049).plate_visible);
    CHECK(!m.State(Key::kUser, 6050).plate_visible);
    // 呼吸深度在顶点带内起伏（96%~100% 截断 → {7,8}），900ms 周期内两值都出现
    bool saw7 = false, saw8 = false;
    for (uint32_t t = 5550; t < 5550 + KeyFeedbackModel::kBreathMs; t += 25) {
        const int d = m.State(Key::kUser, t).depth;
        CHECK(d >= 7 && d <= 8);
        if (d == 7) saw7 = true;
        if (d == 8) saw8 = true;
    }
    CHECK(saw7);
    CHECK(saw8);
    // 松手不回卷牌寿命：t=5900 松手，牌仍到 6050 才消失（松手留恋语义）
    m.OnKey(MakeEvent(Key::kUser, KeyAction::kRelease, 5900));
    CHECK(m.State(Key::kUser, 6049).plate_visible);
    CHECK(!m.State(Key::kUser, 6050).plate_visible);
    // 松手弹簧回弹：150ms 内归零，中途深度不超过松手深度
    CHECK(m.State(Key::kUser, 5900 + KeyFeedbackModel::kSpringMs).depth == 0);
    for (uint32_t t = 5900; t < 5900 + KeyFeedbackModel::kSpringMs; t += 10) {
        CHECK(m.State(Key::kUser, t).depth <= KeyFeedbackModel::kDepthMaxPx);
        CHECK(m.State(Key::kUser, t).depth >= 0);
    }
    CHECK(!m.Active(6350));                    // 全部走完 → 静息（帧定时器可暂停）
    // 再次按下清残留牌（hookby idleSide 同款）：新按压瞬间旧牌不再可见
    KeyFeedbackModel m2;
    m2.OnKey(MakeEvent(Key::kBoot, KeyAction::kPressDown, 0));
    m2.OnKey(MakeEvent(Key::kBoot, KeyAction::kLongPress, 550));
    CHECK(m2.State(Key::kBoot, 700).plate_visible);
    m2.OnKey(MakeEvent(Key::kBoot, KeyAction::kRelease, 950));
    m2.OnKey(MakeEvent(Key::kBoot, KeyAction::kPressDown, 1000));  // 牌寿命内再按
    CHECK(!m2.State(Key::kBoot, 1000).plate_visible);
    m2.Reset();
    CHECK(!m2.Active(1200));
    CHECK_EQ_int(m2.State(Key::kBoot, 1200).depth, 0);
}

void TestKeyFeedbackModelDoubleClick() {
    using namespace t54;
    using rlcd_ui::Key;
    using rlcd_ui::KeyAction;
    using rlcd_ui::KeyFeedbackModel;
    KeyFeedbackModel m;
    // 双击序列（状态机在第二击按下瞬间发 kPressDown + kDoubleClick）
    m.OnKey(MakeEvent(Key::kBoot, KeyAction::kPressDown, 3000));
    m.OnKey(MakeEvent(Key::kBoot, KeyAction::kRelease, 3060));
    m.OnKey(MakeEvent(Key::kBoot, KeyAction::kPressDown, 3200));
    m.OnKey(MakeEvent(Key::kBoot, KeyAction::kDoubleClick, 3200));
    auto st = m.State(Key::kBoot, 3200);
    CHECK(st.plate_visible);
    CHECK(st.plate_source == KeyFeedbackModel::PlateSource::kDouble);
    CHECK_EQ_int(st.plate_until, 3200 + KeyFeedbackModel::kPlateMs);
    // 双脉冲：kPulseMs 内深度叠加脉冲（> 单纯按压渐进的深度）
    KeyFeedbackModel ramp_only;
    ramp_only.OnKey(MakeEvent(Key::kBoot, KeyAction::kPressDown, 3200));
    bool saw_pulse = false;
    for (uint32_t t = 3200; t < 3200 + KeyFeedbackModel::kPulseMs; t += 15) {
        if (m.State(Key::kBoot, t).depth > ramp_only.State(Key::kBoot, t).depth) {
            saw_pulse = true;
        }
        CHECK(m.State(Key::kBoot, t).depth <= KeyFeedbackModel::kDepthMaxPx + 3);
    }
    CHECK(saw_pulse);
    // 脉冲窗口结束后回落为普通按压渐进
    const uint32_t t_after = 3200 + KeyFeedbackModel::kPulseMs + 10;
    CHECK_EQ_int(m.State(Key::kBoot, t_after).depth, ramp_only.State(Key::kBoot, t_after).depth);
    // 双击牌 0.5s 自动消失
    CHECK(m.State(Key::kBoot, 3699).plate_visible);
    CHECK(!m.State(Key::kBoot, 3700).plate_visible);
}

// 状态机 × 反馈模型联动（真实 KeyStateMachine 喂模型）：
// ① 长按在阈值 Tick 即触发（现状审计：阈值执行，非松手触发）且牌同瞬；
// ② 长按后松手不补短按（抑制边界，牌不闪变）；
// ③ 双击第二击按住再久也不发长按（第二击抑制边界，牌保持双击源）；
// ④ 短按 = 松手 + 双击窗口期满才发（凸起即时按下确认缓解感知延迟的对照面）。
void TestKeyFeedbackModelWithStateMachine() {
    using rlcd_ui::Key;
    using rlcd_ui::KeyAction;
    using rlcd_ui::KeyFeedbackModel;
    using rlcd_ui::KeyStateMachine;
    KeyFeedbackModel m;
    std::vector<KeyAction> actions;
    KeyStateMachine sm(Key::kUser, KeyStateMachine::Config{550, 400},
                       [&](const rlcd_ui::KeyEvent& ev) {
                           m.OnKey(ev);
                           if (ev.action != KeyAction::kPressDown &&
                               ev.action != KeyAction::kRelease) {
                               actions.push_back(ev.action);
                           }
                       });
    // ① 阈值触发：按住 550ms 的 Tick 瞬间 kLongPress 即达（不等松手）
    sm.OnRawPressDown(10000);
    sm.Tick(10549);
    CHECK(actions.empty());                              // 549ms：未到阈值
    CHECK(!m.State(Key::kUser, 10549).plate_visible);
    sm.Tick(10550);
    CHECK_EQ_int(actions.size(), 1);
    CHECK(actions[0] == KeyAction::kLongPress);          // 550ms：阈值瞬间触发
    CHECK(m.State(Key::kUser, 10550).plate_visible);     // 牌与执行同瞬
    // 一次按住只发一次长按
    sm.Tick(11200);
    sm.Tick(11500);
    CHECK_EQ_int(actions.size(), 1);
    // ② 长按后松手：不补短按（KeyStateMachine long_fired 抑制），牌源不变
    sm.OnRawRelease(11600);
    sm.Tick(12100);                                      // 越过双击窗口
    CHECK_EQ_int(actions.size(), 1);                     // 无 kShortPress 补发
    CHECK(m.State(Key::kUser, 11000).plate_source == KeyFeedbackModel::PlateSource::kLong);
    // ③ 双击第二击长按抑制：第二击按住 2s 也不出 kLongPress，牌保持双击源
    actions.clear();
    m.Reset();
    sm.OnRawPressDown(20000);
    sm.OnRawRelease(20060);
    sm.OnRawPressDown(20200);                            // 窗口内第二击
    CHECK_EQ_int(actions.size(), 1);
    CHECK(actions[0] == KeyAction::kDoubleClick);
    CHECK(m.State(Key::kUser, 20200).plate_source == KeyFeedbackModel::PlateSource::kDouble);
    for (uint32_t t = 20300; t <= 22200; t += 100) {
        sm.Tick(t);                                      // 第二击按住远超阈值
    }
    CHECK_EQ_int(actions.size(), 1);                     // 无长按（状态机抑制）
    CHECK(m.State(Key::kUser, 20600).plate_source == KeyFeedbackModel::PlateSource::kDouble);
    CHECK(!m.State(Key::kUser, 21000).plate_visible);    // 牌 0.5s 正常过期，未被长按牌替换
    sm.OnRawRelease(22300);
    sm.Tick(22800);
    CHECK(actions.size() == 1);                          // 双击序列两击均不补短按
    // ④ 短按：松手 + 400ms 窗口期满才发；期间无牌（凸起已即时确认按下）
    actions.clear();
    m.Reset();
    sm.OnRawPressDown(30000);
    CHECK(m.State(Key::kUser, 30000).depth == KeyFeedbackModel::kDepthMinPx);  // 按下即现
    sm.OnRawRelease(30100);
    sm.Tick(30499);
    CHECK(actions.empty());                              // 窗口未满：短按未发
    sm.Tick(30500);
    CHECK_EQ_int(actions.size(), 1);
    CHECK(actions[0] == KeyAction::kShortPress);
    CHECK(!m.State(Key::kUser, 30500).plate_visible);    // 短按无牌
}

void TestKeyFeedbackModelWraparound() {
    using namespace t54;
    using rlcd_ui::Key;
    using rlcd_ui::KeyAction;
    using rlcd_ui::KeyFeedbackModel;
    KeyFeedbackModel m;
    const uint32_t t0 = 0xFFFFFE00u;                     // 距回绕 512ms
    m.OnKey(MakeEvent(Key::kBoot, KeyAction::kPressDown, t0));
    m.OnKey(MakeEvent(Key::kBoot, KeyAction::kLongPress, t0 + 550));   // 跨回绕
    const uint32_t t_long = t0 + 550;                    // 已回绕（小数值）
    CHECK(t_long < t0);
    CHECK(m.State(Key::kBoot, t_long).plate_visible);
    CHECK(m.State(Key::kBoot, t_long + 499).plate_visible);
    CHECK(!m.State(Key::kBoot, t_long + 500).plate_visible);   // 0.5s 跨回绕消失
    m.OnKey(MakeEvent(Key::kBoot, KeyAction::kRelease, t_long + 100));
    CHECK_EQ_int(m.State(Key::kBoot, t_long + 250).depth, 0);  // 回弹跨回绕归零
}

int main() {
    TestRegistry();
    TestRouterLifecycle();
    TestRouterBackStack();
    TestRouterBackDepthCap();
    TestRouterCurrentChangedCallback();
    TestRouterResidentBudget();
    TestRouterResidentBudgetOptOut();
    TestPostExecuteSeparation();
    TestKeyDispatch();
    TestRedrawDispatch();
    TestDeleteRhythmEnterConfirm();
    TestDeleteRhythmCancelPaths();
    TestDeleteRhythmTimeout();
    TestDeleteRhythmWraparound();
    TestDeleteRhythmBlink();
    TestDeleteRhythmGateAndReset();
    TestGlobalFallback();
    TestGlobalFallbackWithoutAudio();
    TestRouterHome();
    TestRouterHomeMissingPage();
    TestHomeThreeChannel();
    TestThreeChannelConsistency();
    TestMenuModelEntries();
    TestMenuModelNavigation();
    TestMenuModelEnterGating();
    TestMenuModelLayoutPersistence();
    TestRouterPostTask();
    TestPomodoroFormatCountdown();
    TestPomodoroProgressPermille();
    TestPomodoroStateTexts();
    TestPomodoroCardStatus();
    TestPomodoroInfoText();
    TestPomodoroMinutesPresets();
    TestPomodoroFinishedTexts();
    TestChatModelStateText();
    TestChatModelEmotionText();
    TestChatModelComposeTranscript();
    TestChatFlowPolicy();
    TestRouterChatFlow();
    TestRouterChatFlowNoBounce();
    TestSettingsModelEntries();
    TestSettingsModelNavigation();
    TestSettingsModelEditInt();
    TestSettingsModelEditChoice();
    TestSettingsModelActionAndInfo();
    TestSettingsModelSetGetByString();
    TestSettingsTzWhitelist();
    TestWebConfigModelUrl();
    TestWebConfigModelIdleTimeout();
    TestWebConfigModelKeyMapping();
    // 工单 60：配置面加固（掩码 / 会话 token / QR 几何形态 / host 白名单）
    TestWebConfigSecretMasking();
    TestWebConfigSessionToken();
    TestWebConfigQrGeometry();
    TestWeatherHostWhitelist();
    TestCalendarModelGrid();
    TestCalendarModelTimeWindow();
    TestCalendarModelFormat();
    TestDayViewModelMapping();
    TestDayViewModelLayout();
    TestDayViewModelDate();
    TestDayViewModelFormat();
    TestMenuModelHiddenDayview();
    TestPosixTzParse();
    TestPosixTzNoDstCities();
    TestPosixTzBerlinDstBoundary();
    TestPosixTzSouthernHemisphere();
    TestPosixTzDateLine();
    TestPosixTzJulianAndDayOfYearRules();
    TestCityTableAndMatching();
    TestProjection();
    TestWorldClockModelDefaultsAndPersistence();
    TestWorldClockModelParseCityArgs();
    TestWorldClockModelCityTimeAndTick();
    TestWorldClockDayNightLevels();
    TestWorldClockNightDitherCompose();
    TestWorldClockComposeNightMap();
    TestWorldClockCitySunInfo();
    TestWorldClockUtcLineAndDateRow();
    TestOtaServerTimeUtcSemantics();
    TestWeatherIconFromCode();
    TestWeatherIconFromText();
    TestWindDirCnFromCompass();
    TestWeatherStatusClassify();
    TestWeatherFormatters();
    TestWeatherWeekdayAndCity();
    TestQWeatherV1Parse();
    TestWeatherNumberStrictness();
    TestQWeatherHourlyParse();
    TestWeatherStreamScannerElements();
    TestQWeatherV1DisplayContract();
    TestWeatherRetryPolicy();
    TestTimeSyncPolicy();
    TestBatteryCache();
    TestMusicModelModes();
    TestMusicModelTrackEndPolicy();
    TestMusicModelLyricSplit();
    TestMusicModelFormatters();
    TestMusicEnginePlayback();
    TestMusicEngineTrackEndModes();
    TestMusicEngineYield();
    TestMusicEngineListMutation();
    TestMicMapPreflightGuard();
    TestMicMapHeapResidual();
    TestRecorderWavHeaderBytes();
    TestRecorderWavHeaderParse();
    TestWavFormatUnified();
    TestRecorderNextFileIndex();
    TestRecorderSpaceAndTimeGuards();
    TestRecorderFormatters();
    TestRecorderStateText();
    TestPicGeometryContain();
    TestPicGeometryCover();
    TestPicListWindow();
    TestPicFileNameFilter();
    TestPicToGrayScaled();
    TestPicDither();
    TestPicClassify();
    TestPicDecodeScalePlan();
    TestPicLabels();
    TestPicPipelineTiming();
    TestPicProbeJpegBaseline();
    TestPicProbeJpegProgressive();
    TestPicProbeJpegDepthAndComponents();
    TestPicProbeNotJpeg();
    TestPicProbeTruncated();
    TestHourChartScale();
    TestHourChartMapping();
    TestHourChartNowMarker();
    TestHourChartPopAndLabels();
    TestHourChartExtremes();
    TestFaceSpecMapping();
    TestFaceGeometry();
    TestHomeClockTexts();
    TestStatusRowCompose();
    TestHomeRuleEngine();
    TestHasImminentSchedule();
    TestMemoModelValidate();
    TestMemoModelDisplay();
    TestParentBoardModelValidation();
    TestMemoParentSource();
    TestMemoParentOverwriteSelection();
    TestParentBoardConfigKeys();
    TestChatFlowPolicySticky();
    TestChatFlowPolicyNoBounceOnFirstLeave();
    TestWeatherMetricCells();
    TestHomeClockSunFields();
    TestHomeBandCells();
    TestKeySemanticsCompose();
    TestKeySemanticsPlateWord();
    TestKeySemanticsBoard();
    TestKeyFeedbackModelPressRamp();
    TestKeyFeedbackModelLongPressPlate();
    TestKeyFeedbackModelDoubleClick();
    TestKeyFeedbackModelWithStateMachine();
    TestKeyFeedbackModelWraparound();

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED\n");
        return 0;
    }
    return 1;
}
