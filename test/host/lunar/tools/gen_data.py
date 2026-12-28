# -*- coding: utf-8 -*-
"""农历表 / 节气数据生成与验证工具（开发期工具，不进固件）。

自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。所用天文算法与常数均为公开出版的
通用历法知识（事实数据，非 GPL 代码）：
- 太阳视黄经: 截断 VSOP87D 地球序列（vsop_trunc.py，源出 VSOP87/
  Bretagnon & Francou，转引自 pyplanets 文档；NREL SPA 同量级精度）
  + IAU-1980 章动主项 + 光行差 -20.4898"/R。
- 朔（新月）: Meeus《Astronomical Algorithms》第 49 章公式
  （49.1-49.7 + 新月修正 25 项 + 行星项 14 项），精度数秒。
- ΔT (TT-UT): Espenak & Meeus (NASA TP-2006) 分段多项式。
- 农历编目: 标准定朔定气规则——月首为朔日（北京时间），含冬至之月为
  十一月；两个冬至之间若有 13 个月，则第一个不含中气（黄经 30° 整数倍）
  的月为闰月。

功能：
1) 计算 1900-2100 各农历年数据（春节偏移、闰月、月大小）；
2) 对照权威数据验证（见 observed_data.py 与 reference/ 的来源说明）；
3) 输出 C++ 数据头文件:
   main/lunar/lunar_table.h 与 main/lunar/solar_terms_data.h
4) 节气/朔的"贴近午夜"裕量分析（报告距北京时间午夜 < 10 分钟的事件，
   这些事件的日期归属需人工对照权威历书复核）。

用法: python gen_data.py [--no-emit]
"""
import csv
import math
import os
import sys
from datetime import date, datetime, timedelta

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from vsop_trunc import EARTH_L, EARTH_R  # noqa: E402
import observed_data as OBS  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
CSV_PATH = os.path.join(HERE, "reference", "chinese-new-year-dates.csv")

J2000 = 2451545.0
UNIX_EPOCH_JD = 2440587.5  # 1970-01-01 00:00 UT
BEIJING_OFFSET = 8.0 / 24.0
# 1928 年前历书沿用北京地方平时（东经 116°25' ≈ UTC+7:45:40）定朔日界；
# 1928-01-01 起（民国改行东八区标准时）用 UTC+8。1921-1932 年间无任何
# 朔落在两种日界的差异窗口内（见裕量分析），故切换年取 1928 不产生可
# 观测差异。节气时刻各权威现代历表均按 UTC+8 发布，全程用 UTC+8。
BEIJING_LMT_OFFSET = (7 + 45 / 60.0 + 40 / 3600.0) / 24.0
RAD = math.pi / 180.0

# ---------------------------------------------------------------
# 民用日 <-> 天数（Howard Hinnant 公开算法，days = 距 1970-01-01 天数）
# ---------------------------------------------------------------

def days_from_civil(y, m, d):
    y -= m <= 2
    era = (y if y >= 0 else y - 399) // 400
    yoe = y - era * 400
    doy = (153 * (m + (-3 if m > 2 else 9)) + 2) // 5 + d - 1
    doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
    return era * 146097 + doe - 719468

