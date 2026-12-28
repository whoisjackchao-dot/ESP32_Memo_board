// 自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。
// 太阳位置子模块宿主端断言测试（工单 45；纯 C++，无第三方测试框架）。
//
// 期望值全部来自独立事实源（非本实现推导，避免同义反复）：
// - 采样值由 tools/gen_solar_reference.py 从 astral 3.2（NOAA 太阳公式的独立
//   成熟实现，精度 ~1 分钟）机械转录，覆盖二分二至/近日点前后/半小时时区；
// - 二分二至时刻（2026-03-20 14:46 / 06-21 08:25 / 09-23 00:05 /
//   12-21 20:50 UTC）与 NASA/USNO 公布值一致（web 交叉核对）；
// - 太阳正午时刻 = astral noon()（物理事件，无符号约定歧义），端到端验证
//   GMST/赤经/均时差链条；
// - 节气交叉验证走既有 LunarCalendar 引擎（其数据已与紫金山天文台年历/
//   sxtwl 逐年核对，工单 09）。
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "lunar/lunar_calendar.h"
#include "lunar/solar_position.h"

namespace {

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

#define CHECK_NEAR(actual, expected, tol, what)                       \
  do {                                                                \
    ++g_checks;                                                       \
    const double a_ = (actual);                                       \
    const double e_ = (expected);                                     \
    if (!(std::fabs(a_ - e_) <= (tol))) {                             \
      ++g_failures;                                                   \
      std::printf("FAIL %s:%d: %s => %.6f, expected %.6f (tol %.4f)\n", \
                  __FILE__, __LINE__, (what), a_, e_, (double)(tol)); \
    }                                                                 \
  } while (0)

// 圆角度量差（处理 0/360 环绕）
double CircDiff(double a, double b) {
  return std::fabs(std::fmod(a - b + 540.0, 360.0) - 180.0);
}
#define CHECK_CIRC_NEAR(actual, expected, tol, what)                  \
  do {                                                                \
    ++g_checks;                                                       \
    const double cd_ = CircDiff((actual), (expected));                \
    if (!(cd_ <= (tol))) {                                            \
      ++g_failures;                                                   \
      std::printf("FAIL %s:%d: %s => %.6f vs %.6f (circ diff %.6f > %.4f)\n", \
                  __FILE__, __LINE__, (what), (double)(actual),       \
                  (double)(expected), cd_, (double)(tol));            \
    }                                                                 \
  } while (0)

// ---- astral 3.2 采样（gen_solar_reference.py 机械转录；{unix, λ°, δ°, EoT 分}）----
struct LonSample {
  int64_t unix;
  double lon_deg;
  double dec_deg;
  double eot_min;  // astral eq_of_time = apparent − mean（分钟）
};
const LonSample kLonSamples[] = {
    {1767225600, 280.569752, -23.017542, -3.3319},   // 2026-01-01 00:00 UTC
    {1774017960, 0.005701, 0.002267, -7.3989},      // 2026-03-20 14:46 春分
    {1782030300, 90.002902, 23.438132, -1.7918},    // 2026-06-21 08:25 夏至
    {1782907200, 99.683390, 23.084683, -3.9044},    // 2026-07-01 12:00
    {1790121900, 179.996802, 0.001272, 7.4383},     // 2026-09-23 00:05 秋分
    {1797886200, 270.000563, -23.437838, 1.7406},   // 2026-12-21 20:50 冬至
    {1810362600, 54.229048, 18.827388, 3.6350},     // 2027-05-15 06:30
    {1762171200, 221.321389, -15.226517, 16.4908},  // 2025-11-03 12:00 均时差极小
    {1770811200, 322.769439, -13.925207, -14.2262}, // 2026-02-11 12:00 均时差极大
};
const int kLonSampleCount = int(sizeof(kLonSamples) / sizeof(kLonSamples[0]));

// ---- 太阳正午采样（astral noon，2026-07-01；{城市, 经度°, 正午 unix}）----
struct NoonSample {
  const char* name;
  double lon_deg;
  int64_t unix_noon;
};
const NoonSample kNoonSamples[] = {
    {"北京", 116.41, 1782879490},      // 04:18:10 UTC
    {"伦敦", -0.13, 1782907459},       // 12:04:19 UTC
    {"纽约", -74.01, 1782925190},      // 16:59:50 UTC
    {"悉尼", 151.21, 1782871138},      // 01:58:58 UTC
    {"檀香山", -157.86, 1782945314},   // 22:35:14 UTC
    {"新德里", 77.21, 1782888898},     // 06:54:58 UTC
};
const int kNoonSampleCount = int(sizeof(kNoonSamples) / sizeof(kNoonSamples[0]));

// ---- A. 视黄经/赤纬：astral 采样交叉验证 ----
void TestSunLongitudeAndDeclinationSamples() {
  for (int i = 0; i < kLonSampleCount; ++i) {
    const LonSample& s = kLonSamples[i];
    const SunPosition p = SolarPosition::At(s.unix);
    char what[64];
    std::snprintf(what, sizeof(what), "lon[%lld]", (long long)s.unix);
    CHECK_CIRC_NEAR(p.apparent_longitude_deg, s.lon_deg, 0.01, what);
    std::snprintf(what, sizeof(what), "dec[%lld]", (long long)s.unix);
    CHECK_NEAR(p.declination_deg, s.dec_deg, 0.01, what);
    // 单分量入口与快照一致
    CHECK_NEAR(SolarPosition::DeclinationDeg(s.unix), s.dec_deg, 0.01,
               "DeclinationDeg");
    CHECK_CIRC_NEAR(SolarPosition::ApparentLongitudeDeg(s.unix), s.lon_deg,
                    0.01, "ApparentLongitudeDeg");
  }
}

// ---- B. 二分二至定义锚点：δ(春/秋分)=0、δ(至)=±ε（2026 ε≈23.436°）----
void TestEquinoxSolsticeAnchors() {
  // 2026 平黄赤交角 ε0 = 23.4392911° − 0.0130042°×T（T≈0.265）≈ 23.4358°；
  // 真交角含章动 ±0.0026° → 至点 |δ| 期望 23.436±0.02（远优于工单 ±0.5°）。
  const SunPosition mar = SolarPosition::At(1774017960);  // 春分
  const SunPosition jun = SolarPosition::At(1782030300);  // 夏至
  const SunPosition sep = SolarPosition::At(1790121900);  // 秋分
  const SunPosition dec = SolarPosition::At(1797886200);  // 冬至
  CHECK_NEAR(mar.declination_deg, 0.0, 0.02, "dec@春分");
  CHECK_NEAR(sep.declination_deg, 0.0, 0.02, "dec@秋分");
  CHECK_NEAR(jun.declination_deg, 23.436, 0.02, "dec@夏至=+ε");
  CHECK_NEAR(dec.declination_deg, -23.436, 0.02, "dec@冬至=−ε");
  CHECK_CIRC_NEAR(mar.apparent_longitude_deg, 0.0, 0.02, "lon@春分=0");
  CHECK_CIRC_NEAR(jun.apparent_longitude_deg, 90.0, 0.02, "lon@夏至=90");
  CHECK_CIRC_NEAR(sep.apparent_longitude_deg, 180.0, 0.02, "lon@秋分=180");
  CHECK_CIRC_NEAR(dec.apparent_longitude_deg, 270.0, 0.02, "lon@冬至=270");
  // 赤纬全年值域（工单天文基准）：|δ| ≤ 23.44
  for (int64_t t = 1767225600; t < 1798761600; t += 86400) {  // 2026 全年逐日
    const double d = SolarPosition::DeclinationDeg(t);
    CHECK_TRUE(std::fabs(d) <= 23.44);
  }
}

// ---- C. 直射点经度：太阳正午锚点 + 均时差量级 + 线性西移 ----
void TestSubsolarLongitude() {
  // C1. 六城太阳正午（astral noon 物理事件）：subsolar == 城市经度。
  //     端到端验证 GMST + 赤经 + ΔT + 均时差整条链。
  for (int i = 0; i < kNoonSampleCount; ++i) {
    const NoonSample& s = kNoonSamples[i];
    const double sub = SolarPosition::SubsolarLongitudeDeg(s.unix_noon);
    char what[64];
    std::snprintf(what, sizeof(what), "subsolar@noon(%s)", s.name);
    CHECK_CIRC_NEAR(sub, s.lon_deg, 0.05, what);
  }

  // C2. 简化公式量级（工单天文基准）：subsolar = 15°×(12h − UTC_h) ± 4.5°
  //     （均时差极值 16.5 分钟 = 4.13° 经度）；且精确式 = 简化式 − EoT/4。
  for (int i = 0; i < kLonSampleCount; ++i) {
    const LonSample& s = kLonSamples[i];
    const double utc_hours = std::fmod((double)s.unix, 86400.0) / 3600.0;
    const double mean_sub = 15.0 * (12.0 - utc_hours);
    const double sub = SolarPosition::SubsolarLongitudeDeg(s.unix);
    // 差值取圆周度量（简化式与 subsolar 都在 [-180,180) 内可直接减后归一）
    double diff = sub - mean_sub;
    while (diff > 180.0) diff -= 360.0;
    while (diff < -180.0) diff += 360.0;
    CHECK_TRUE(std::fabs(diff) <= 4.5);
    // 与 astral EoT（apparent − mean）的定量关系：diff = −0.25°/分 × EoT
    char what[64];
    std::snprintf(what, sizeof(what), "subsolar-EoT[%lld]", (long long)s.unix);
    CHECK_NEAR(diff, -0.25 * s.eot_min, 0.05, what);
  }

  // C3. 线性西移：+1 小时 → subsolar −15°（真太阳时角速率波动 ±2% → 容差 0.5°）
  for (int i = 0; i < kLonSampleCount; ++i) {
    const int64_t t = kLonSamples[i].unix;
    const double s0 = SolarPosition::SubsolarLongitudeDeg(t);
    const double s1 = SolarPosition::SubsolarLongitudeDeg(t + 3600);
    double delta = s1 - s0;
    while (delta > 180.0) delta -= 360.0;
    while (delta < -180.0) delta += 360.0;
    CHECK_NEAR(delta, -15.0, 0.5, "subsolar hourly drift");
  }
}

// ---- 日出日落/昼长参考（astral 3.2；分钟=当地日 0 点起；polar 0 正常 1 极昼 2 极夜）----
struct SunSample {
  const char* name;
  double lat, lon;
  int tzoff_min;
  int y, mo, d;
  int sr_min, ss_min, len_min, polar;
};
const SunSample kSunSamples[] = {
    {"北京夏至", 39.90, 116.41, 480, 2026, 6, 21, 286, 1186, 899, 0},
    {"伦敦冬至", 51.51, -0.13, 0, 2026, 12, 21, 484, 953, 468, 0},
    {"纽约春分", 40.71, -74.01, -240, 2026, 3, 20, 419, 1147, 728, 0},
    {"悉尼冬至", -33.87, 151.21, 600, 2026, 6, 21, 420, 1013, 593, 0},
    {"德里7月1日", 28.61, 77.21, 330, 2026, 7, 1, 327, 1162, 835, 0},
    {"柏林7月1日", 52.52, 13.40, 120, 2026, 7, 1, 288, 1292, 1004, 0},
    {"赤道春分", 0.00, 0.00, 0, 2026, 3, 20, 364, 1090, 726, 0},
    {"斯瓦尔巴夏至", 78.22, 15.63, 120, 2026, 6, 21, -1, -1, -1, 1},
    {"斯瓦尔巴冬至", 78.22, 15.63, 60, 2026, 12, 21, -1, -1, -1, 2},
};
const int kSunSampleCount = int(sizeof(kSunSamples) / sizeof(kSunSamples[0]));

// 当地日 0 点的 UTC epoch 秒（std::chrono 民用历法，独立于被测实现）
int64_t LocalDay0Unix(const SunSample& s) {
  namespace chr = std::chrono;
  const auto days = chr::sys_days{chr::year{s.y} / chr::month{unsigned(s.mo)} /
                                  chr::day{unsigned(s.d)}};
  return int64_t(days.time_since_epoch().count()) * 86400 -
         int64_t(s.tzoff_min) * 60;
}

// ---- D. 日出日落/昼长：9 城样例（±3 分钟）+ 极昼极夜 ----
void TestSunTimesSamples() {
  for (int i = 0; i < kSunSampleCount; ++i) {
    const SunSample& s = kSunSamples[i];
    const int64_t day0 = LocalDay0Unix(s);
    // 太阳正午粗估（模型侧同一公式）：当地 12:00 − 经度时差
    const int64_t hint = day0 + 43200 - static_cast<int64_t>(s.lon * 240.0);
    const SolarPosition::SunTimes st =
        SolarPosition::SunTimesForDay(s.lat, s.lon, hint);
    if (s.polar == 1) {
      CHECK_TRUE(st.kind == SolarPosition::DayLight::kPolarDay);
      CHECK_NEAR(st.day_length_hours, 24.0, 1e-9, "极昼昼长=24");
      continue;
    }
    if (s.polar == 2) {
      CHECK_TRUE(st.kind == SolarPosition::DayLight::kPolarNight);
      CHECK_NEAR(st.day_length_hours, 0.0, 1e-9, "极夜昼长=0");
      continue;
    }
    CHECK_TRUE(st.kind == SolarPosition::DayLight::kNormal);
    CHECK_TRUE(st.sunrise_unix < st.sunset_unix);
    CHECK_TRUE(st.sunrise_unix > hint - 24 * 3600 &&
               st.sunrise_unix < hint + 24 * 3600);
    const double sr_min = (static_cast<double>(st.sunrise_unix - day0)) / 60.0;
    const double ss_min = (static_cast<double>(st.sunset_unix - day0)) / 60.0;
    char what[64];
    std::snprintf(what, sizeof(what), "sunrise(%s)", s.name);
    CHECK_NEAR(sr_min, s.sr_min, 3.0, what);
    std::snprintf(what, sizeof(what), "sunset(%s)", s.name);
    CHECK_NEAR(ss_min, s.ss_min, 3.0, what);
    std::snprintf(what, sizeof(what), "daylen(%s)", s.name);
    CHECK_NEAR(st.day_length_hours * 60.0, s.len_min, 3.0, what);
  }
}

// ---- E. DayLengthHours 结构性质（非公式复算：值域/折射延长/单调/极区钳位）----
void TestDayLengthStructure() {
  // 赤道 + δ=0：几何昼长 12h，折射+视半径修正 → ≈12h07m（权威通识 12h06-10m）
  CHECK_NEAR(SolarPosition::DayLengthHours(0.0, 0.0), 12.111, 0.05,
             "赤道昼长≈12h07m");
  // 折射延长性：任意纬度/赤纬组合，φ 与 −φ 昼长之和 ≥ 24h（90.833° 天顶角
  // 修正使两地昼长各自延长，互补和恒 >24；上界 25h 为 |φ|≤60 的非极区包络）。
  for (double dec = -23.4; dec <= 23.4; dec += 5.65) {
    for (double lat = 0.0; lat <= 60.0; lat += 15.0) {
      const double a = SolarPosition::DayLengthHours(lat, dec);
      const double b = SolarPosition::DayLengthHours(-lat, dec);
      CHECK_TRUE(a + b >= 24.0 - 1e-9 && a + b <= 25.0);
      CHECK_TRUE(a >= 0.0 && a <= 24.0);
    }
  }
  // 北半球夏季（δ=+23.436）：昼长随纬度单调不减
  double prev = 0.0;
  for (double lat = 0.0; lat <= 66.0; lat += 6.0) {
    const double len = SolarPosition::DayLengthHours(lat, 23.436);
    CHECK_TRUE(len >= prev - 1e-9);
    prev = len;
  }
  // 极区钳位：极昼界 ≈ 66.56°−0.83° ≈ 65.7°（夏至 66N 已极昼）；
  // 极夜界 ≈ 66.56°+0.83° ≈ 67.4°（冬至 68N 极夜、66N 仍有短昼 2..4h——
  // 与罗瓦涅米 66.5N 冬至昼长 ~2.2h 的公开量级一致）。
  CHECK_NEAR(SolarPosition::DayLengthHours(66.0, 23.436), 24.0, 1e-9,
             "66N 夏至极昼");
  CHECK_NEAR(SolarPosition::DayLengthHours(68.0, 23.436), 24.0, 1e-9,
             "68N 夏至极昼");
  CHECK_NEAR(SolarPosition::DayLengthHours(68.0, -23.436), 0.0, 1e-9,
             "68N 冬至极夜");
  const double len66w = SolarPosition::DayLengthHours(66.0, -23.436);
  CHECK_TRUE(len66w > 2.0 && len66w < 4.0);
  CHECK_NEAR(SolarPosition::DayLengthHours(90.0, 5.0), 24.0, 1e-9,
             "北极点极昼（分母钳位）");
  CHECK_NEAR(SolarPosition::DayLengthHours(-90.0, 5.0), 0.0, 1e-9,
             "南极点极夜（分母钳位）");
}

// ---- F. 与既有节气引擎交叉验证：2026 全部 24 节气 ----
// 引擎（独立实现+权威数据核对，工单 09）给出节气日（北京民用日）；本模块的
// 视黄经在该日内必精确扫过节气目标黄经 (285+15i)%360（容差 0.02°，
// 2 分钟步进的网格分辨率仅 0.0014°）。
void TestCrossValidateSolarTerms() {
  const int year = 2026;
  for (int term = 0; term < LunarCalendar::kTermCount; ++term) {
    // 节气 i 落在公历月 i/2+1；扫全月找 SolarTermOn 命中日
    const int month = term / 2 + 1;
    int hit_day = -1;
    for (int d = 1; d <= 31; ++d) {
      if (LunarCalendar::SolarTermOn(year, month, d) == term) {
        hit_day = d;
        break;
      }
    }
    CHECK_TRUE(hit_day > 0);
    if (hit_day <= 0) continue;
    const double target = std::fmod(285.0 + 15.0 * term, 360.0);
    // 该北京日 00:00..24:00（UTC+8 → UTC epoch = 民用日 0 点 − 8h）
    namespace chr = std::chrono;
    const auto days = chr::sys_days{chr::year{year} / chr::month{unsigned(month)} /
                                    chr::day{unsigned(hit_day)}};
    const int64_t day0_utc =
        int64_t(days.time_since_epoch().count()) * 86400 - 8 * 3600;
    double min_diff = 360.0;
    for (int64_t t = day0_utc; t <= day0_utc + 86400; t += 120) {
      const double diff =
          CircDiff(SolarPosition::ApparentLongitudeDeg(t), target);
      if (diff < min_diff) min_diff = diff;
    }
    char what[64];
    std::snprintf(what, sizeof(what), "节气%d(%s) 黄经交叉", term,
                  LunarCalendar::SolarTermName(term));
    CHECK_NEAR(min_diff, 0.0, 0.02, what);
  }
}

}  // namespace

int main() {
  TestSunLongitudeAndDeclinationSamples();
  TestEquinoxSolsticeAnchors();
  TestSubsolarLongitude();
  TestSunTimesSamples();
  TestDayLengthStructure();
  TestCrossValidateSolarTerms();

  std::printf("solar_position_test: %d checks, %d failures\n", g_checks,
              g_failures);
  return g_failures == 0 ? 0 : 1;
}
