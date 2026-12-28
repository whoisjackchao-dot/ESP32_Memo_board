// 自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。
// 纯函数历法模块实现：农历表查表 + 节气天文计算（详见 lunar_calendar.h）。
#include "lunar/lunar_calendar.h"

#include <cmath>
#include <cstring>

#include "lunar/lunar_table.h"
#include "lunar/solar_terms_data.h"

namespace {

// 内部日编号：距 1900-01-31（表锚点，1900 年春节）的天数。
constexpr int32_t DaysFromCivil(int y, int m, int d) {
  // 标准 civil->days 算法（Howard Hinnant 公开公式的自写实现）。
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);  // [0,399]
  const unsigned doy =
      static_cast<unsigned>(153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 +
      static_cast<unsigned>(d) - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

constexpr int32_t kEpochDay = DaysFromCivil(1900, 1, 31);

bool IsLeapGregorian(int y) {
  return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

bool IsValidSolarDate(int y, int m, int d) {
  static constexpr int kMonthDays[12] = {31, 28, 31, 30, 31, 30,
                                         31, 31, 30, 31, 30, 31};
  if (m < 1 || m > 12 || d < 1) {
    return false;
  }
  const int dim = kMonthDays[m - 1] + (m == 2 && IsLeapGregorian(y) ? 1 : 0);
  return d <= dim;
}

// 农历年信息位域（见 lunar_table.h）。
constexpr uint32_t MonthInfo(int lunar_year) {
  return lunar_table::kMonthInfo[lunar_year - lunar_table::kFirstYear];
}
constexpr int LeapMonthOf(uint32_t info) { return (info >> 12) & 0xF; }
constexpr bool LeapMonthBig(uint32_t info) { return (info >> 16) & 1; }
constexpr int RegularMonthDays(uint32_t info, int month) {
  return ((info >> (month - 1)) & 1) ? 30 : 29;
}

// ---- 名称表 ----
const char* const kSolarTermNames[LunarCalendar::kTermCount] = {
    "小寒", "大寒", "立春", "雨水", "惊蛰", "春分", "清明", "谷雨",
    "立夏", "小满", "芒种", "夏至", "小暑", "大暑", "立秋", "处暑",
    "白露", "秋分", "寒露", "霜降", "立冬", "小雪", "大雪", "冬至",
};
const char* const kMonthNames[12] = {"正月", "二月", "三月", "四月",
                                     "五月", "六月", "七月", "八月",
                                     "九月", "十月", "冬月", "腊月"};
const char* const kLeapMonthNames[12] = {"闰正月", "闰二月", "闰三月", "闰四月",
                                         "闰五月", "闰六月", "闰七月", "闰八月",
                                         "闰九月", "闰十月", "闰冬月", "闰腊月"};
const char* const kDayNames[30] = {
    "初一", "初二", "初三", "初四", "初五", "初六", "初七", "初八", "初九",
    "初十", "十一", "十二", "十三", "十四", "十五", "十六", "十七", "十八",
    "十九", "二十", "廿一", "廿二", "廿三", "廿四", "廿五", "廿六", "廿七",
    "廿八", "廿九", "三十",
};

// ---------------------------------------------------------------
// 节气：截断 VSOP87D 太阳视黄经 + Espenak-Meeus ΔT（与
// tools/gen_data.py 完全同一套算法/常数，全范围已对 sxtwl 逐日核对）
// ---------------------------------------------------------------

constexpr double kJ2000 = 2451545.0;
constexpr double kUnixEpochJd = 2440587.5;
constexpr double kBeijingOffset = 8.0 / 24.0;
constexpr double kRad = 0.01745329251994329577;
constexpr double kDeg = 57.29577951308232088;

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

// 太阳视黄经（度, 真春分点）与日地距离（AU），输入 JDE（TT）。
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
  // IAU-1980 章动主项 + 光行差
  const double dpsi = (-17.20 * std::sin(om) - 1.32 * std::sin(2 * ls) -
                       0.23 * std::sin(2 * lm) + 0.21 * std::sin(2 * om)) /
                      3600.0;
  const double aberr = -20.4898 / (3600.0 * r);
  double lon = std::fmod(theta + dpsi + aberr, 360.0);
  if (lon < 0.0) {
    lon += 360.0;
  }
  *lon_deg = lon;
  *radius_au = r;
}

// 太阳视黄经达到 target_deg 的 JDE（TT），在 year 附近求根。
double LongitudeTimeJde(double target_deg, int year) {
  const double target = std::fmod(target_deg, 360.0);
  const double jd_jan1 = DaysFromCivil(year, 1, 1) + kUnixEpochJd;
  const double l0 =
      std::fmod(280.4665 + 0.98564736 * (jd_jan1 - kJ2000), 360.0);
  double jd = jd_jan1 +
              std::fmod(target - l0 + 360.0, 360.0) / 0.98564736;
  double jde = jd + DeltaTSeconds(year) / 86400.0;
  for (int i = 0; i < 30; ++i) {
    double lon, r;
    SunApparent(jde, &lon, &r);
    double diff = std::fmod(target - lon + 540.0, 360.0) - 180.0;
    if (std::fabs(diff) < 1e-9) {
      break;
    }
    jde += diff / 360.0 * 365.25;
  }
  return jde;
}

// 节气 day（内部日编号）：JDE -> 北京时间（UTC+8）民用日。
int32_t SolarTermDay(int year, int term_index) {
  const double target = std::fmod(285.0 + 15.0 * term_index, 360.0);
  const double jde = LongitudeTimeJde(target, year);
  const double t_year = 2000.0 + (jde - kJ2000) / 365.25;
  const double jd_ut = jde - DeltaTSeconds(t_year) / 86400.0;
  const double beijing_jd = jd_ut + kBeijingOffset;
  const int32_t unix_days =
      static_cast<int32_t>(std::floor(beijing_jd - kUnixEpochJd));
  return unix_days - kEpochDay;
}

}  // namespace

LunarDate LunarCalendar::FromSolar(int year, int month, int day) {
  LunarDate out{};
  if (year < kMinSolarYear || year > kMaxSolarYear ||
      !IsValidSolarDate(year, month, day)) {
    return out;
  }
  const int32_t offset = DaysFromCivil(year, month, day) - kEpochDay;
  if (offset < 0) {
    return out;
  }
  // 二分查找农历年：最大的 lo 使 kSpringFestivalOffset[lo] <= offset
  int lo = 0;
  int hi = lunar_table::kLastOffsetYear - lunar_table::kFirstYear;  // 2101-1900
  while (lo < hi) {
    const int mid = (lo + hi + 1) / 2;
    if (lunar_table::kSpringFestivalOffset[mid] <= offset) {
      lo = mid;
    } else {
      hi = mid - 1;
    }
  }
  const int lunar_year = lunar_table::kFirstYear + lo;
  if (lunar_year > lunar_table::kLastYear) {
    return out;
  }
  const uint32_t info = MonthInfo(lunar_year);
  const int leap = LeapMonthOf(info);
  int rem = offset - lunar_table::kSpringFestivalOffset[lo];
  for (int m = 1; m <= 12; ++m) {
    const int len = RegularMonthDays(info, m);
    if (rem < len) {
      out.year = lunar_year;
      out.month = m;
      out.day = rem + 1;
      out.is_leap_month = false;
      out.valid = true;
      return out;
    }
    rem -= len;
    if (m == leap) {
      const int leap_len = LeapMonthBig(info) ? 30 : 29;
      if (rem < leap_len) {
        out.year = lunar_year;
        out.month = m;
        out.day = rem + 1;
        out.is_leap_month = true;
        out.valid = true;
        return out;
      }
      rem -= leap_len;
    }
  }
  return out;  // 表自洽时不可达（下一年春节即边界）
}

int LunarCalendar::SolarTermOn(int year, int month, int day) {
  if (year < kMinSolarYear || year > kMaxSolarYear ||
      !IsValidSolarDate(year, month, day)) {
    return -1;
  }
  const int32_t offset = DaysFromCivil(year, month, day) - kEpochDay;
  const int first_term = (month - 1) * 2;
  for (int ti = first_term; ti <= first_term + 1; ++ti) {
    if (SolarTermDay(year, ti) == offset) {
      return ti;
    }
  }
  return -1;
}

const char* LunarCalendar::SolarTermName(int term_index) {
  if (term_index < 0 || term_index >= kTermCount) {
    return nullptr;
  }
  return kSolarTermNames[term_index];
}

const char* LunarCalendar::LunarMonthName(int month, bool is_leap) {
  if (month < 1 || month > 12) {
    return nullptr;
  }
  return is_leap ? kLeapMonthNames[month - 1] : kMonthNames[month - 1];
}

const char* LunarCalendar::LunarDayName(int day) {
  if (day < 1 || day > 30) {
    return nullptr;
  }
  return kDayNames[day - 1];
}

bool LunarCalendar::DisplayLabel(int year, int month, int day, char* buf,
                                 size_t buf_size) {
  if (buf == nullptr || buf_size == 0) {
    return false;
  }
  const char* text = nullptr;
  const int term = SolarTermOn(year, month, day);
  if (term >= 0) {
    text = kSolarTermNames[term];
  } else {
    const LunarDate ld = FromSolar(year, month, day);
    if (!ld.valid) {
      return false;
    }
    if (ld.day == 1 || ld.day == 15) {
      text = LunarMonthName(ld.month, ld.is_leap_month);
    } else {
      text = LunarDayName(ld.day);
    }
  }
  if (text == nullptr) {
    return false;
  }
  const size_t len = std::strlen(text) + 1;
  if (len > buf_size) {
    return false;
  }
  std::memcpy(buf, text, len);
  return true;
}
