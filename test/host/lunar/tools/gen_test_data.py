# -*- coding: utf-8 -*-
"""从 reference/chinese-new-year-dates.csv 与 observed_data.py 生成 C++ 测试
期望数据（test/host/lunar/expected_data.inc）。

期望值机械转录自权威数据文件（不经本模块推导），避免人工二次转录错误。
自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。

用法: python gen_test_data.py   （在 tools/ 目录下运行，重新生成 .inc）
"""
import csv
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import observed_data as OBS  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
CSV_PATH = os.path.join(HERE, "reference", "chinese-new-year-dates.csv")
OUT_PATH = os.path.join(HERE, "..", "expected_data.inc")


def main():
    rows = {}
    with open(CSV_PATH, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            y = int(row["year"])
            _y, m, d = map(int, row["chinese_new_year"].split("-"))
            rows[y] = (m, d, int(row["leap_month"]))

    out = []
    out.append("// 生成文件——请勿手改。由 tools/gen_test_data.py 从权威参考数据")
    out.append("// 机械转录生成（来源与许可见 tools/reference/README.md）。")
    out.append("// 期望值独立于被测实现（非同义反复）。")
    out.append("")
    out.append("// 春节公历 (月,日) 与闰月号，索引 = 公历年 - 1900（1900..2100）。")
    out.append("// 来源: lunarnewyear.net chinese-new-year-dates.csv (CC BY 4.0)。")
    out.append("constexpr unsigned char kSfMonth[201] = {")
    out.append("    " + ", ".join(str(rows[y][0]) for y in range(1900, 2101)))
    out.append("};")
    out.append("constexpr unsigned char kSfDay[201] = {")
    out.append("    " + ", ".join(str(rows[y][1]) for y in range(1900, 2101)))
    out.append("};")
    out.append("constexpr unsigned char kLeapMonth[201] = {")
    out.append("    " + ", ".join(str(rows[y][2]) for y in range(1900, 2101)))
    out.append("};")
    out.append("")

    out.append("// 中秋节（八月十五）公历日期，多源一致（见 reference/README.md）。")
    out.append("struct FestivalDate { int year; unsigned char month; unsigned char day; };")
    ma = sorted((y, md) for y, md in OBS.MID_AUTUMN.items())
    out.append("constexpr FestivalDate kMidAutumn[] = {")
    for y, (m, d) in ma:
        out.append(f"    {{{y}, {m}, {d}}},")
    out.append("};")
    out.append("")

    out.append("// 节气日期（day=0 表示该节气无权威数据, 不校验）。索引即节气序号。")
    out.append("struct TermYearData { int year; unsigned char day[24]; };")
    out.append("constexpr TermYearData kTermDays[] = {")
    for year in sorted(OBS.SOLAR_TERM_DATES_HARD):
        entries = OBS.SOLAR_TERM_DATES_HARD[year]
        days = []
        for ti in range(24):
            md = entries[ti] if ti < len(entries) else None
            if md is not None:
                assert md[0] == ti // 2 + 1, f"{year}#{ti}: month {md[0]}"
                days.append(str(md[1]))
            else:
                days.append("0")
        out.append(f"    {{{year}, {{{', '.join(days)}}}}},")
    out.append("};")
    out.append("")

    out.append("// 农历锚点: 公历日期 -> (农历年, 月, 日, 闰)。")
    out.append("struct LunarAnchor { int sy, sm, sd; int ly, lm, ld; bool leap; };")
    out.append("constexpr LunarAnchor kLunarAnchors[] = {")
    for (sy, sm, sd), (ly, lm, ld, leap) in sorted(OBS.LUNAR_ANCHORS.items()):
        out.append(f"    {{{sy}, {sm}, {sd}, {ly}, {lm}, {ld}, {'true' if leap else 'false'}}},")
    out.append("};")

    with open(OUT_PATH, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out) + "\n")
    print("written:", os.path.abspath(OUT_PATH))


if __name__ == "__main__":
    main()