def civil_from_days(z):
    z += 719468
    era = (z if z >= 0 else z - 146096) // 146097
    doe = z - era * 146097
    yoe = (doe - doe // 1460 + doe // 36524 - doe // 146096) // 365
    y = yoe + era * 400
    doy = doe - (365 * yoe + yoe // 4 - yoe // 100)
    mp = (5 * doy + 2) // 153
    d = doy - (153 * mp + 2) // 5 + 1
    m = mp + (3 if mp < 10 else -9)
    return (y + (m <= 2), m, d)

EPOCH_1900_SPRING = days_from_civil(1900, 1, 31)  # 1900 年春节（表锚点）
LMT_SWITCH_DAYS = days_from_civil(1928, 1, 1)     # 东八区标准时切换点

# ---------------------------------------------------------------
# ΔT（秒, TT-UT）：Espenak & Meeus 2006 分段多项式
# ---------------------------------------------------------------

def delta_t_seconds(y):
    if y < 1920.0:
        t = y - 1900.0
        return -2.79 + 1.494119 * t - 0.0598939 * t**2 + 0.0061966 * t**3 - 0.000197 * t**4
    if y < 1941.0:
        t = y - 1920.0
        return 21.20 + 0.84493 * t - 0.076100 * t**2 + 0.0020936 * t**3
    if y < 1961.0:
        t = y - 1950.0
        return 29.07 + 0.407 * t - t**2 / 233.0 + t**3 / 2547.0
    if y < 1986.0:
        t = y - 1975.0
        return 45.45 + 1.067 * t - t**2 / 260.0 - t**3 / 718.0
    if y < 2005.0:
        t = y - 2000.0
        return (63.86 + 0.3345 * t - 0.060374 * t**2 + 0.0017275 * t**3
                + 0.000651814 * t**4 + 0.00002373599 * t**5)
    if y < 2050.0:
        t = y - 2000.0
        return 62.92 + 0.32217 * t + 0.005589 * t**2
    return -20.0 + 32.0 * ((y - 1820.0) / 100.0) ** 2 - 0.5628 * (2150.0 - y)

def jde_to_year(jde):
    return 2000.0 + (jde - J2000) / 365.25

# ---------------------------------------------------------------
# 太阳视黄经（度, 真春分点）与地球日心距离（AU），输入 JDE(TT)
# ---------------------------------------------------------------

def _vsop_sum(sections, tau):
    total = 0.0
    tp = 1.0
    for sec in sections:
        s = 0.0
        for A, B, C in sec:
            s += A * math.cos(B + C * tau)
        total += s * tp
        tp *= tau
    return total

def sun_apparent(jde_tt):
    tau = (jde_tt - J2000) / 365250.0
    L = _vsop_sum(EARTH_L, tau) / 1e8       # rad, 日心
    R = _vsop_sum(EARTH_R, tau) / 1e8       # AU
    theta = math.degrees(L) + 180.0         # 地心几何黄经
    T = tau * 10.0
    om = math.radians(125.04452 - 1934.136261 * T + 0.0020708 * T * T + T**3 / 450000.0)
    ls = math.radians(280.4665 + 36000.7698 * T)
    lm = math.radians(218.3165 + 481267.8813 * T)
    dpsi = (-17.20 * math.sin(om) - 1.32 * math.sin(2 * ls)
            - 0.23 * math.sin(2 * lm) + 0.21 * math.sin(2 * om)) / 3600.0
    app = theta + dpsi - 20.4898 / (3600.0 * R)
    return app % 360.0, R

# ---------------------------------------------------------------
# 节气/中气/冬至时刻：解 太阳视黄经 == target（度）
# ---------------------------------------------------------------

def longitude_time_jde(target, year_hint):
    """返回 JDE(TT)，太阳视黄经达到 target 度的时刻（year_hint 附近）。"""
    target %= 360.0
    jd_ut = days_from_civil(int(year_hint), 1, 1) + UNIX_EPOCH_JD
    l0 = (280.4665 + 0.98564736 * (jd_ut - J2000)) % 360.0
    jd = jd_ut + ((target - l0) % 360.0) / 0.98564736
    jde = jd + delta_t_seconds(jde_to_year(jd)) / 86400.0
    for _ in range(30):
        lon, _R = sun_apparent(jde)
        diff = (target - lon + 180.0) % 360.0 - 180.0
        if abs(diff) < 1e-9:
            break
        jde += diff / 360.0 * 365.25
    return jde

def jde_to_beijing(jde_tt, offset=None):
    """JDE(TT) -> (unix_days, 当日北京时间 datetime)。offset 默认 UTC+8。"""
    if offset is None:
        offset = BEIJING_OFFSET
    y = jde_to_year(jde_tt)
    jd_ut = jde_tt - delta_t_seconds(y) / 86400.0
    bj = jd_ut + offset
    days = int(math.floor(bj - UNIX_EPOCH_JD))
    frac = bj - UNIX_EPOCH_JD - days  # [0,1) 当日时刻
    yy, mm, dd = civil_from_days(days)
    secs = round(frac * 86400.0)
    dt = datetime(yy, mm, dd) + timedelta(seconds=int(secs))
    return days, dt

def new_moon_civil(jde_tt):
    """朔的民用日期：1928 年前按北京地方平时（旧历书惯例），之后按 UTC+8。"""
    days, dt = jde_to_beijing(jde_tt, BEIJING_OFFSET)
    if days < LMT_SWITCH_DAYS:
        days, dt = jde_to_beijing(jde_tt, BEIJING_LMT_OFFSET)
    return days, dt

def solar_term_beijing(year, term_idx):
    """节气（索引 0=小寒 .. 23=冬至, 黄经 (285+15i)%360）在北京时间的日期时刻。"""
    target = (285.0 + 15.0 * term_idx) % 360.0
    jde = longitude_time_jde(target, year)
    return jde_to_beijing(jde)

# ---------------------------------------------------------------
# 朔（新月）：Meeus《Astronomical Algorithms》第 49 章
# ---------------------------------------------------------------

_A_COEF = [0.000325, 0.000165, 0.000164, 0.000126, 0.000110, 0.000062,
           0.000060, 0.000056, 0.000047, 0.000042, 0.000040, 0.000037,
           0.000035, 0.000023]

def new_moon_jde(k):
    T = k / 1236.85
    jde = (2451550.09766 + 29.530588861 * k
           + T * T * (0.00015437 + T * (-0.000000150 + T * 0.00000000073)))
    E = 1.0 - 0.002516 * T - 0.0000074 * T * T
    M = math.radians(2.5534 + 29.10535670 * k + T * T * (-0.0000014 - 0.00000011 * T))
    Mp = math.radians(201.5643 + 385.81693528 * k
                      + T * T * (0.0107582 + T * (0.00001238 - 0.000000058 * T)))
    F = math.radians(160.7108 + 390.67050284 * k
                     + T * T * (-0.0016118 + T * (-0.00000227 + 0.000000011 * T)))
    Om = math.radians(124.7746 - 1.56375588 * k + T * T * (0.0020672 + 0.00000215 * T))
    A = [math.radians(299.77 + 0.107408 * k - 0.009173 * T * T),
         math.radians(251.88 + 0.016321 * k),
         math.radians(251.83 + 26.651886 * k),
         math.radians(349.42 + 36.412478 * k),
         math.radians(84.66 + 18.206239 * k),
         math.radians(141.74 + 53.303771 * k),
         math.radians(207.14 + 2.453732 * k),
         math.radians(154.84 + 7.306860 * k),
         math.radians(34.52 + 27.261239 * k),
         math.radians(207.19 + 0.121824 * k),
         math.radians(291.34 + 1.844379 * k),
         math.radians(161.72 + 24.198154 * k),
         math.radians(239.56 + 25.513099 * k),
         math.radians(331.55 + 3.592518 * k)]
    sin = math.sin
    corr = (-0.40720 * sin(Mp)
            + 0.17241 * E * sin(M)
            + 0.01608 * sin(2 * Mp)
            + 0.01039 * sin(2 * F)
            + 0.00739 * E * sin(Mp - M)
            - 0.00514 * E * sin(Mp + M)
            + 0.00208 * E * E * sin(2 * M)
            - 0.00111 * sin(Mp - 2 * F)
            - 0.00057 * sin(Mp + 2 * F)
            + 0.00056 * E * sin(2 * Mp + M)
            - 0.00042 * sin(3 * Mp)
            + 0.00042 * E * sin(M + 2 * F)
            + 0.00038 * E * sin(M - 2 * F)
            - 0.00024 * E * sin(2 * Mp - M)
            - 0.00017 * sin(Om)
            - 0.00007 * sin(Mp + 2 * M)
            + 0.00004 * sin(2 * Mp - 2 * F)
            + 0.00004 * sin(3 * M)
            + 0.00003 * sin(Mp + M - 2 * F)
            + 0.00003 * sin(2 * Mp + 2 * F)
            - 0.00003 * sin(Mp + M + 2 * F)
            + 0.00003 * sin(Mp - M + 2 * F)
            - 0.00002 * sin(Mp - M - 2 * F)
            - 0.00002 * sin(3 * Mp + M)
            + 0.00002 * sin(4 * Mp))
    corr += sum(a * sin(x) for a, x in zip(_A_COEF, A))
    return jde + corr

# ---------------------------------------------------------------
# 构建 1899-2101 的朔日/冬至/中气序列
# ---------------------------------------------------------------

def build_events():
    # 朔：k 覆盖 1899-06 .. 2102-06
    k_lo = int(math.floor((1899.4 - 2000.0) * 12.3685))
    k_hi = int(math.ceil((2102.5 - 2000.0) * 12.3685))
    new_moons = []  # (unix_days, datetime)
    for k in range(k_lo, k_hi + 1):
        new_moons.append(new_moon_civil(new_moon_jde(k)))
    new_moon_days = [d for d, _ in new_moons]
    assert all(b > a for a, b in zip(new_moon_days, new_moon_days[1:])), "朔序列必须严格递增"

    # 冬至（黄经 270°）1899..2101
    ws_days = {}
    for y in range(1899, 2102):
        d, _dt = jde_to_beijing(longitude_time_jde(270.0, y + 0.99))
        ws_days[y] = d
    # 中气（黄经 30° 整数倍）日期集合 1899..2101
    zhongqi = set()
    for y in range(1899, 2102):
        for lon in range(0, 360, 30):
            month_hint = {0: 3, 30: 4, 60: 5, 90: 6, 120: 7, 150: 8, 180: 9,
                          210: 10, 240: 11, 270: 12, 300: 1, 330: 2}[lon]
            year_hint = y if month_hint >= 3 else y + 1
            d, _dt = jde_to_beijing(longitude_time_jde(float(lon), year_hint))
            zhongqi.add(d)
    return new_moons, new_moon_days, ws_days, sorted(zhongqi)

import bisect  # noqa: E402

def build_lunar_years(new_moon_days, ws_days, zhongqi_sorted):
    """按定朔定气规则编目，返回 {lunar_year: [(start_day, month_no, is_leap)]}。"""
    years = {}
    for y in range(1899, 2101):  # 岁: WS(y) -> WS(y+1)
        i0 = bisect.bisect_right(new_moon_days, ws_days[y]) - 1  # 含 WS 的月
        i1 = bisect.bisect_right(new_moon_days, ws_days[y + 1]) - 1
        n = i1 - i0  # 该岁的月数（12 或 13）
        assert n in (12, 13), f"sui {y}: {n} months"
        leap_idx = -1
        if n == 13:
            for i in range(1, n):
                s = new_moon_days[i0 + i]
                e = new_moon_days[i0 + i + 1]
                j = bisect.bisect_left(zhongqi_sorted, s)
                if j >= len(zhongqi_sorted) or zhongqi_sorted[j] >= e:
                    leap_idx = i
                    break
            assert leap_idx >= 1, f"sui {y}: 13 months but all contain zhongqi"
        # 编号：seq 从十一月开始
        seq = [11, 12, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10]
        for i in range(n):
            start = new_moon_days[i0 + i]
            if leap_idx >= 0 and i == leap_idx:
                # 闰月：取上一个月的月号
                prev_no = seq[i - 1]
                lyr = y if prev_no >= 11 else y + 1
                years.setdefault(lyr, []).append((start, prev_no, True))
            else:
                no = seq[i - (1 if leap_idx >= 0 and i > leap_idx else 0)]
                lyr = y if no >= 11 else y + 1
                years.setdefault(lyr, []).append((start, no, False))
    # 每年按月序排列（含闰月位置）
    for lyr in years:
        years[lyr].sort(key=lambda t: t[0])
    return years

def month_lengths(lunar_year_months):
    """[(start, no, leap)] -> 长度列表（需要下一年正月朔, 由调用方拼接）。"""
    return [b[0] - a[0] for a, b in zip(lunar_year_months, lunar_year_months[1:])]

# ---------------------------------------------------------------
# 验证
# ---------------------------------------------------------------

def load_csv():
    rows = {}
    with open(CSV_PATH, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            rows[int(row["year"])] = {
                "sf": row["chinese_new_year"],
                "days": int(row["lunar_year_days"]),
                "leap": int(row["leap_month"]),
            }
    return rows

def check(ok, hard, errors, warnings, msg):
    if not ok:
        (errors if hard else warnings).append(msg)

def main():
    emit = "--no-emit" not in sys.argv
    errors, warnings = [], []

    print("计算朔/冬至/中气 (1899-2101) ...")
    new_moons, new_moon_days, ws_days, zhongqi_sorted = build_events()
    print(f"  朔 {len(new_moons)} 个, 中气 {len(zhongqi_sorted)} 个")

    print("编目农历年 ...")
    lunar_years = build_lunar_years(new_moon_days, ws_days, zhongqi_sorted)

    csv_rows = load_csv()

    # ---- 组装表数据: 农历年 1900..2100 ----
    table = {}
    for lyr in range(1900, 2101):
        months = lunar_years[lyr]
        # 校验月序结构
        expect = []
        leap_no = 0
        for no in range(1, 13):
            expect.append((no, False))
            if any(m[1] == no and m[2] for m in months):
                expect.append((no, True))
                leap_no = no
        got = [(m[1], m[2]) for m in months]
        check(got == expect, True, errors, warnings,
              f"lunar {lyr}: month sequence {got} != {expect}")
        # 下一年正月朔（用于腊月长度）
        nxt = lunar_years[lyr + 1][0][0] if lyr + 1 in lunar_years else None
        starts = [m[0] for m in months] + ([nxt] if nxt is not None else [])
        lens = [b - a for a, b in zip(starts, starts[1:])]
        for i, ln in enumerate(lens):
            check(ln in (29, 30), True, errors, warnings,
                  f"lunar {lyr}: month {i+1} length {ln} not in (29,30)")
        sf = months[0][0]
        check(months[0][1] == 1 and not months[0][2], True, errors, warnings,
              f"lunar {lyr}: first month is not regular month 1")
        table[lyr] = {"sf": sf, "leap": leap_no, "lens": lens,
                      "months": months}

    # ---- 验证 1: CSV 春节/闰月/年长度 (1900..2100) ----
    for y, row in csv_rows.items():
        if y not in table:
            continue
        sy, sm, sd = map(int, row["sf"].split("-"))
        sf_days = days_from_civil(sy, sm, sd)
        check(table[y]["sf"] == sf_days, True, errors, warnings,
              f"CSV spring festival {y}: got {civil_from_days(table[y]['sf'])}, want {row['sf']}")
        check(table[y]["leap"] == row["leap"], True, errors, warnings,
              f"CSV leap month {y}: got {table[y]['leap']}, want {row['leap']}")
        if y + 1 in table:
            length = table[y + 1]["sf"] - table[y]["sf"]
            check(length == row["days"], True, errors, warnings,
                  f"CSV year days {y}: got {length}, want {row['days']}")

    # ---- 验证 2: 中秋（八月十五）----
    for y, (mm, dd) in OBS.MID_AUTUMN.items():
        if y not in table:
            continue
        m8 = [m for m in table[y]["months"] if m[1] == 8 and not m[2]]
        if not m8:
            continue
        got = civil_from_days(m8[0][0] + 14)
        hard = y not in OBS.MID_AUTUMN_SOFT_YEARS
        check((got[1], got[2]) == (mm, dd) and got[0] == y, hard, errors, warnings,
              f"mid-autumn {y}: got {got}, want ({y},{mm},{dd})")

    # ---- 验证 3: 农历锚点（闰月初一/七夕/元宵）----
    nm_index = {d: i for i, d in enumerate(new_moon_days)}
    for (sy, sm, sd), (ly, lm, ld, leap) in OBS.LUNAR_ANCHORS.items():
        months = table[ly]["months"]
        hit = [m for m in months if m[1] == lm and m[2] == leap]
        check(bool(hit), True, errors, warnings,
              f"anchor {sy}-{sm}-{sd}: lunar {ly}-{lm}-{ld} leap={leap} month missing")
        if hit:
            got = hit[0][0] + ld - 1
            check(got == days_from_civil(sy, sm, sd), True, errors, warnings,
                  f"anchor {sy}-{sm}-{sd}: computed {civil_from_days(got)}")

    # ---- 验证 4: 节气日期（HARD/SOFT）----
    term_cache = {}
    def term_day(year, ti):
        if (year, ti) not in term_cache:
            d, dt = solar_term_beijing(year, ti)
            term_cache[(year, ti)] = (d, dt)
        return term_cache[(year, ti)]

    for year, entries in OBS.SOLAR_TERM_DATES_HARD.items():
        for ti, md in enumerate(entries):
            if md is None:
                continue
            d, _dt = term_day(year, ti)
            got = civil_from_days(d)
            check((got[1], got[2]) == md, True, errors, warnings,
                  f"solar term HARD {year}#{ti}: got {got[1]:02d}-{got[2]:02d}, want {md[0]:02d}-{md[1]:02d}")
    for year, entries in OBS.SOLAR_TERM_DATES_SOFT.items():
        for ti, md in entries.items():
            d, _dt = term_day(year, ti)
            got = civil_from_days(d)
            check((got[1], got[2]) == md, False, errors, warnings,
                  f"solar term SOFT {year}#{ti}: got {got[1]:02d}-{got[2]:02d}, want {md[0]:02d}-{md[1]:02d}")

    # ---- 验证 5: 官方节气时刻（±120s）----
    TERM_MD_BASE = [(1, 1)] * 24
    for (year, ti), hhmm in OBS.SOLAR_TERM_TIMES_OFFICIAL.items():
        mm_s, dd_s, hh_s, mi_s = [int(x) for x in (hhmm[:2], hhmm[3:5], hhmm[6:8], hhmm[9:11])]
        want = datetime(year, mm_s, dd_s, hh_s, mi_s)
        d, dt = term_day(year, ti)
        diff = abs((dt - want).total_seconds())
        check(diff <= 120.0, True, errors, warnings,
              f"official time {year}#{ti}: diff {diff:.0f}s (mine={dt}, official={want})")

    # ---- 验证 6: 裕量分析（节气与朔贴近北京午夜的事件）----
    print("裕量分析（距北京午夜 < 10 分钟）...")
    tight = []
    for year in range(1901, 2100):
        for ti in range(24):
            d, dt = term_day(year, ti)
            mins = dt.hour * 60 + dt.minute
            margin = min(mins, 1440 - mins)
            if margin < 10:
                tight.append((margin, f"term {year}#{ti} at {dt}"))
    for d, dt in new_moons:
        y = dt.year
        if 1900 <= y <= 2101:
            mins = dt.hour * 60 + dt.minute
            margin = min(mins, 1440 - mins)
            if margin < 10:
                tight.append((margin, f"new moon at {dt}"))
    tight.sort()
    for margin, msg in tight[:40]:
        print(f"  [tight {margin:3d} min] {msg}")
    print(f"  共 {len(tight)} 个贴近午夜事件（<10min）")

    # ---- 汇总 ----
    print()
    for w in warnings:
        print("WARN:", w)
    for e in errors:
        print("ERROR:", e)
    print(f"\n验证结果: {len(errors)} errors, {len(warnings)} warnings")
    if errors:
        sys.exit(1)

    if not emit:
        return

    # ---- 输出 C++ 头文件 ----
    out_dir = os.path.join(REPO, "main", "lunar")
    os.makedirs(out_dir, exist_ok=True)

    # lunar_table.h
    lines = []
    lines.append("// 自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。")
    lines.append("// 生成文件——请勿手改。由 test/host/lunar/tools/gen_data.py 生成：")
    lines.append("// 定朔（Meeus《Astronomical Algorithms》第 49 章）+ 定气（截断 VSOP87D")
    lines.append("// 太阳视黄经 + IAU-1980 章动主项 + 光行差）+ Espenak-Meeus ΔT，")
    lines.append("// 北京时间（UTC+8）。数据为天文/历法事实，已对照权威数据集逐项验证：")
    lines.append("// lunarnewyear.net 1900-2100 春节/闰月/年长数据集（CC BY 4.0，经香港")
    lines.append("// 天文台对照表核对）、港台官方节气时刻、日历网节气表等。")
    lines.append("#ifndef MAIN_LUNAR_LUNAR_TABLE_H_")
    lines.append("#define MAIN_LUNAR_LUNAR_TABLE_H_")
    lines.append("")
    lines.append("#include <cstdint>")
    lines.append("")
    lines.append("namespace lunar_table {")
    lines.append("")
    lines.append("constexpr int kFirstYear = 1900;")
    lines.append("constexpr int kLastYear = 2100;   // 月信息覆盖 1900..2100")
    lines.append("constexpr int kLastOffsetYear = 2101;  // 春节偏移覆盖 1900..2101")
    lines.append("// 春节（正月初一）距 1900-01-31 的天数，索引 = 公历年 - 1900。")
    lines.append("constexpr int32_t kSpringFestivalOffset[] = {")
    for lyr in range(1900, 2102):
        off = (table[lyr]["sf"] if lyr in table
               else lunar_years[lyr][0][0]) - EPOCH_1900_SPRING
        comma = "," if lyr < 2101 else ""
        lines.append(f"    {off}{comma}  // {lyr}")
    lines.append("};")
    lines.append("// 月信息，索引 = 农历年 - 1900：")
    lines.append("//   bit 0..11 : 正月..腊月，1=30 天（大月），0=29 天（小月）")
    lines.append("//   bit 12..15: 闰月号（0=无闰月）")
    lines.append("//   bit 16    : 闰月是否 30 天")
    lines.append("constexpr uint32_t kMonthInfo[] = {")
    for lyr in range(1900, 2101):
        t = table[lyr]
        bits = 0
        for i, (_start, no, is_leap) in enumerate(t["months"]):
            if is_leap:
                if t["lens"][i] == 30:
                    bits |= 1 << 16
            else:
                if t["lens"][i] == 30:
                    bits |= 1 << (no - 1)
        bits |= t["leap"] << 12
        lines.append(f"    0x{bits:05x},  // {lyr} leap={t['leap']}")
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace lunar_table")
    lines.append("")
    lines.append("#endif  // MAIN_LUNAR_LUNAR_TABLE_H_")
    with open(os.path.join(out_dir, "lunar_table.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    print("written:", os.path.join(out_dir, "lunar_table.h"))

    # solar_terms_data.h（与 vsop_trunc.py 相同的截断 VSOP87D 表）
    lines = []
    lines.append("// 自写实现，MITNC-1.0 许可，随 xiaozhi-esp32。")
    lines.append("// 生成文件——请勿手改。由 test/host/lunar/tools/gen_data.py 生成。")
    lines.append("// 截断 VSOP87D 地球黄经/日地距离序列（项格式 {A, B, C}，")
    lines.append("// 项值 = A*cos(B + C*tau)，tau = J2000 起儒略千年数；")
    lines.append("// L 单位 1e-8 rad，R 单位 1e-8 AU。源出 VSOP87（Bretagnon &")
    lines.append("// Francou）公开常数，按幅度阈值截断至 NREL SPA 同级精度")
    lines.append("// （约 0.0003°，合时刻约 0.6 秒）。天文常数为事实数据。")
    lines.append("#ifndef MAIN_LUNAR_SOLAR_TERMS_DATA_H_")
    lines.append("#define MAIN_LUNAR_SOLAR_TERMS_DATA_H_")
    for name, sections in (("kEarthL", EARTH_L), ("kEarthR", EARTH_R)):
        n_nonempty = sum(1 for sec in sections if sec)
        for i, sec in enumerate(sections):
            if not sec:
                continue
            lines.append(f"constexpr double {name}{i}[][3] = {{")
            for A, B, C in sec:
                lines.append(f"    {{{A!r}, {B!r}, {C!r}}},")
            lines.append("};")
            lines.append(f"constexpr int {name}{i}Count = {len(sec)};")
        lines.append(f"// 非空段数量（截断后尾部段可能为空, 空段不参与求和）")
        lines.append(f"constexpr int {name}Sections = {n_nonempty};")
    lines.append("")
    lines.append("#endif  // MAIN_LUNAR_SOLAR_TERMS_DATA_H_")
    with open(os.path.join(out_dir, "solar_terms_data.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    print("written:", os.path.join(out_dir, "solar_terms_data.h"))

if __name__ == "__main__":
    main()
