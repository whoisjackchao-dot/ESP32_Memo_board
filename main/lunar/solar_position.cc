// 自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。
// 太阳位置纯函数实现（工单 45）。算法：截断 VSOP87D（solar_terms_data.h，
// 与 lunar_calendar.cc 节气引擎同源数据）→ 视黄经 λ；黄道→赤道坐标（真
// 黄赤交角）→ 赤经 α / 赤纬 δ；GMST − α → 格林尼治时角 → 直射点经度。
// 详细精度/验证记录见 solar_position.h 头注释。
#include "lunar/solar_position.h"

#include <cmath>

#include "lunar/solar_terms_data.h"

namespace {

constexpr double kJ2000 = 2451545.0;
constexpr double kUnixEpochJd = 2440587.5;
constexpr double kRad = 0.01745329251994329577;
constexpr double kDeg = 57.29577951308232088;

// Espenak-Meeus ΔT 多项式（TT − UT，秒；与 lunar_calendar.cc 同款公式，
// 本文件独立实现——lunar 模块纪律：只增不改）。
double DeltaTSeconds(double year) {
  double t;
  if (year < 1920.0) {
    t = year - 1900.0;
    return -2.79 + 1.494119 * t - 0.0598939 * t * t + 0.0061966 * t * t * t -
           0.000197 * t * t * t * t;
  } else if (year < 1941.0) {
    t = year - 1920.0;
    return 21.20 + 0.84493 * t - 0.076100 * t * t + 0.0020936 * t * t * t;
  } else if (year < 1961.0) {
    t = year - 1950.0;
    return 29.07 + 0.407 * t - t * t / 233.0 + t * t * t / 2547.0;
  } else if (year < 1986.0) {
    t = year - 1975.0;
    return 45.45 + 1.067 * t - t * t / 260.0 - t * t * t / 718.0;
  } else if (year < 2005.0) {
    t = year - 2000.0;
    return 63.86 + 0.3345 * t - 0.060374 * t * t + 0.0017275 * t * t * t +
           0.000651814 * t * t * t * t + 0.00002373599 * t * t * t * t * t;
  } else if (year < 2050.0) {
    t = year - 2000.0;
    return 62.92 + 0.32217 * t + 0.005589 * t * t;
  }
  t = (year - 1820.0) / 100.0;
  return -20.0 + 32.0 * t * t - 0.5628 * (2150.0 - year);
}

double SeriesSum(const double (*terms)[3], int count, double tau) {
  double s = 0.0;
  for (int i = 0; i < count; ++i) {
    s += terms[i][0] * std::cos(terms[i][1] + terms[i][2] * tau);
  }
  return s;
}

double Norm360(double deg) {
  const double d = std::fmod(deg, 360.0);
  return d < 0.0 ? d + 360.0 : d;
}

double Norm180(double deg) {
  double d = std::fmod(deg + 180.0, 360.0);
  if (d < 0.0) d += 360.0;
  return d - 180.0;
}

// 太阳视黄经（度）与日地距离（AU），输入 JDE（TT）。与 lunar_calendar.cc
// SunApparent 同一套截断 VSOP87D + IAU-1980 章动主项 + 光行差（独立实现）。
void SunApparent(double jde_tt, double* lon_deg, double* radius_au) {
  const double tau = (jde_tt - kJ2000) / 365250.0;
  const double l =
      (SeriesSum(kEarthL0, kEarthL0Count, tau) +
       tau * (SeriesSum(kEarthL1, kEarthL1Count, tau) +
              tau * (SeriesSum(kEarthL2, kEarthL2Count, tau) +
                     tau * (SeriesSum(kEarthL3, kEarthL3Count, tau) +
                            tau * SeriesSum(kEarthL4, kEarthL4Count, tau))))) /
      1e8;
  const double r =
      (SeriesSum(kEarthR0, kEarthR0Count, tau) +
       tau * (SeriesSum(kEarthR1, kEarthR1Count, tau) +
              tau * (SeriesSum(kEarthR2, kEarthR2Count, tau) +
                     tau * SeriesSum(kEarthR3, kEarthR3Count, tau)))) /
      1e8;
  const double theta = l * kDeg + 180.0;  // 地心几何黄经
  const double t = tau * 10.0;
  const double om = kRad * (125.04452 - 1934.136261 * t + 0.0020708 * t * t +
                            t * t * t / 450000.0);
  const double ls = kRad * (280.4665 + 36000.7698 * t);
  const double lm = kRad * (218.3165 + 481267.8813 * t);
  const double dpsi = (-17.20 * std::sin(om) - 1.32 * std::sin(2 * ls) -
                       0.23 * std::sin(2 * lm) + 0.21 * std::sin(2 * om)) /
                      3600.0;
  const double aberr = -20.4898 / (3600.0 * r);
  *lon_deg = Norm360(theta + dpsi + aberr);
  *radius_au = r;
}

}  // namespace

