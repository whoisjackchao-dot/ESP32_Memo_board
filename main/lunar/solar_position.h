// 自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。
// 太阳位置纯函数子模块（工单 45 世界时钟 v2：昼夜晨昏线地图 + 日出日落/昼长）。
//
// - 硬件无关：与 lunar_calendar 同约束，可同时编入设备固件与宿主（模拟器 /
//   PC 断言测试）目标。
// - VSOP 截断序列复用 lunar/solar_terms_data.h —— 太阳视黄经与既有节气引擎
//   （lunar_calendar.cc SunApparent，同一份数据/同一套算法）同源；本文件是
//   lunar 模块的纯增量（不改动既有函数）。
// - 时间口径：输入 UTC epoch 秒，UT1≈UTC（|ΔUT1| < 0.9s → 直射点经度误差
//   < 0.004°，在 400px 地图上 < 0.004px，可忽略）；TT = UT + ΔT，ΔT 用
//   Espenak-Meeus 多项式（与 lunar_calendar.cc 同款公式，本文件独立实现）。
//
// 精度与验证（test/host/lunar/solar_position_test.cc，参考值由
// tools/gen_solar_reference.py 从 astral 3.2〔NOAA 公式独立实现〕机械转录）：
// - 视黄经/赤纬：9 个采样时刻（含二分二至）±0.01°；
// - 二分二至定义锚点：春/秋分 δ=0、夏至 δ=+ε、冬至 δ=−ε（2026 黄赤交角
//   ≈23.436°）±0.02°；
// - 直射点经度：6 城太阳正午时刻（astral noon）subsolar==城市经度 ±0.05°；
//   均时差量级 |subsolar − 15°×(12h−UTC_h)| ≤ 4.5°（≈18 分钟）；
//   线性度：每小时西移 15°±0.5°；
// - 日出日落/昼长：9 城样例（赤道/两至/两分/半小时时区/极昼极夜）±3 分钟；
// - 与既有节气引擎交叉验证：2026 年 24 节气日（北京时间民用日）内逐 2 分钟
//   扫描，|λ(t) − 节气目标黄经| 最小值 < 0.02°（节气时刻必落引擎给出的日内）。
#ifndef MAIN_LUNAR_SOLAR_POSITION_H_
#define MAIN_LUNAR_SOLAR_POSITION_H_

#include <cstdint>

// 太阳位置快照（角度单位：度）。
struct SunPosition {
  double apparent_longitude_deg = 0;  // 视黄经 λ [0,360)（真春分点，含章动/光行差）
  double right_ascension_deg = 0;     // 赤经 α [0,360)
  double declination_deg = 0;         // 赤纬 δ [-23.44,+23.44]
  double subsolar_longitude_deg = 0;  // 直射点经度（东正）[-180,180)
};

class SolarPosition {
 public:
  // 日出日落计算的天顶角（度）：90°50' = 90° + 大气折射 34' + 太阳视半径 16'
  // 的常规修正（Meeus《Astronomical Algorithms》第 28 章 / NOAA 同参）。
  static constexpr double kSunriseZenithDeg = 90.833;

  // UTC epoch 秒 → 太阳位置快照。
  static SunPosition At(int64_t unix_seconds);

  // 单分量便捷入口（昼夜地图逐分钟重算用）。
  static double DeclinationDeg(int64_t unix_seconds);
  static double SubsolarLongitudeDeg(int64_t unix_seconds);
  static double ApparentLongitudeDeg(int64_t unix_seconds);

  // ---- 日出日落 / 昼长 ----
  enum class DayLight : uint8_t {
    kNormal = 0,     // 正常升降
    kPolarDay = 1,   // 极昼（太阳整日不落）
    kPolarNight = 2, // 极夜（太阳整日不出）
  };
  struct SunTimes {
    DayLight kind = DayLight::kNormal;
    int64_t sunrise_unix = 0;     // 日出时刻（UTC epoch 秒；仅 kNormal 有效）
    int64_t sunset_unix = 0;      // 日落时刻（UTC epoch 秒；仅 kNormal 有效）
    double day_length_hours = 0;  // 昼长：kPolarDay=24 / kPolarNight=0
  };

  // 求 day_hint_unix 附近那个"太阳日"（真太阳正午所在的民用日）的升降时刻。
  // day_hint_unix 传目标日的太阳正午粗估即可（如 UTC 12:00 − 经度/15° 小时）；
  // 返回值中 sunrise < 真太阳正午 < sunset，跨 UTC 日界正确（时刻是绝对的）。
  static SunTimes SunTimesForDay(double lat_deg, double lon_deg,
                                 int64_t day_hint_unix);

  // 给定赤纬下某纬度的昼长（小时）：= 2×arccos(−tanφ·tanδ 修正项)/15；
  // 极昼返回 24、极夜返回 0（cos H0 越界钳位）。
  static double DayLengthHours(double lat_deg, double declination_deg);
};

#endif  // MAIN_LUNAR_SOLAR_POSITION_H_
