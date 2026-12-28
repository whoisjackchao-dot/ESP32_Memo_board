// 自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。
// 公历 <-> 中国农历转换与二十四节气计算（纯函数历法模块）。
//
// - 硬件无关：不依赖任何 ESP-IDF / 外设 API，可同时编入设备固件与
//   宿主（模拟器 / PC 断言测试）目标。
// - 时区约定：所有农历日与节气日均按北京时间（UTC+8）民用日界定，
//   与紫金山天文台《中国天文年历》及权威万年历一致。
// - 覆盖范围：公历 1901-01-01 .. 2099-12-31（含端点）。
//
// 数据来源说明：农历表为通用历法事实数据（朔日/闰月/月大小），由
// test/host/lunar/tools/gen_data.py 依据公开天文算法（VSOP87、Meeus
// 《Astronomical Algorithms》第 49 章朔日公式、Espenak-Meeus ΔT 多项式）
// 生成，并与权威数据（lunarnewyear.net 1900-2100 春节/闰月数据集
// CC BY 4.0、香港天文台/台湾气象局节气时刻、日历网节气表）逐年核对。
// 节气为运行时天文计算（太阳视黄经每 15° 一个节气）。代码全部自写。
#ifndef MAIN_LUNAR_LUNAR_CALENDAR_H_
#define MAIN_LUNAR_LUNAR_CALENDAR_H_

#include <cstddef>

// 农历日期（转换结果）。
struct LunarDate {
  int year = 0;                 // 农历年（以该农历年正月初一所在公历年命名）
  int month = 0;                // 农历月 1..12（不含闰月标记本身）
  int day = 0;                  // 农历日 1..30
  bool is_leap_month = false;   // 该月是否为闰月
  bool valid = false;           // 转换是否成功（输入在覆盖范围内且合法）
};

class LunarCalendar {
 public:
  // 公历覆盖范围（含端点）。
  static constexpr int kMinSolarYear = 1901;
  static constexpr int kMaxSolarYear = 2099;

  // 节气索引：按公历年内顺序，0=小寒(1月) 1=大寒(1月) 2=立春(2月) ...
  // 22=大雪(12月) 23=冬至(12月)。第 i 个节气对应太阳视黄经
  // (285 + 15*i) mod 360 度。
  static constexpr int kTermCount = 24;

  // 公历 -> 农历。日期非法或超出覆盖范围时返回 valid=false 的结果。
  static LunarDate FromSolar(int year, int month, int day);

  // 当日所逢节气索引 0..23；当日无节气或日期超出范围返回 -1。
  static int SolarTermOn(int year, int month, int day);

  // 节气中文名（"小寒".."冬至"）。索引越界返回 nullptr。
  static const char* SolarTermName(int term_index);

  // 农历月名："正月".."十月"、"冬月"、"腊月"；闰月返回带前缀名称
  // （如 "闰四月"）。month 越界返回 nullptr。
  static const char* LunarMonthName(int month, bool is_leap);

  // 农历日名："初一".."初十"、"十一".."十九"、"二十"、"廿一".."廿九"、
  // "三十"。day 越界返回 nullptr。
  static const char* LunarDayName(int day);

  // 月历格显示文本，优先级：节气 > 农历初一/十五的月名 > 农历日名。
  // 结果以 UTF-8 写入 buf（NUL 结尾）。有内容写入时返回 true；
  // 日期超出范围或 buf_size 不足时返回 false。
  static bool DisplayLabel(int year, int month, int day, char* buf,
                           size_t buf_size);
};

#endif  // MAIN_LUNAR_LUNAR_CALENDAR_H_