SunPosition SolarPosition::At(int64_t unix_seconds) {
  SunPosition out;
  const double jd_ut = static_cast<double>(unix_seconds) / 86400.0 + kUnixEpochJd;
  const double year = 2000.0 + (jd_ut - kJ2000) / 365.25;
  const double jde_tt = jd_ut + DeltaTSeconds(year) / 86400.0;

  // 1) 视黄经 λ（截断 VSOP87D + 章动 + 光行差，与节气引擎同源）
  double radius_au = 0.0;
  SunApparent(jde_tt, &out.apparent_longitude_deg, &radius_au);
  const double lon_rad = out.apparent_longitude_deg * kRad;

  // 2) 真黄赤交角 ε = ε0(IAU1976) + 章动主项 Δε（Meeus 第 22/25 章）
  const double t_cent = (jde_tt - kJ2000) / 36525.0;
  const double eps0_deg =
      23.0 + (26.0 + 21.448 / 60.0) / 60.0 -
      (46.8150 * t_cent + 0.00059 * t_cent * t_cent -
       0.001813 * t_cent * t_cent * t_cent) /
          3600.0;
  const double om = kRad * (125.04452 - 1934.136261 * t_cent);
  const double eps_deg = eps0_deg + 0.00256 * std::cos(om);
  const double eps_rad = eps_deg * kRad;

  // 3) 黄道 → 赤道：赤经 α / 赤纬 δ
  const double sin_lon = std::sin(lon_rad);
  const double cos_lon = std::cos(lon_rad);
  out.right_ascension_deg =
      Norm360(std::atan2(std::cos(eps_rad) * sin_lon, cos_lon) * kDeg);
  out.declination_deg = std::asin(std::sin(eps_rad) * sin_lon) * kDeg;

  // 4) 直射点经度 = −格林尼治时角 GHA（GHA = GMST − α；UT1≈UTC，
  //    |ΔUT1| < 0.9s → 误差 < 0.004°，见头注释）
  const double gmst = Norm360(280.46061837 + 360.98564736629 * (jd_ut - kJ2000));
  out.subsolar_longitude_deg = Norm180(-(gmst - out.right_ascension_deg));
  return out;
}

double SolarPosition::DeclinationDeg(int64_t unix_seconds) {
  return At(unix_seconds).declination_deg;
}

double SolarPosition::SubsolarLongitudeDeg(int64_t unix_seconds) {
  return At(unix_seconds).subsolar_longitude_deg;
}

double SolarPosition::ApparentLongitudeDeg(int64_t unix_seconds) {
  return At(unix_seconds).apparent_longitude_deg;
}

