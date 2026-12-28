// 自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。
// 农历/节气引擎宿主端断言测试（纯 C++，无第三方测试框架）。
//
// 期望值全部来自独立权威数据源（非本实现推导，避免同义反复），
// 由 tools/gen_test_data.py 机械转录到 expected_data.inc：
// - 春节/闰月 1900-2100：lunarnewyear.net 开放数据集（CC BY 4.0，
//   lunar-typescript 计算并与香港天文台 1901-2100 对照表核对），
//   另与博客园"历年春节日期"表、taiwan-database.net PDF 交叉一致。
// - 中秋 1901-2040：travelchinaguide / usemooncal / orientlore(HKO) /
//   sheup 多源一致（2033 年取 9 月 8 日，四源一致）。
// - 节气日期 1911/1916-2019/2020-2035 全年及 1901/1934/1967/1968 抽样：
//   日历网 rili.com.cn、北京时间网 time163.com（两者与台气象局 CWA
//   2024/2025、香港天文台 HKO 2018 官方时刻逐项核对一致）。
#include <chrono>
#include <cstdio>
#include <cstring>

#include "lunar/lunar_calendar.h"

namespace {

namespace chr = std::chrono;

int g_checks = 0;
int g_failures = 0;

#define CHECK_TRUE(cond)                                       \
  do {                                                         \
    ++g_checks;                                                \
    if (!(cond)) {                                             \
      ++g_failures;                                            \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__,      \
                  #cond);                                      \
    }                                                          \
  } while (0)

#define CHECK_EQ_INT(actual, expected)                          \
  do {                                                          \
    ++g_checks;                                                 \
    const long long a_ = (long long)(actual);                   \
    const long long e_ = (long long)(expected);                 \
    if (a_ != e_) {                                             \
      ++g_failures;                                             \
      std::printf("FAIL %s:%d: %s => %lld, expected %lld\n",    \
                  __FILE__, __LINE__, #actual, a_, e_);         \
    }                                                           \
  } while (0)

#define CHECK_EQ_STR(actual, expected)                          \
  do {                                                          \
    ++g_checks;                                                 \
    const char* a_ = (actual);                                  \
    const char* e_ = (expected);                                \
    if (a_ == nullptr || std::strcmp(a_, e_) != 0) {            \
      ++g_failures;                                             \
      std::printf("FAIL %s:%d: %s => %s, expected %s\n",        \
                  __FILE__, __LINE__, #actual,                  \
                  a_ ? a_ : "(null)", e_);                      \
    }                                                           \
  } while (0)

#include "expected_data.inc"

// ---- 日期工具（std::chrono，独立于被测实现） ----
chr::sys_days ToSys(int y, int m, int d) {
  return chr::sys_days{chr::year{y} / chr::month{static_cast<unsigned>(m)} /
                       chr::day{static_cast<unsigned>(d)}};
}
void FromSys(chr::sys_days s, int* y, int* m, int* d) {
  const chr::year_month_day ymd{s};
  *y = static_cast<int>(ymd.year());
  *m = static_cast<unsigned>(ymd.month());
  *d = static_cast<unsigned>(ymd.day());
}

// 断言公历 (sy,sm,sd) 为农历 ly 年 lm 月 ld 日（闰月标记 leap）。
void ExpectLunar(int sy, int sm, int sd, int ly, int lm, int ld, bool leap) {
  const LunarDate d = LunarCalendar::FromSolar(sy, sm, sd);
  ++g_checks;
  if (!d.valid || d.year != ly || d.month != lm || d.day != ld ||
      d.is_leap_month != leap) {
    ++g_failures;
    std::printf(
        "FAIL %s:%d: FromSolar(%04d-%02d-%02d) => "
        "{valid=%d, %d-%02d-%02d, leap=%d}, expected {%d-%02d-%02d, leap=%d}\n",
        __FILE__, __LINE__, sy, sm, sd, (int)d.valid, d.year, d.month, d.day,
        (int)d.is_leap_month, ly, lm, ld, (int)leap);
  }
}

// 断言公历 (y,m,d) 的显示文本为 label。
void ExpectLabel(int y, int m, int d, const char* label) {
  char buf[32] = {0};
  const bool ok = LunarCalendar::DisplayLabel(y, m, d, buf, sizeof(buf));
  ++g_checks;
  if (!ok || std::strcmp(buf, label) != 0) {
    ++g_failures;
    std::printf("FAIL %s:%d: DisplayLabel(%04d-%02d-%02d) => %s (ok=%d), "
                "expected %s\n",
                __FILE__, __LINE__, y, m, d, buf, (int)ok, label);
  }
}

// ---------------------------------------------------------------
// 切片 1：春节基础换算 + 覆盖范围
// ---------------------------------------------------------------
void TestSpringFestivalBasics() {
  // 2026 年春节 = 2026-02-17（丙午年正月初一）
  ExpectLunar(2026, 2, 17, 2026, 1, 1, false);
  // 春节前一天为上一农历年腊月最后一天（除夕），农历年归属 2025
  const LunarDate eve = LunarCalendar::FromSolar(2026, 2, 16);
  CHECK_TRUE(eve.valid);
  CHECK_EQ_INT(eve.year, 2025);
  CHECK_EQ_INT(eve.month, 12);
  // 覆盖范围外
  CHECK_TRUE(!LunarCalendar::FromSolar(1900, 12, 31).valid);
  CHECK_TRUE(!LunarCalendar::FromSolar(2100, 1, 1).valid);
}

// ---------------------------------------------------------------
// 切片 2：春节/除夕 1901-2099 全范围（权威 CSV 数据集）
// ---------------------------------------------------------------
void TestSpringFestivalFullRange() {
  for (int y = 1901; y <= 2099; ++y) {
    const int i = y - 1900;
    ExpectLunar(y, kSfMonth[i], kSfDay[i], y, 1, 1, false);
    // 除夕（春节前一天）= 上一农历年腊月最后一天
    int py, pm, pd;
    FromSys(ToSys(y, kSfMonth[i], kSfDay[i]) - chr::days{1}, &py, &pm, &pd);
    const LunarDate e = LunarCalendar::FromSolar(py, pm, pd);
    ++g_checks;
    if (!e.valid || e.year != y - 1 || e.month != 12 || e.is_leap_month ||
        e.day < 29 || e.day > 30) {
      ++g_failures;
      std::printf("FAIL %s:%d: chuxi before %04d spring festival => "
                  "{%d-%02d-%02d leap=%d valid=%d}\n",
                  __FILE__, __LINE__, y, e.year, e.month, e.day,
                  (int)e.is_leap_month, (int)e.valid);
    }
  }
}

// ---------------------------------------------------------------
// 切片 3：中秋（八月十五）多源权威日期
// ---------------------------------------------------------------
void TestMidAutumn() {
  for (const FestivalDate& f : kMidAutumn) {
    ExpectLunar(f.year, f.month, f.day, f.year, 8, 15, false);
  }
}

// ---------------------------------------------------------------
// 切片 4：闰月年份规则（每个农历年逐日扫描，闰月号与权威 CSV 一致）
// ---------------------------------------------------------------
void TestLeapMonths() {
  for (int y = 1901; y <= 2099; ++y) {
    const int i = y - 1900;
    const chr::sys_days start = ToSys(y, kSfMonth[i], kSfDay[i]);
    chr::sys_days end = (y < 2099)
                            ? ToSys(y + 1, kSfMonth[i + 1], kSfDay[i + 1])
                            : ToSys(2099, 12, 31) + chr::days{1};
    int leap_found = 0;
    int leap_day_count = 0;
    bool all_valid = true;
    for (chr::sys_days d = start; d < end; d += chr::days{1}) {
      int cy, cm, cd;
      FromSys(d, &cy, &cm, &cd);
      const LunarDate ld = LunarCalendar::FromSolar(cy, cm, cd);
      all_valid = all_valid && ld.valid;
      if (ld.valid && ld.is_leap_month) {
        ++leap_day_count;
        if (ld.day == 1) {
          ++g_checks;
          if (leap_found != 0 && leap_found != ld.month) {
            ++g_failures;  // 一年只可能有一个闰月
            std::printf("FAIL %s:%d: lunar %d has two leap months\n",
                        __FILE__, __LINE__, y);
          }
          leap_found = ld.month;
        }
      }
    }
    ++g_checks;
    if (!all_valid) {
      ++g_failures;
      std::printf("FAIL %s:%d: invalid day inside lunar year %d\n", __FILE__,
                  __LINE__, y);
    }
    CHECK_EQ_INT(leap_found, (int)kLeapMonth[i]);
    if (leap_found != 0) {
      ++g_checks;
      if (leap_day_count != 29 && leap_day_count != 30) {
        ++g_failures;
        std::printf("FAIL %s:%d: leap month %d of %d has %d days\n", __FILE__,
                    __LINE__, leap_found, y, leap_day_count);
      }
    }
  }
}

// ---------------------------------------------------------------
// 切片 5：锚点日期（闰月初一/七夕/元宵）
// ---------------------------------------------------------------
void TestLunarAnchors() {
  for (const LunarAnchor& a : kLunarAnchors) {
    ExpectLunar(a.sy, a.sm, a.sd, a.ly, a.lm, a.ld, a.leap);
  }
}

// ---------------------------------------------------------------
// 切片 6：名称表
// ---------------------------------------------------------------
void TestNames() {
  CHECK_EQ_STR(LunarCalendar::LunarMonthName(1, false), "正月");
  CHECK_EQ_STR(LunarCalendar::LunarMonthName(10, false), "十月");
  CHECK_EQ_STR(LunarCalendar::LunarMonthName(11, false), "冬月");
  CHECK_EQ_STR(LunarCalendar::LunarMonthName(12, false), "腊月");
  CHECK_EQ_STR(LunarCalendar::LunarMonthName(4, true), "闰四月");
  CHECK_EQ_STR(LunarCalendar::LunarMonthName(6, true), "闰六月");
  CHECK_EQ_STR(LunarCalendar::LunarMonthName(11, true), "闰冬月");
  CHECK_TRUE(LunarCalendar::LunarMonthName(0, false) == nullptr);
  CHECK_TRUE(LunarCalendar::LunarMonthName(13, false) == nullptr);

  CHECK_EQ_STR(LunarCalendar::LunarDayName(1), "初一");
  CHECK_EQ_STR(LunarCalendar::LunarDayName(10), "初十");
  CHECK_EQ_STR(LunarCalendar::LunarDayName(11), "十一");
  CHECK_EQ_STR(LunarCalendar::LunarDayName(15), "十五");
  CHECK_EQ_STR(LunarCalendar::LunarDayName(19), "十九");
  CHECK_EQ_STR(LunarCalendar::LunarDayName(20), "二十");
  CHECK_EQ_STR(LunarCalendar::LunarDayName(21), "廿一");
  CHECK_EQ_STR(LunarCalendar::LunarDayName(29), "廿九");
  CHECK_EQ_STR(LunarCalendar::LunarDayName(30), "三十");
  CHECK_TRUE(LunarCalendar::LunarDayName(0) == nullptr);
  CHECK_TRUE(LunarCalendar::LunarDayName(31) == nullptr);

  CHECK_EQ_STR(LunarCalendar::SolarTermName(0), "小寒");
  CHECK_EQ_STR(LunarCalendar::SolarTermName(2), "立春");
  CHECK_EQ_STR(LunarCalendar::SolarTermName(5), "春分");
  CHECK_EQ_STR(LunarCalendar::SolarTermName(23), "冬至");
  CHECK_TRUE(LunarCalendar::SolarTermName(-1) == nullptr);
  CHECK_TRUE(LunarCalendar::SolarTermName(24) == nullptr);
}

// ---------------------------------------------------------------
// 切片 7：显示优先级（节气 > 初一/十五月名 > 农历日名）
// ---------------------------------------------------------------
void TestDisplayLabel() {
  // 初一/十五显示月名
  ExpectLabel(2026, 2, 17, "正月");    // 春节 正月初一
  ExpectLabel(2026, 3, 3, "正月");     // 元宵 正月十五
  ExpectLabel(2026, 9, 25, "八月");    // 中秋 八月十五
  ExpectLabel(2025, 7, 25, "闰六月");  // 闰六月初一
  // 普通农历日名
  ExpectLabel(2026, 2, 19, "初三");
  ExpectLabel(2026, 2, 18, "雨水");  // 雨水(23:51:39)恰逢正月初二，节气压过日名
  ExpectLabel(2026, 2, 16, "廿九");  // 除夕（腊月廿九）
  ExpectLabel(2025, 8, 29, "初七");  // 七夕
  // 节气优先（节气与农历日名冲突时显示节气）
  ExpectLabel(2026, 2, 4, "立春");
  ExpectLabel(2021, 12, 21, "冬至");  // 冬至 23:59:09，贴近午夜边界
  ExpectLabel(2023, 2, 19, "雨水");
  ExpectLabel(2027, 5, 6, "立夏");
  // 范围与缓冲区
  char buf[32];
  CHECK_TRUE(!LunarCalendar::DisplayLabel(1900, 12, 31, buf, sizeof(buf)));
  CHECK_TRUE(!LunarCalendar::DisplayLabel(2100, 1, 1, buf, sizeof(buf)));
  char small[4];
  CHECK_TRUE(!LunarCalendar::DisplayLabel(2026, 2, 4, small, sizeof(small)));
  CHECK_TRUE(!LunarCalendar::DisplayLabel(2026, 2, 4, nullptr, 32));
}

// ---------------------------------------------------------------
// 切片 8：节气日期（权威历表逐年比对：全年 24 节气 × 24 年 + 早期抽样，
// 覆盖工单要求的"每年至少 4 个节气 × 10 年"）
// ---------------------------------------------------------------
void TestSolarTerms() {
  for (const TermYearData& ty : kTermDays) {
    for (int ti = 0; ti < 24; ++ti) {
      if (ty.day[ti] == 0) {
        continue;
      }
      const int m = ti / 2 + 1;
      CHECK_EQ_INT(LunarCalendar::SolarTermOn(ty.year, m, ty.day[ti]), ti);
      // 相邻日不应再是节气日（节气间隔 >= 14 天）
      int ay, am, ad;
      FromSys(ToSys(ty.year, m, ty.day[ti]) - chr::days{1}, &ay, &am, &ad);
      if (ay >= 1901 && ay <= 2099) {
        CHECK_EQ_INT(LunarCalendar::SolarTermOn(ay, am, ad), -1);
      }
    }
  }
  CHECK_EQ_INT(LunarCalendar::SolarTermOn(1900, 12, 31), -1);
  CHECK_EQ_INT(LunarCalendar::SolarTermOn(2100, 1, 1), -1);
  CHECK_EQ_INT(LunarCalendar::SolarTermOn(2026, 2, 30), -1);  // 非法日期
}

// ---------------------------------------------------------------
// 切片 9：全范围逐日连续性不变量（表内部自洽 + 闰月次序与 CSV 一致）
// ---------------------------------------------------------------
void TestDayContinuity() {
  LunarDate prev = LunarCalendar::FromSolar(1901, 1, 1);
  CHECK_TRUE(prev.valid);
  CHECK_EQ_INT(prev.year, 1900);  // 1901-01-01 属庚子年
  int failures_before = g_failures;
  for (chr::sys_days d = ToSys(1901, 1, 2); d <= ToSys(2099, 12, 31);
       d += chr::days{1}) {
    int cy, cm, cd;
    FromSys(d, &cy, &cm, &cd);
    const LunarDate cur = LunarCalendar::FromSolar(cy, cm, cd);
    bool ok = cur.valid;
    if (ok) {
      if (cur.year == prev.year && cur.month == prev.month &&
          cur.is_leap_month == prev.is_leap_month) {
        ok = (cur.day == prev.day + 1);
      } else {
        // 跨月：昨日必为廿九/三十，今日必为初一，且月号推进符合闰月次序
        ok = (cur.day == 1) && (prev.day == 29 || prev.day == 30);
        if (ok) {
          if (!prev.is_leap_month &&
              kLeapMonth[prev.year - 1900] == prev.month) {
            ok = cur.year == prev.year && cur.month == prev.month &&
                 cur.is_leap_month;
          } else if (prev.month == 12 && !prev.is_leap_month) {
            ok = cur.year == prev.year + 1 && cur.month == 1 &&
                 !cur.is_leap_month;
          } else {
            ok = cur.year == prev.year && cur.month == prev.month + 1 &&
                 !cur.is_leap_month;
          }
        }
      }
    }
    if (!ok) {
      ++g_failures;
      if (g_failures - failures_before <= 5) {
        std::printf(
            "FAIL continuity at %04d-%02d-%02d: prev={%d-%02d-%02d leap=%d} "
            "cur={%d-%02d-%02d leap=%d valid=%d}\n",
            cy, cm, cd, prev.year, prev.month, prev.day,
            (int)prev.is_leap_month, cur.year, cur.month, cur.day,
            (int)cur.is_leap_month, (int)cur.valid);
      }
      break;  // 连续性断裂后后续无意义
    }
    ++g_checks;
    prev = cur;
  }
}

// ---------------------------------------------------------------
// 切片 10：性能（工单要求单日计算 < 1ms；10 万次迭代折算）
// ---------------------------------------------------------------
void TestPerformance() {
  volatile long long sink = 0;
  const auto t0 = chr::steady_clock::now();
  constexpr int kIters = 100000;
  for (int i = 0; i < kIters; ++i) {
    const int y = 1901 + i % 199;
    const int m = i % 12 + 1;
    const int d = i % 28 + 1;
    const LunarDate ld = LunarCalendar::FromSolar(y, m, d);
    const int term = LunarCalendar::SolarTermOn(y, m, d);
    char buf[32];
    const bool ok = LunarCalendar::DisplayLabel(y, m, d, buf, sizeof(buf));
    sink += ld.day + term + (int)ok;
  }
  const auto us =
      chr::duration_cast<chr::microseconds>(chr::steady_clock::now() - t0)
          .count();
  const double avg_us = static_cast<double>(us) / kIters;
  std::printf("perf: %d mixed day computations in %.1f ms => %.2f us/day "
              "(budget 1000 us)\n",
              kIters, us / 1000.0, avg_us);
  CHECK_TRUE(avg_us < 1000.0);
  CHECK_TRUE(sink != 0);
}

}  // namespace

int main() {
  TestSpringFestivalBasics();
  TestSpringFestivalFullRange();
  TestMidAutumn();
  TestLeapMonths();
  TestLunarAnchors();
  TestNames();
  TestDisplayLabel();
  TestSolarTerms();
  TestDayContinuity();
  TestPerformance();

  std::printf("%d checks, %d failures => %s\n", g_checks, g_failures,
              g_failures == 0 ? "ALL PASS" : "FAILED");
  return g_failures == 0 ? 0 : 1;
}
