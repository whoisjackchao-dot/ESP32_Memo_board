# GNU Unifont 16.0.04 子集（世界时钟底部信息区 1bpp 点阵字体源）

## 来源与校验

- 上游：GNU Unifont 16.0.04（unifoundry.com；GNU 官方包）
- 下载镜像：`https://mirrors.tuna.tsinghua.edu.cn/gnu/unifont/unifont-16.0.04/unifont-16.0.04.tar.gz`
  （ftp.gnu.org 同源；2026-12-14 获取）
-  tarball SHA256：`2BD4E4679757126F48E1BF2C1BE40B09AA92162BFEDDA4683CE5FBC70A2A5972`
- 包内 `font/precompiled/unifont-16.0.04.hex` SHA256：
  `27256EB99D29545AA461E3B318D9FA9EEC4B74F2CA8EDE53D35E12BF5809FAD7`
- 本目录 `unifont-16.0.04-subset.hex` = 上述 hex 的 **ASCII 0x20..0x7E 95 行逐行原样
  抽取**（basic 子集；抽取范围最小化 = flash 体积纪律）。扩充码点 = 从上游 hex 增抽行
  + 重跑 `scripts/generate_unifont_glyphs.py`，格式 `码点:32/64 十六进制位图行`
  （半角 8×16 = 16 字节/行组，全角 16×16 = 32 字节/行组）。

## 许可证与嵌入评估（工单 45 R3）

署名：**GNU Unifont 16.0.04, (c) Roman Czyborra et al.**（见 COPYING 内署名段）。

- 字体文件双许可：**SIL OFL-1.1**（本目录附全文）或 **GPLv2+ 含 GNU 字体嵌入例外**
  （COPYING 全文入库）。
- **嵌入评估结论**：本仓库仅把字形位图作为**数据**编译进固件资产（等同"文档嵌入
  字形"场景）——GPLv2 的 font exception 明文："嵌入字体或未改动 portion 不使该文档
  本身被 GPL 覆盖"；固件其余代码（MITNC-1.0/自写）不被传染。备选路径 OFL-1.1 同样允许
  自由嵌入（无 copyleft 传导）。两条路径任一均成立，本项目按 **GPLv2+font exception**
  记录、OFL-1.1 备选（与 hookby 项目对 OFL 字库做法同纪律）。
- 非字体源码（本目录 README、生成脚本）为本项目自写 MITNC-1.0。

## 再生成

    python scripts/generate_unifont_glyphs.py [--gallery out.png]

产出 `assets/fonts/font_wc_uni16.c`（LVGL lv_font_fmt_txt 1bpp，adv 8px，
line_height 16，与 lv_font_conv/hint_5x7 同打包规则：行内 MSB 在前、字形间字节对齐；
8×16 半角字形位图 = hex 行 16 字节原样）。确定性可复现。

## CJK 子集（工单 47 R0 试点：设置页中英混排）

- `unifont-16.0.04-subset-cjk.hex`：自同一上游 precompiled hex（sha256 见上）逐行
  原样抽取的 **114 个全角码点**（设置页三视图渲染字符串闭集，字符清单见
  `settings_pilot_cjk.txt`）；16×16 全角位图 = 32 字节/行组。
- 试点字体 `assets/fonts/font_uni16_set.c`（ASCII+增补+该 CJK 闭集；半角连续段
  FORMAT0_TINY、CJK 段 SPARSE_TINY 二分查表；`.fallback = font_puhui_16_4`
  缺字回退链——闭集外任意中文输入（如中文 SSID）经 lv_font.c:109-124 回退层
  渲染，不渲染 tofu）。**47 R3 B6 现状**：试点资产已退役（R1 合并入
  font_uni16_global）；全局资产 = ASCII+增补+4061 全角（GB2312 一级∪UI 补字∪
  行1-5 全角标点），`.fallback = NULL` 链终 + LV_USE_FONT_PLACEHOLDER tofu 兜底；
  cmap = 半角/标点连续段 FORMAT0_TINY + 汉字(≥0x4E00) SPARSE_TINY 双路。
- 许可评估同 ASCII 子集：CJK 位图同属 Unifont 字体文件双许可范围，嵌入例外适用。
- 扩充字符集 = 增抽本 subset-cjk.hex 行（或从上游 hex 重抽）+ 重跑生成器
  （`--cjk-hex/--cjk-chars/--name/--out/--fallback/--scale` 参数化）；全局推广批次
  （常用 3500 字 ≈ bitmap 112KB + 描述符 ~42KB + 表 ~7KB ≈ 161KB）见工单 47
  Comments 决策 b（存储形态：C 数组入 app vs assets 分区 mmap 管线）。