namespace {

// 半日弧时角 H0（度）：cos H0 = (cos z0 − sinφ·sinδ) / (cosφ·cosδ)。
// 返回 true = 正常升降（*half_arc_deg 有效）；false = 极昼/极夜（*polar_day
// 给出类别）。分母退化（|cosφ·cosδ|→0，极点）时按分子符号钳位。
bool HalfDayArcDeg(double lat_deg, double dec_deg, double zenith_deg,
                   double* half_arc_deg, bool* polar_day) {
  const double lat = lat_deg * kRad;
  const double dec = dec_deg * kRad;
  const double num =
      std::cos(zenith_deg * kRad) - std::sin(lat) * std::sin(dec);
  const double den = std::cos(lat) * std::cos(dec);
  double cos_h;
  if (std::fabs(den) < 1e-12) {
    cos_h = (num < 0.0) ? -2.0 : 2.0;  // 极区退化：num<0 = 太阳整日不落
  } else {
    cos_h = num / den;
  }
  if (cos_h <= -1.0) {
    *polar_day = true;
    *half_arc_deg = 180.0;
    return false;
  }
  if (cos_h >= 1.0) {
    *polar_day = false;
    *half_arc_deg = 0.0;
    return false;
  }
  *polar_day = false;
  *half_arc_deg = std::acos(cos_h) * kDeg;
  return true;
}

}  // namespace

SolarPosition::SunTimes SolarPosition::SunTimesForDay(double lat_deg,
                                                      double lon_deg,
                                                      int64_t day_hint_unix) {
  SunTimes out;
  // 1) 真太阳正午：解 subsolar_lon(t) == lon_deg。subsolar 西移速率
  //    ≈ 15.041°/h（恒星日口径），牛顿迭代 3 次足够（初值偏差 ≤ 均时差
  //    16.5 分钟 ≈ 4.1°；每轮收缩 >97%）。
  int64_t t_noon = day_hint_unix;
  for (int i = 0; i < 3; ++i) {
    double diff = SubsolarLongitudeDeg(t_noon) - lon_deg;
    while (diff > 180.0) diff -= 360.0;
    while (diff < -180.0) diff += 360.0;
    if (std::fabs(diff) < 1e-4) break;  // < 0.024s
    t_noon += static_cast<int64_t>(std::llround(diff / 15.041 * 3600.0));
  }

  // 2) 正午赤纬 → 昼长 / 半日弧（极昼极夜在此判定）
  double half_arc = 0.0;
  bool polar_day = false;
  const double dec_noon = DeclinationDeg(t_noon);
  if (!HalfDayArcDeg(lat_deg, dec_noon, kSunriseZenithDeg, &half_arc,
                     &polar_day)) {
    out.kind = polar_day ? DayLight::kPolarDay : DayLight::kPolarNight;
    out.day_length_hours = polar_day ? 24.0 : 0.0;
    return out;
  }
  out.kind = DayLight::kNormal;
  out.day_length_hours = 2.0 * half_arc / 15.0;

  // 3) 升降时刻各做一次赤纬精化（δ 在 ±H0 窗口内漂移最大 ~0.2°，
  //    一次精化后残差 < 1 分钟）
  const double half_sec = half_arc / 15.0 * 3600.0;
  int64_t t_rise = t_noon - static_cast<int64_t>(std::llround(half_sec));
  int64_t t_set = t_noon + static_cast<int64_t>(std::llround(half_sec));
  double half_r = half_arc, half_s = half_arc;
  bool pd = false;
  if (HalfDayArcDeg(lat_deg, DeclinationDeg(t_rise), kSunriseZenithDeg,
                    &half_r, &pd)) {
    t_rise = t_noon -
             static_cast<int64_t>(std::llround(half_r / 15.0 * 3600.0));
  }
  if (HalfDayArcDeg(lat_deg, DeclinationDeg(t_set), kSunriseZenithDeg,
                    &half_s, &pd)) {
    t_set = t_noon +
            static_cast<int64_t>(std::llround(half_s / 15.0 * 3600.0));
  }
  out.sunrise_unix = t_rise;
  out.sunset_unix = t_set;
  return out;
}

double SolarPosition::DayLengthHours(double lat_deg, double declination_deg) {
  double half_arc = 0.0;
  bool polar_day = false;
  if (!HalfDayArcDeg(lat_deg, declination_deg, kSunriseZenithDeg, &half_arc,
                     &polar_day)) {
    return polar_day ? 24.0 : 0.0;
  }
  return 2.0 * half_arc / 15.0;
}
